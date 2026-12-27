#include "stores.hpp"

#include <algorithm>

namespace nsacf {

std::string slice_key(std::int64_t sst, const std::optional<std::string>& sd) {
    std::string key = std::to_string(sst);
    if (sd.has_value() && !sd->empty()) {
        key += "-" + *sd;
    }
    return key;
}

std::int64_t SliceAdmissionStore::Limit::available() const {
    std::int64_t given = 0;
    for (const auto& [holder, share] : shares) {
        given += share.maximum;
    }
    return maximum - given - static_cast<std::int64_t>(entries.size());
}

SliceAdmissionStore::Limit* SliceAdmissionStore::find(Kind kind, const std::string& slice) {
    const auto it = slices_.find(slice);
    return it == slices_.end() ? nullptr : &it->second.of(kind);
}

void SliceAdmissionStore::configure(const std::string& slice,
                                    std::int64_t max_ues,
                                    std::int64_t max_pdus) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = slices_[slice];
    s.ues.maximum = max_ues;
    s.pdus.maximum = max_pdus;
}

void SliceAdmissionStore::set_maximum(Kind kind, const std::string& slice, std::int64_t maximum) {
    std::lock_guard<std::mutex> lock(mutex_);
    slices_[slice].of(kind).maximum = maximum;
}

void SliceAdmissionStore::remove(const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    slices_.erase(slice);
}

std::optional<std::pair<std::int64_t, std::int64_t>>
SliceAdmissionStore::quotas(const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = slices_.find(slice);
    if (it == slices_.end()) {
        return std::nullopt;
    }
    return std::make_pair(it->second.ues.maximum, it->second.pdus.maximum);
}

std::optional<std::int64_t> SliceAdmissionStore::maximum(Kind kind, const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(kind, slice);
    return limit == nullptr ? std::nullopt : std::optional(limit->maximum);
}

std::vector<std::string> SliceAdmissionStore::slices() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [key, slice] : slices_) {
        out.push_back(key);
    }
    return out;
}

AdmissionResult
SliceAdmissionStore::admit(Kind kind, const std::string& slice, const std::string& entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    AdmissionResult result;
    auto* limit = find(kind, slice);
    if (limit == nullptr) {
        return result; // slice_known stays false
    }
    result.slice_known = true;
    result.maximum = limit->maximum;
    // Already counted: admitted, but not counted twice. See stores.hpp on why this matters.
    result.admitted = limit->entries.contains(entry);
    if (!result.admitted && limit->available() > 0) {
        limit->entries.insert(entry);
        result.admitted = true;
    }
    result.current = static_cast<std::int64_t>(limit->entries.size());
    return result;
}

bool SliceAdmissionStore::release(Kind kind, const std::string& slice, const std::string& entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* limit = find(kind, slice);
    return limit != nullptr && limit->entries.erase(entry) != 0;
}

bool SliceAdmissionStore::holds(Kind kind, const std::string& slice, const std::string& entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(kind, slice);
    return limit != nullptr && limit->entries.contains(entry);
}

std::int64_t SliceAdmissionStore::ue_count(const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(Kind::Ues, slice);
    return limit == nullptr ? 0 : static_cast<std::int64_t>(limit->entries.size());
}

std::int64_t SliceAdmissionStore::pdu_count(const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(Kind::Pdus, slice);
    return limit == nullptr ? 0 : static_cast<std::int64_t>(limit->entries.size());
}

std::optional<std::int64_t> SliceAdmissionStore::grow_share(Kind kind,
                                                            const std::string& slice,
                                                            const std::string& holder,
                                                            std::int64_t step,
                                                            std::int64_t reserve,
                                                            std::optional<std::int64_t> cap) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* limit = find(kind, slice);
    if (limit == nullptr) {
        return std::nullopt;
    }
    const auto it = limit->shares.find(holder);
    const auto held = it == limit->shares.end() ? 0 : it->second.maximum;
    auto more = std::min(step, limit->available() - reserve);
    if (cap.has_value()) {
        more = std::min(more, *cap - held);
    }
    if (more <= 0) {
        return std::nullopt;
    }
    limit->shares[holder] = {held + more, std::chrono::steady_clock::now()};
    return held + more;
}

