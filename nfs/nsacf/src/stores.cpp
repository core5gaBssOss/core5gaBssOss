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

namespace {

const char* name_of(Kind kind) {
    return kind == Kind::Ues ? "ues" : "pdus";
}

} // namespace

// Entries are kept one by one, so that an admission writes one small value: the key is a JSON array
// of the kind, what it is, the slice and its name; the value is the share, or 0.
SliceAdmissionStore::SliceAdmissionStore(nf_config::StateMap* state) : state_(state) {
    if (state_ == nullptr) {
        return;
    }
    for (const auto& [key, value] : state_->load()) {
        const auto of = nlohmann::json::parse(key);
        auto& limit =
            earlier_[of.at(2).get<std::string>()].of(of.at(0) == "ues" ? Kind::Ues : Kind::Pdus);
        const auto name = of.at(3).get<std::string>();
        if (of.at(1) == "entry") {
            limit.entries.insert(name);
        } else {
            limit.shares[name] = {std::stoll(value), std::chrono::steady_clock::now()};
        }
    }
}

SliceAdmissionStore::Slice& SliceAdmissionStore::added(const std::string& slice) {
    if (const auto it = slices_.find(slice); it != slices_.end()) {
        return it->second;
    }
    auto earlier = earlier_.extract(slice);
    return slices_.emplace(slice, earlier.empty() ? Slice{} : std::move(earlier.mapped()))
        .first->second;
}

void SliceAdmissionStore::keep(Kind kind, const std::string& slice, const std::string& entry) {
    if (state_ != nullptr) {
        state_->put(nlohmann::json{name_of(kind), "entry", slice, entry}.dump(), "0");
    }
}

void SliceAdmissionStore::keep_share(Kind kind,
                                     const std::string& slice,
                                     const std::string& holder,
                                     std::int64_t maximum) {
    if (state_ != nullptr) {
        state_->put(nlohmann::json{name_of(kind), "share", slice, holder}.dump(),
                    std::to_string(maximum));
    }
}

void SliceAdmissionStore::forget(Kind kind,
                                 const char* what,
                                 const std::string& slice,
                                 const std::string& name) {
    if (state_ != nullptr) {
        state_->remove(nlohmann::json{name_of(kind), what, slice, name}.dump());
    }
}

SliceAdmissionStore::Limit* SliceAdmissionStore::find(Kind kind, const std::string& slice) {
    const auto it = slices_.find(slice);
    return it == slices_.end() ? nullptr : &it->second.of(kind);
}

void SliceAdmissionStore::configure(const std::string& slice,
                                    std::int64_t max_ues,
                                    std::int64_t max_pdus) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = added(slice);
    s.ues.maximum = max_ues;
    s.pdus.maximum = max_pdus;
}

void SliceAdmissionStore::set_maximum(Kind kind, const std::string& slice, std::int64_t maximum) {
    std::lock_guard<std::mutex> lock(mutex_);
    added(slice).of(kind).maximum = maximum;
}

void SliceAdmissionStore::remove(const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = slices_.find(slice);
    if (it == slices_.end()) {
        return;
    }
    for (const auto kind : {Kind::Ues, Kind::Pdus}) {
        for (const auto& entry : it->second.of(kind).entries) {
            forget(kind, "entry", slice, entry);
        }
        for (const auto& [holder, given] : it->second.of(kind).shares) {
            forget(kind, "share", slice, holder);
        }
    }
    slices_.erase(it);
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
        keep(kind, slice, entry);
        result.admitted = true;
    }
    result.current = static_cast<std::int64_t>(limit->entries.size());
    return result;
}

bool SliceAdmissionStore::release(Kind kind, const std::string& slice, const std::string& entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* limit = find(kind, slice);
    if (limit == nullptr || limit->entries.erase(entry) == 0) {
        return false;
    }
    forget(kind, "entry", slice, entry);
    return true;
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
    keep_share(kind, slice, holder, held + more);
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
    keep_share(kind, slice, holder, maximum);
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
        for (const auto kind : {Kind::Ues, Kind::Pdus}) {
            if (slice.of(kind).shares.erase(holder) != 0) {
                forget(kind, "share", key, holder);
            }
        }
    }
}

std::int64_t SliceAdmissionStore::available(Kind kind, const std::string& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* limit = find(kind, slice);
    return limit == nullptr ? 0 : limit->available();
}

