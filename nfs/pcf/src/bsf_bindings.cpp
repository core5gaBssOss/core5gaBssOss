#include "bsf_bindings.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace pcf {

namespace {

bool waits(bool has_id, bool refused) {
    return !has_id && !refused;
}

// Worth another try: the BSF is not there, too busy, or does not know this PCF yet.
bool temporary(int status) {
    return status >= 500 || status == 401 || status == 408 || status == 429;
}

} // namespace

BsfBindings::BsfBindings(std::string bsf_base_url, std::chrono::milliseconds retry, Send send)
    : url_(std::move(bsf_base_url) + "/nbsf-management/v1/pcfBindings"), retry_(retry),
      send_(std::move(send)), worker_([this](const std::stop_token& stop) { run(stop); }) {}

void BsfBindings::add(const std::string& sm_policy_id, nlohmann::json binding) {
    {
        const std::lock_guard lock(mutex_);
        entries_[sm_policy_id] = Entry{std::move(binding), std::nullopt, false};
    }
    if (try_once(sm_policy_id) == Result::Again) {
        changed_.notify_all();
    }
}

BsfBindings::Result BsfBindings::try_once(const std::string& sm_policy_id) {
    sbi_core::http2::ClientRequest req;
    {
        const std::lock_guard lock(mutex_);
        const auto it = entries_.find(sm_policy_id);
        if (it == entries_.end() || !waits(it->second.binding_id.has_value(), it->second.refused)) {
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
                it->second.binding_id = id;
                it->second.binding = nullptr;
                return Result::Done;
            }
            it->second.refused = !again;
            spdlog::warn("pcf: the BSF did not take the binding of SM policy {} ({}){}",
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
    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), [](auto& e) {
        return waits(e.second.binding_id.has_value(), e.second.refused);
    }));
}

void BsfBindings::run(const std::stop_token& stop) {
    const auto any_waits = [this] {
        return std::any_of(entries_.begin(), entries_.end(), [](const auto& e) {
            return waits(e.second.binding_id.has_value(), e.second.refused);
        });
    };
    while (!stop.stop_requested()) {
        std::vector<std::string> ids;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, any_waits)) {
                return;
            }
            changed_.wait_for(lock, stop, retry_, [] { return false; });
            for (const auto& [id, entry] : entries_) {
                if (waits(entry.binding_id.has_value(), entry.refused)) {
                    ids.push_back(id);
                }
            }
        }
        for (const auto& id : ids) {
            // One failure means the BSF is still away: the others would fail too, slowly.
            if (stop.stop_requested() || try_once(id) == Result::Again) {
                break;
            }
        }
    }
}

} // namespace pcf
