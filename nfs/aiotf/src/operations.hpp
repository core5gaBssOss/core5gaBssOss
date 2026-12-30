#pragma once

#include "sbi_core/bounded_worker.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ngap_core/aiot.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "aiot/keys.hpp"
#include "nf_config/state_map.hpp"
#include "request.hpp"

// The inventory, the command and the release of their sessions, TS 23.369 V19.5.0 6.2.2, 6.2.3 and
// 6.2.5, with the authentication and the protection of TS 33.369 V19.4.0 5.2.2 and 5.3.2
// (ADR-0981).

namespace aiotf {

// The NFs around. All may block; they are called from the workers.
struct Outside {
    // Nadm_Sec: the authDataSets for `randDlist` and one device, a filter or all; nothing on a
    // failure.
    std::function<std::optional<nlohmann::json>(const nlohmann::json& request)> authentication;
    std::function<std::optional<aiot::Kaiotf>(
        const aiot::Bytes& device, const aiot::Rand& rand_n, const aiot::Rand& rand_d)>
        session_key;
    // Namf_AIoT_MessageDelivery to a node. False: it did not get there.
    std::function<bool(const Node& node,
                       ngap::aiot::Kind kind,
                       std::uint16_t correlation,
                       std::optional<std::uint32_t> device,
                       const aiot::Bytes& transfer,
                       const std::string& callback)>
        deliver;
    // Naiotf_AIoT_Notify, an AIoTNotif.
    std::function<void(const std::string& uri, const nlohmann::json& notification)> notify;
    // The device was seen here; asked once per device while it is remembered.
    std::function<void(const aiot::Bytes& device)> seen;
    std::function<void(const char* result, std::uint64_t devices)> count;
};

struct Settings {
    std::vector<Node> nodes;
    std::string callback; // the base of the URI that the AMFs notify
    bool cipher = true;
    std::chrono::seconds time_limit{60}; // of a session
    std::size_t most_operations = 200;
    std::size_t workers = 4;
    // Where running operations are kept for the next start (ADR-0999); null: nowhere.
    nf_config::StateMap* store = nullptr;
};

class Operations {
public:
    // Goes on with the operations in the store. Throws when that cannot be read.
    Operations(Settings settings, Outside outside);

    // Its transId, or nothing when there are too many.
    std::optional<std::string>
    begin(Request request, std::vector<Chosen> where, const aiot::Rand& rand_n);

    // What an AMF tells of the session. False: it cannot be taken now.
    bool message(const std::string& operation,
                 std::uint16_t correlation,
                 ngap::aiot::Kind kind,
                 aiot::Bytes transfer);

    // Ends what took too long. To be called every second or so.
    void look_at_the_clock();

    std::size_t running();

private:
    using Clock = std::chrono::system_clock; // a deadline outlasts a restart
    // A device that has been sent a command and has not answered.
    struct Waiting {
        aiot::Bytes device;
        aiot::Rand rand_d{};
        std::optional<aiot::CommandKeys> keys; // not after a restart, until its answer comes
        std::uint16_t reader = 0;
    };
    // An AIoT session, at one node; for one named device or for the filter.
    struct Session {
        std::size_t node = 0;
        Chosen where;
        std::optional<aiot::Bytes> device;
        Clock::time_point deadline;
        bool inventoried = false; // no more devices will come
        bool finished = false;    // nothing more is wanted from it
        std::map<std::uint32_t, Waiting> waiting;
    };
    struct Operation {
        std::string id;
        Request request;
        aiot::Rand rand_n{};
        std::map<std::uint16_t, Session> sessions; // by Correlation ID
        std::set<aiot::Bytes> found;
        nlohmann::json results = nlohmann::json::array(); // not told yet
        bool told_any = false;
        std::size_t not_authentic = 0;
        bool ended = false; // the last report is out
    };
    // Its operations are touched by its worker only.
    struct Shard {
        std::map<std::string, Operation> operations;
        sbi_core::BoundedWorker worker{100000}; // last
    };

    static nlohmann::json to_json(const Operation& op, const std::vector<Node>& nodes);
    static Operation from_json(const nlohmann::json& saved, const std::vector<Node>& nodes);
    // Keeps it, or removes it when it is over. A crash before that repeats a report, and loses
    // none.
    void save(const Operation& op);
    void restore();

    Shard& shard_of(const std::string& operation);
    // What a job throws ends the job, not the AIOTF; the clock ends the operation.
    static bool post(Shard& shard, std::function<void()> job);
    void start(Operation& op);
    void take(Operation& op,
              std::uint16_t correlation,
              ngap::aiot::Kind kind,
              const aiot::Bytes& transfer);
    void take_report(Operation& op,
                     std::uint16_t correlation,
                     Session& session,
                     const ngap::aiot::InventoryReport& report);
    void found(Operation& op,
               std::uint16_t correlation,
               Session& session,
               std::uint16_t reader,
               const ngap::aiot::InventoryReport::Device& answer,
               const aiot::nas::InventoryReport& nas,
               const aiot::Bytes& device);
    void take_answer(Operation& op, Session& session, const ngap::aiot::CommandResponse& answer);
    void add(Operation& op,
             const Session& session,
             std::uint16_t reader,
             const aiot::Bytes& device,
             nlohmann::json result);
    void finish(Operation& op,
                std::uint16_t correlation,
                Session& session,
                const ngap::aiot::Cause& cause);
    // Tells what there is, and the end when all sessions have finished.
    void tell(Operation& op);
    void drop(Operation& op, std::uint16_t correlation);
    std::optional<std::uint16_t> new_correlation();
    std::string callback_of(const Operation& op, std::uint16_t correlation) const;

    const Settings settings_;
    const Outside outside_;
    std::mutex mutex_;
    std::set<std::uint16_t> correlations_; // in use
    std::uint16_t last_correlation_;
    std::size_t running_ = 0;
    std::vector<std::unique_ptr<Shard>> shards_; // last
};

} // namespace aiotf