bool SliceAdmissionStore::set_share(
    Kind kind,
    const std::string& slice,
    const std::string& holder,
    std::int64_t maximum,
    std::optional<std::chrono::steady_clock::time_point> unchanged_since) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* limit = find(kind, slice);
    if (limit == nullptr) {
        return false;
    }
    const auto it = limit->shares.find(holder);
    if (unchanged_since.has_value() && it != limit->shares.end() &&
        it->second.changed > *unchanged_since) {
        return false;
    }
    limit->shares[holder] = {maximum, std::chrono::steady_clock::now()};
    return true;
}

std::optional<SliceAdmissionStore::Share>
SliceAdmissionStore::share(Kind kind, const std::string& slice, const std::string& holder) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(kind, slice);
    if (limit == nullptr) {
        return std::nullopt;
    }
    const auto it = limit->shares.find(holder);
    if (it == limit->shares.end()) {
        return std::nullopt;
    }
    return Share{kind, slice, holder, it->second.maximum, it->second.changed};
}

std::vector<SliceAdmissionStore::Share> SliceAdmissionStore::shares() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Share> out;
    for (auto& [key, slice] : slices_) {
        for (const auto kind : {Kind::Ues, Kind::Pdus}) {
            for (const auto& [holder, given] : slice.of(kind).shares) {
                out.push_back({kind, key, holder, given.maximum, given.changed});
            }
        }
    }
    return out;
}

void SliceAdmissionStore::drop_holder(const std::string& holder) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [key, slice] : slices_) {
        slice.ues.shares.erase(holder);
        slice.pdus.shares.erase(holder);
    }
}

std::int64_t SliceAdmissionStore::available(Kind kind, const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(kind, slice);
    return limit == nullptr ? 0 : limit->available();
}

std::string SacSubscriptionStore::create(SacSubscriptionRecord record) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = "sac-sub-" + std::to_string(next_id_++);
    record.id = id;
    subscriptions_[id] = std::move(record);
    return id;
}

std::optional<std::string> SacSubscriptionStore::get_raw(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(id);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    return it->second.raw;
}

bool SacSubscriptionStore::replace(const std::string& id, SacSubscriptionRecord record) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(id);
    if (it == subscriptions_.end()) {
        return false;
    }
    record.id = id;
    it->second = std::move(record);
    return true;
}

std::vector<SacSubscriptionRecord> SacSubscriptionStore::active_snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::system_clock::now();
    std::erase_if(subscriptions_, [now](const auto& entry) {
        return entry.second.expires_at.has_value() && *entry.second.expires_at <= now;
    });
    std::vector<SacSubscriptionRecord> out;
    out.reserve(subscriptions_.size());
    for (const auto& [id, record] : subscriptions_) {
        if (record.active) {
            out.push_back(record);
        }
    }
    return out;
}

std::optional<std::int64_t> SacSubscriptionStore::record_report_sent(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(id);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    if (!it->second.remain_reports.has_value()) {
        return std::nullopt; // no maxReports: reports are unbounded, which is legal
    }
    auto& remaining = *it->second.remain_reports;
    if (remaining > 0) {
        --remaining;
    }
    if (remaining == 0) {
        it->second.active = false;
    }
    return remaining;
}

std::optional<bool> EacModeStore::set_active(const std::string& slice, bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(slice);
    const bool previous = it != active_.end() && it->second;
    if (it != active_.end() && previous == active) {
        return std::nullopt;
    }
    if (it == active_.end() && !active) {
        // Never activated and still inactive: nothing changed, so nothing to notify.
        active_[slice] = false;
        return std::nullopt;
    }
    active_[slice] = active;
    return active;
}

void EacModeStore::remember_notification_uri(const std::string& uri) {
    std::lock_guard<std::mutex> lock(mutex_);
    notification_uri_ = uri;
}

std::optional<std::string> EacModeStore::notification_uri() {
    std::lock_guard<std::mutex> lock(mutex_);
    return notification_uri_;
}

bool SacSubscriptionStore::remove(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscriptions_.erase(id) != 0;
}

} // namespace nsacf
