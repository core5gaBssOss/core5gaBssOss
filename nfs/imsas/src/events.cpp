#include "events.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace imsas {

namespace {

using nlohmann::json;

tl::unexpected<Refusal> incorrect(const std::string& pointer, const std::string& reason) {
    return tl::unexpected(Refusal{.status = 400,
                                  .cause = "MANDATORY_IE_INCORRECT",
                                  .detail = pointer + ": " + reason,
                                  .pointer = pointer});
}

tl::unexpected<Refusal> not_allowed(const std::string& detail) {
    return tl::unexpected(
        Refusal{.status = 403, .cause = "OPERATION_NOT_ALLOWED", .detail = detail, .pointer = {}});
}

// AdcReport.adcStatus / BdcReport.bdcStatus: ..._ESTABLISHED, ..._RELEASED.
json report_info(const std::string& event) {
    const bool bootstrap = event.starts_with("BDC");
    const std::string status = std::string(bootstrap ? "BDC" : "ADC") +
                               (event.ends_with("RELEASE") ? "_RELEASED" : "_ESTABLISHED");
    return bootstrap ? json{{"bdcReport", {{"bdcStatus", status}}}}
                     : json{{"adcReport", {{"adcStatus", status}}}};
}

// Every condition of one filter holds; one filter of several is enough.
bool passes(const json& configuration, const Happening& what) {
    const auto filters = configuration.find("imsEventFilters");
    if (filters == configuration.end() || filters->empty()) {
        return true;
    }
    return std::ranges::any_of(*filters, [&](const json& f) {
        const auto same = [&](const char* key, const std::string& value) {
            return !f.contains(key) || f.at(key) == value;
        };
        return same("callingId", what.calling) && same("calledId", what.called) &&
               same("sessionId", what.session) &&
               (!f.contains("appBindingInfo") ||
                what.applications.contains(
                    f.at("appBindingInfo").at("applicationId").get<std::string>()));
    });
}

std::string user_of(const json& body) {
    return body.value("subscriberId", "");
}

std::pair<std::string, std::string> consumer_key(const json& body) {
    return {body.at("notificationURI").get<std::string>(),
            body.at("notificationCorrelationId").get<std::string>()};
}

} // namespace

tl::expected<Events::Subscription, Refusal> Events::read(json body) const {
    // Table 6.4.6.2.2-1.
    for (const char* key : {"notificationURI", "notificationCorrelationId"}) {
        if (body.value(key, "").empty()) {
            return tl::unexpected(Refusal{.status = 400,
                                          .cause = "MANDATORY_IE_MISSING",
                                          .detail = std::string("/") + key + ": missing",
                                          .pointer = std::string("/") + key});
        }
    }
    if (user_of(body).empty() != body.value("anyUeInd", false)) {
        return incorrect("/subscriberId", "either a subscriber or anyUeInd true");
    }
    if (body.at("eventList").empty()) {
        return incorrect("/eventList", "empty");
    }
    for (const auto& [reference, event] : body.at("eventList").items()) {
        std::uint64_t number = 0;
        const auto* end = reference.data() + reference.size();
        if (const auto r = std::from_chars(reference.data(), end, number);
            r.ec != std::errc{} || r.ptr != end) {
            return incorrect("/eventList", "a key is not a 64-bit unsigned integer");
        }
        const auto name = event.at("imsEvent").get<std::string>();
        if (!supported_events().contains(name)) {
            return not_allowed("this IMS AS does not detect " + name);
        }
        for (const auto& filter : event.value("imsEventFilters", json::array())) {
            const auto app = filter.value("appBindingInfo", json::object());
            if (filter.contains("imsTranspFilter") || app.contains("plmnId") ||
                app.contains("appDcInfo") || app.contains("appDcInfoList")) {
                return not_allowed("this IMS AS cannot decide a filter of " + name);
            }
        }
    }

    // TS 29.571 table 5.11.4.8 with its notes.
    Subscription s;
    auto options = body.value("imsReportingOptions", json::object());
    const auto max = options.value("maxNumOfReports", std::int64_t{0});
    if (options.contains("maxNumOfReports") && max < 1) {
        return incorrect("/imsReportingOptions/maxNumOfReports", "less than 1");
    }
    const bool once =
        options.value("oneTimeNotification", false) || options.value("oneTimeReport", false);
    s.allowed = once ? 1 : (max > 0 ? max : -1);
    if (options.value("reportMode", "ON_EVENT_DETECTION") == "PERIODIC") {
        s.period = std::chrono::seconds(options.value("reportPeriod", std::int64_t{0}));
        if (s.period < std::chrono::seconds(1)) {
            return incorrect("/imsReportingOptions/reportPeriod", "PERIODIC needs one");
        }
        if (!options.contains("maxNumOfReports") && !options.contains("expiry")) {
            return incorrect("/imsReportingOptions/expiry",
                             "PERIODIC needs maxNumOfReports or expiry");
        }
        s.next_report = now_() + s.period;
    }
    std::optional<Clock::time_point> proposed;
    if (options.contains("expiry")) {
        proposed = sbi_core::parse_rfc3339(options.at("expiry").get<std::string>());
        if (!proposed) {
            return incorrect("/imsReportingOptions/expiry", "not a date-time");
        }
        if (*proposed <= now_()) {
            return incorrect("/imsReportingOptions/expiry", "has passed");
        }
    }
    s.expires_at = sbi_core::confirm_expiry(proposed, now_(), settings_.max_lifetime);
    options["expiry"] = sbi_core::format_rfc3339(s.expires_at);
    body["imsReportingOptions"] = std::move(options);
    s.body = std::move(body);
    return s;
}