void to_json(nlohmann::json& j, const SacSubscriptionRecord& r) {
    const auto or_null = [](const auto& v) { return v.has_value() ? nlohmann::json(*v) : nullptr; };
    auto slices = nlohmann::json::array();
    for (const auto& [sst, sd] : r.slices) {
        slices.push_back({{"sst", sst}, {"sd", or_null(sd)}});
    }
    j = {{"id", r.id},
         {"notify_uri", r.notify_uri},
         {"event_type", r.event_type},
         {"event_trigger", r.event_trigger},
         {"slices", slices},
         {"threshold_absolute", or_null(r.threshold_absolute)},
         {"threshold_percent", or_null(r.threshold_percent)},
         {"remain_reports", or_null(r.remain_reports)},
         {"period_seconds", r.period_seconds},
         {"expires_at_ms", nullptr},
         {"correlation_id", or_null(r.correlation_id)},
         {"active", r.active},
         {"raw", r.raw}};
    if (r.expires_at.has_value()) {
        j["expires_at_ms"] =
            std::chrono::duration_cast<std::chrono::milliseconds>(r.expires_at->time_since_epoch())
                .count();
    }
}

void from_json(const nlohmann::json& j, SacSubscriptionRecord& r) {
    const auto read = [&j](const char* name, auto& into) {
        if (!j.at(name).is_null()) {
            into = j.at(name).get<typename std::remove_reference_t<decltype(into)>::value_type>();
        }
    };
    r.id = j.at("id");
    r.notify_uri = j.at("notify_uri");
    r.event_type = j.at("event_type");
    r.event_trigger = j.at("event_trigger");
    for (const auto& slice : j.at("slices")) {
        r.slices.emplace_back(slice.at("sst").get<std::int64_t>(),
                              slice.at("sd").is_null()
                                  ? std::nullopt
                                  : std::optional(slice.at("sd").get<std::string>()));
    }
    read("threshold_absolute", r.threshold_absolute);
    read("threshold_percent", r.threshold_percent);
    read("remain_reports", r.remain_reports);
    r.period_seconds = j.at("period_seconds");
    if (!j.at("expires_at_ms").is_null()) {
        r.expires_at = std::chrono::system_clock::time_point(
            std::chrono::milliseconds(j.at("expires_at_ms").get<std::int64_t>()));
    }
    read("correlation_id", r.correlation_id);
    r.active = j.at("active");
    r.raw = j.at("raw");
}

std::string SacSubscriptionStore::create(SacSubscriptionRecord record) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = "sac-sub-" + std::to_string(next_id_++);
    record.id = id;
    subscriptions_.put(id, std::move(record));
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
    subscriptions_.put(id, std::move(record));
    return true;
}

std::vector<SacSubscriptionRecord> SacSubscriptionStore::active_snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::system_clock::now();
    for (auto it = subscriptions_.begin(); it != subscriptions_.end();) {
        const auto& ends = it->second.expires_at;
        it = ends.has_value() && *ends <= now ? subscriptions_.erase(it) : std::next(it);
    }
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
    auto next = it->second;
    auto& remaining = *next.remain_reports;
    if (remaining > 0) {
        --remaining;
    }
    if (remaining == 0) {
        next.active = false;
    }
    return subscriptions_.put(id, std::move(next)).remain_reports;
}

std::optional<bool> EacModeStore::set_active(const std::string& slice, bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(slice);
    const bool previous = it != active_.end() && it->second.get<bool>();
    if (it != active_.end() && previous == active) {
        return std::nullopt;
    }
    if (it == active_.end() && !active) {
        // Never activated and still inactive: nothing changed, so nothing to notify.
        active_.put(slice, false);
        return std::nullopt;
    }
    active_.put(slice, active);
    return active;
}

void EacModeStore::remember_notification_uri(const std::string& uri) {
    std::lock_guard<std::mutex> lock(mutex_);
    active_.put("", uri);
}

std::optional<std::string> EacModeStore::notification_uri() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = active_.find("");
    return it == active_.end() ? std::nullopt : std::optional(it->second.get<std::string>());
}

bool SacSubscriptionStore::remove(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscriptions_.erase(id) != 0;
}

} // namespace nsacf
