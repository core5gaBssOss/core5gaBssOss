#include "bsf_bindings.hpp"

#include <spdlog/spdlog.h>

#include <utility>
#include <vector>

namespace pcf {

namespace {

// Worth another try: the BSF is not there, too busy, or does not know this PCF yet.
bool temporary(int status) {
    return status >= 500 || status == 401 || status == 408 || status == 429;
}

} // namespace

BsfBindings::BsfBindings(std::string bsf_base_url,
                         std::chrono::milliseconds retry,
                         Send send,
                         const std::string& resource,
                         nf_config::StateMap* state)
    : url_(std::move(bsf_base_url) + "/nbsf-management/v1/" + resource), retry_(retry),
      send_(std::move(send)), entries_(state) {
    for (const auto& [id, entry] : entries_) {
        if (!entry.binding_id.has_value() && !entry.refused) {
            fresh_.push_back(id); // the last start ended before the BSF had it
        }
    }
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void BsfBindings::add(const std::string& sm_policy_id, nlohmann::json binding) {
    {
        const std::lock_guard lock(mutex_);
        entries_.put(sm_policy_id, Entry{std::move(binding), std::nullopt, false});
    }
    if (try_once(sm_policy_id) == Result::Again) {
        changed_.notify_all();
    }
}

void BsfBindings::add_later(const std::string& id, nlohmann::json binding) {
    {
        const std::lock_guard lock(mutex_);
        entries_.put(id, Entry{std::move(binding), std::nullopt, false});
        fresh_.push_back(id);
    }
    changed_.notify_all();
}

BsfBindings::Result BsfBindings::try_once(const std::string& sm_policy_id) {
    sbi_core::http2::ClientRequest req;
    {
        const std::lock_guard lock(mutex_);
        const auto it = entries_.find(sm_policy_id);
        if (it == entries_.end() || it->second.binding_id.has_value() || it->second.refused) {
            again_.erase(sm_policy_id);
            return Result::Done;
        }
        req.body = it->second.binding.dump();
    }
    req.method = "POST";
    req.url = url_;
    req.headers.emplace("content-type", "application/json");
    const auto r = send_(std::move(req));
    std::string id;
    if (r && r->status == 201) {
        if (const auto loc = r->headers.find("location"); loc != r->headers.end()) {
            id = loc->second.substr(loc->second.rfind('/') + 1);
        }
    }
    const bool again = !r || temporary(r->status);
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = entries_.find(sm_policy_id); it != entries_.end()) {
            if (!id.empty()) {
                entries_.put(sm_policy_id, Entry{nullptr, id, false});
                again_.erase(sm_policy_id);
                return Result::Done;
            }
            if (!again) {
                auto next = it->second;
                next.refused = true;
                entries_.put(sm_policy_id, std::move(next));
            }
            if (again) {
                again_.insert(sm_policy_id);
            } else {
                again_.erase(sm_policy_id);
            }
            spdlog::warn("pcf: the BSF did not take the binding of {} ({}){}",
                         sm_policy_id,
                         r ? std::to_string(r->status) : r.error(),
                         again ? "; it is sent again" : "");
            return again ? Result::Again : Result::Done;
        }
    }
    if (!id.empty()) {
        delete_at_bsf(id); // the SM policy ended meanwhile
    }
    return Result::Done;
}

void BsfBindings::remove(const std::string& sm_policy_id) {
    std::optional<std::string> id;
    {
        const std::lock_guard lock(mutex_);
        const auto it = entries_.find(sm_policy_id);
        if (it == entries_.end()) {
            return;
        }
        id = it->second.binding_id;
        entries_.erase(it);
        again_.erase(sm_policy_id);
    }
    if (id.has_value()) {
        delete_at_bsf(*id);
    }
}

void BsfBindings::delete_at_bsf(const std::string& binding_id) {
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = url_ + "/" + binding_id;
    (void)send_(std::move(req));
}

std::size_t BsfBindings::waiting() const {
    const std::lock_guard lock(mutex_);
    return again_.size() + fresh_.size();
}

void BsfBindings::run(const std::stop_token& stop) {
    const auto has_fresh = [this] { return !fresh_.empty(); };
    auto retry_at = std::chrono::steady_clock::time_point::min();
    while (!stop.stop_requested()) {
        std::vector<std::string> ids;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return has_fresh() || !again_.empty(); })) {
                return;
            }
            if (!again_.empty() && retry_at == std::chrono::steady_clock::time_point::min()) {
                retry_at = std::chrono::steady_clock::now() + retry_;
            }
            if (!again_.empty()) {
                changed_.wait_until(lock, stop, retry_at, has_fresh);
            }
            ids.assign(fresh_.begin(), fresh_.end());
            fresh_.clear();
            if (!again_.empty() && std::chrono::steady_clock::now() >= retry_at) {
                ids.insert(ids.end(), again_.begin(), again_.end());
                retry_at = std::chrono::steady_clock::time_point::min();
            }
        }
        for (auto id = ids.begin(); id != ids.end() && !stop.stop_requested(); ++id) {
            // One failure means the BSF is still away: the others would fail too, slowly.
            if (try_once(*id) == Result::Again) {
                const std::lock_guard lock(mutex_);
                again_.insert(id, ids.end());
                break;
            }
        }
    }
}

} // namespace pcf