json Events::current(const json& body) const {
    json reports = json::array();
    std::optional<std::vector<Happening>> now;
    for (const auto& [reference, event] : body.at("eventList").items()) {
        if (!event.value("reqCurrentStatus", false)) {
            continue;
        }
        if (!now) {
            const auto user = user_of(body);
            now = status_(user.empty() ? std::nullopt : std::optional(user));
        }
        for (const auto& what : *now) {
            // The status of a release event is that the channel is there, or it is not known.
            const auto name = event.at("imsEvent").get<std::string>();
            if (what.event.substr(0, 3) == name.substr(0, 3) && passes(event, what)) {
                reports.push_back({{"imsEvent", name},
                                   {"referenceId", std::stoull(reference)},
                                   {"eventReport", report_info(what.event)},
                                   {"sessionId", what.session}});
            }
        }
    }
    return reports;
}

Events::Accepted Events::accepted(const std::string& id, Subscription& s) {
    // The status is asked for outside the lock by the callers that need it.
    auto shown = s.body;
    shown["subscriptionId"] = id;
    if (s.allowed >= 0 && s.made >= s.allowed) {
        shown["imsReportingOptions"]["expiry"] = sbi_core::format_rfc3339(now_());
    }
    return {.id = id, .subscription = std::move(shown), .reports = json::array()};
}

void Events::put(const std::string& id, Subscription s) {
    id_of_[consumer_key(s.body)] = id;
    ids_of_user_[user_of(s.body)].insert(id);
    by_id_[id] = std::move(s);
}

tl::expected<Events::Accepted, Refusal> Events::create(const std::string& consumer, json body) {
    auto s = read(std::move(body));
    if (!s) {
        return tl::unexpected(s.error());
    }
    auto reports = current(s->body);
    const std::scoped_lock lock(mutex_);
    std::string id;
    if (const auto it = id_of_.find(consumer_key(s->body)); it != id_of_.end()) {
        id = it->second;
        s->made = by_id_.at(id).made;
        s->waiting = std::move(by_id_.at(id).waiting);
        detach(id);
    } else {
        id = sbi_core::generate_uuid_v4();
    }
    if (quota_.try_admit(id, consumer)) {
        return tl::unexpected(Refusal{.status = 500,
                                      .cause = "INSUFFICIENT_RESOURCES",
                                      .detail = "this IMS AS's store limit is reached",
                                      .pointer = {}});
    }
    // "a single notification or status report": the status was it.
    if (!reports.empty() && s->body.at("imsReportingOptions").value("oneTimeReport", false)) {
        s->made = 1;
    }
    auto out = accepted(id, *s);
    out.reports = std::move(reports);
    put(id, std::move(*s));
    return out;
}

