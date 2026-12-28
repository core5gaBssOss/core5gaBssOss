#pragma once

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/thread_pool.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>

// ADR-0877: the messages of one UE are handled one after the other, those of different UEs at the
// same time. Before, one thread did all the work of a gNB, so a slow answer of an SMF or a CHF to
// one UE held up every UE of that gNB.
namespace amf::ngap {

// The PDU sessions of one UE that wait for the SMF's answer to CreateSMContext. That request runs
// beside the UE's queue; what needs the session waits for it here.
class StartingSessions {
public:
    void begin(long pdu_session_id);
    void end(long pdu_session_id);
    void wait(long pdu_session_id);
    void wait_all();

private:
    std::mutex mutex_;
    std::condition_variable ended_;
    std::multiset<long> ids_;
};

struct UeQueue {
    explicit UeQueue(boost::asio::thread_pool& pool) : strand(pool.get_executor()) {}
    boost::asio::strand<boost::asio::thread_pool::executor_type> strand;
    StartingSessions starting;
    // ADR-0882: what the association with the UE knows of it. The association it goes to in a
    // handover takes it from here. Used on the strand only.
    std::weak_ptr<void> ue_state;
};

// For the whole AMF: a UE keeps its queue when it comes back on another NGAP connection or gNB, as
// long as there is still work in it. So the end of the old connection is handled before the new.
class UeQueues {
public:
    explicit UeQueues(std::size_t threads) : messages_(threads), sessions_(threads) {}

    std::shared_ptr<UeQueue> make() { return std::make_shared<UeQueue>(messages_); }
    // Null when the UE is not known or has no work left.
    std::shared_ptr<UeQueue> of_tmsi(std::uint32_t tmsi) { return find(by_tmsi_, tmsi); }
    std::shared_ptr<UeQueue> of_amf_ue_id(std::uint64_t id) { return find(by_amf_ue_id_, id); }
    void remember(std::uint64_t amf_ue_id,
                  std::optional<std::uint32_t> tmsi,
                  const std::shared_ptr<UeQueue>& queue);

    // Of its own, so that the requests the queues wait for always find a thread.
    boost::asio::thread_pool& sessions() { return sessions_; }

private:
    using Known = std::unordered_map<std::uint64_t, std::weak_ptr<UeQueue>>;
    std::shared_ptr<UeQueue> find(const Known& known, std::uint64_t key);
    static void forget_idle(Known& known, std::size_t& limit);

    std::mutex mutex_;
    Known by_tmsi_, by_amf_ue_id_;
    std::size_t tmsi_limit_ = 1024, amf_ue_id_limit_ = 1024;
    boost::asio::thread_pool messages_;
    boost::asio::thread_pool sessions_;
};

// The work of one gNB association that is not finished. Its socket and its clients must outlive it.
class AssociationWork {
public:
    explicit AssociationWork(std::size_t limit) : limit_(limit) {}

    // Waits while `limit` pieces are unfinished: then nothing is read from the gNB (SCTP flow
    // control does the rest) and memory stays bounded.
    template <typename Executor> void post(const Executor& executor, std::function<void()> work) {
        {
            std::unique_lock lock(mutex_);
            less_.wait(lock, [this] { return unfinished_ < limit_; });
            ++unfinished_;
        }
        run(executor, std::move(work));
    }
    // For work that comes out of other work: it does not wait, that could be for itself.
    template <typename Executor>
    void post_from_work(const Executor& executor, std::function<void()> work) {
        {
            const std::lock_guard lock(mutex_);
            ++unfinished_;
        }
        run(executor, std::move(work));
    }
    void wait_all();
    std::size_t unfinished() {
        const std::lock_guard lock(mutex_);
        return unfinished_;
    }

private:
    template <typename Executor> void run(const Executor& executor, std::function<void()> work) {
        boost::asio::post(executor, [this, work = std::move(work)]() mutable {
            guarded(work);
            work = nullptr; // what it holds goes before the association may
            finished();
        });
    }
    static void guarded(const std::function<void()>& work);
    void finished();

    const std::size_t limit_;
    std::mutex mutex_;
    std::condition_variable less_;
    std::size_t unfinished_ = 0;
};

} // namespace amf::ngap
