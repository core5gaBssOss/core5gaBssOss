#include "ue_queues.hpp"

#include "sbi_core/logging.hpp"

#include <algorithm>
#include <exception>

namespace amf::ngap {

void StartingSessions::begin(long pdu_session_id) {
    const std::lock_guard lock(mutex_);
    ids_.insert(pdu_session_id);
}

void StartingSessions::end(long pdu_session_id) {
    const std::lock_guard lock(mutex_);
    if (const auto it = ids_.find(pdu_session_id); it != ids_.end()) {
        ids_.erase(it);
    }
    ended_.notify_all();
}

void StartingSessions::wait(long pdu_session_id) {
    std::unique_lock lock(mutex_);
    ended_.wait(lock, [&] { return !ids_.contains(pdu_session_id); });
}

void StartingSessions::wait_all() {
    std::unique_lock lock(mutex_);
    ended_.wait(lock, [this] { return ids_.empty(); });
}

std::shared_ptr<UeQueue> UeQueues::find(const Known& known, std::uint64_t key) {
    const std::lock_guard lock(mutex_);
    const auto it = known.find(key);
    return it == known.end() ? nullptr : it->second.lock();
}

void UeQueues::forget_idle(Known& known, std::size_t& limit) {
    if (known.size() < limit) {
        return;
    }
    std::erase_if(known, [](const auto& entry) { return entry.second.expired(); });
    limit = std::max<std::size_t>(1024, 2 * known.size());
}

void UeQueues::remember(std::uint64_t amf_ue_id,
                        std::optional<std::uint32_t> tmsi,
                        const std::shared_ptr<UeQueue>& queue) {
    const std::lock_guard lock(mutex_);
    if (amf_ue_id != 0) {
        forget_idle(by_amf_ue_id_, amf_ue_id_limit_);
        by_amf_ue_id_[amf_ue_id] = queue;
    }
    if (tmsi.has_value()) {
        forget_idle(by_tmsi_, tmsi_limit_);
        by_tmsi_[*tmsi] = queue;
    }
}

void AssociationWork::wait_all() {
    std::unique_lock lock(mutex_);
    less_.wait(lock, [this] { return unfinished_ == 0; });
}

void AssociationWork::guarded(const std::function<void()>& work) {
    try {
        work();
    } catch (const std::exception& e) {
        spdlog::warn("amf-ngap: handling an NGAP PDU on this association failed: {}", e.what());
    }
}

void AssociationWork::finished() {
    // Under the lock: the association may end as soon as the count is 0.
    const std::lock_guard lock(mutex_);
    --unfinished_;
    less_.notify_all();
}

} // namespace amf::ngap