tl::expected<Events::Accepted, Refusal> Events::replace(const std::string& id, json body) {
    auto s = read(std::move(body));
    if (!s) {
        return tl::unexpected(s.error());
    }
    const std::scoped_lock lock(mutex_);
    const auto it = by_id_.find(id);
    if (it == by_id_.end() || it->second.expires_at <= now_()) {
        return tl::unexpected(Refusal{.status = 404,
                                      .cause = "SUBSCRIPTION_NOT_FOUND",
                                      .detail = "no such subscription",
                                      .pointer = {}});
    }
    if (const auto other = id_of_.find(consumer_key(s->body));
        other != id_of_.end() && other->second != id) {
        return not_allowed("another subscription has this notification URI and correlation ID");
    }
    s->made = it->second.made;
    s->waiting = std::move(it->second.waiting);
    const auto own_id = id; // `id` may be the key that goes
    detach(own_id);
    auto out = accepted(own_id, *s);
    put(own_id, std::move(*s));
    return out;
}

std::optional<json> Events::get(const std::string& id) {
    const std::scoped_lock lock(mutex_);
    const auto it = by_id_.find(id);
    if (it == by_id_.end() || it->second.expires_at <= now_()) {
        return std::nullopt;
    }
    return std::make_optional<json>(accepted(id, it->second).subscription);
}

bool Events::remove(const std::string& id) {
    const std::scoped_lock lock(mutex_);
    if (!by_id_.contains(id)) {
        return false;
    }
    erase(id);
    return true;
}

void Events::detach(const std::string& id) {
    const auto it = by_id_.find(id);
    if (it == by_id_.end()) {
        return;
    }
    id_of_.erase(consumer_key(it->second.body));
    if (const auto user = ids_of_user_.find(user_of(it->second.body)); user != ids_of_user_.end()) {
        user->second.erase(id);
        if (user->second.empty()) {
            ids_of_user_.erase(user);
        }
    }
    by_id_.erase(it);
}

void Events::erase(const std::string& id) {
    detach(id);
    quota_.release(id);
}

void Events::deliver(const std::string& id, Subscription& s, json notifications) {
    ++s.made;
    notify_(id,
            s.body.at("notificationURI").get<std::string>(),
            {{"eventNotifications", std::move(notifications)},
             {"notificationCorrelationId", s.body.at("notificationCorrelationId")}});
}

void Events::happened(const Happening& what) {
    const auto now = now_();
    const std::scoped_lock lock(mutex_);
    for (const auto& key : {what.user, std::string{}}) {
        const auto ids = ids_of_user_.find(key);
        if (ids == ids_of_user_.end()) {
            continue;
        }
        for (const auto& id : ids->second) {
            auto& s = by_id_.at(id);
            if (s.expires_at <= now || (s.allowed >= 0 && s.made >= s.allowed)) {
                continue;
            }
            json notifications = json::array();
            for (const auto& [reference, event] : s.body.at("eventList").items()) {
                if (event.at("imsEvent") == what.event && passes(event, what)) {
                    notifications.push_back({{"event", what.event},
                                             {"referenceId", std::stoull(reference)},
                                             {"subscriberId", what.user},
                                             {"timestamp", sbi_core::format_rfc3339(now)},
                                             {"eventReport", report_info(what.event)},
                                             {"sessionId", what.session}});
                }
            }
            if (notifications.empty()) {
                continue;
            }
            if (s.period.count() == 0) {
                deliver(id, s, std::move(notifications));
                continue;
            }
            constexpr std::size_t kMaxWaiting = 1000;
            for (auto& n : notifications) {
                if (s.waiting.size() < kMaxWaiting) {
                    s.waiting.push_back(std::move(n));
                }
            }
        }
    }
}

void Events::tick() {
    const auto now = now_();
    const std::scoped_lock lock(mutex_);
    std::vector<std::string> over;
    for (auto& [id, s] : by_id_) {
        const bool ends = s.expires_at <= now;
        if (s.period.count() > 0 && (ends || s.next_report <= now)) {
            s.next_report = now + s.period;
            if (!s.waiting.empty() && (s.allowed < 0 || s.made < s.allowed)) {
                deliver(id, s, std::exchange(s.waiting, json::array()));
            }
        }
        if (ends) {
            over.push_back(id);
        }
    }
    for (const auto& id : over) {
        erase(id);
    }
}

std::size_t Events::size() const {
    const std::scoped_lock lock(mutex_);
    return by_id_.size();
}

} // namespace imsas
