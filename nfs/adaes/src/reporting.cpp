#include "reporting.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace adaes {

using nlohmann::json;

namespace {

std::int64_t milliseconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}
std::optional<Clock::time_point> time_in(const json& stored, const char* name) {
    return stored.contains(name) ? std::optional(Clock::time_point(std::chrono::milliseconds(
                                       stored.at(name).get<std::int64_t>())))
                                 : std::nullopt;
}

} // namespace

tl::expected<Rules, std::string> parse_rules(const json& reporting) {
    Rules out;
    if (reporting.is_null()) {
        return out;
    }
    for (const char* name : {"sampRatio",
                             "partitionCriteria",
                             "grpRepTime",
                             "notifFlag",
                             "notifFlagInstruct",
                             "mutingSetting"}) {
        if (reporting.contains(name)) {
            return tl::make_unexpected(std::string(name) + " is not supported");
        }
    }
    out.at_once = reporting.value("immRep", false);
    out.most = reporting.value("maxReportNbr", std::int64_t{0});
    out.period = std::chrono::seconds(reporting.value("repPeriod", 0));
    const auto method =
        reporting.value("notifMethod", out.period.count() > 0 ? "PERIODIC" : "ON_EVENT_DETECTION");
    if (method == "PERIODIC") {
        out.when = Rules::When::Period;
        if (out.period.count() < 1) {
            return tl::make_unexpected("repPeriod is needed for periodic reports");
        }
    } else if (method == "ONE_TIME") {
        out.when = Rules::When::Once;
        out.most = 1;
    } else if (method != "ON_EVENT_DETECTION") {
        return tl::make_unexpected("notifMethod: " + method + " is not known");
    }
    if (reporting.contains("monDur")) {
        out.until = sbi_core::parse_rfc3339(reporting.at("monDur").get<std::string>());
        if (!out.until.has_value() || *out.until <= Clock::now()) {
            return tl::make_unexpected("monDur is not a time to come");
        }
    }
    return out;
}

json reporting_of(const json& content) {
    return content.value("reportReq", content.value("repReq", json()));
}

json to_json(const Listener& listener) {
    json out{{"owner", listener.owner},
             {"kind", listener.kind},
             {"content", listener.content},
             {"sent", listener.sent},
             {"told", listener.told}};
    if (listener.expires.has_value()) {
        out["expires"] = milliseconds(*listener.expires);
    }
    if (listener.last.has_value()) {
        out["last"] = milliseconds(*listener.last);
    }
    return out;
}

Listener listener_of(const json& stored) {
    return {.owner = stored.at("owner").get<std::string>(),
            .kind = stored.at("kind").get<std::string>(),
            .content = stored.at("content"),
            .expires = time_in(stored, "expires"),
            .last = time_in(stored, "last"),
            .sent = stored.at("sent").get<std::int64_t>(),
            .told = stored.at("told")};
}

bool due(const Listener& listener, const Rules& rules, const json& essence, Clock::time_point now) {
    if (rules.most > 0 && listener.sent >= rules.most) {
        return false;
    }
    if (rules.when == Rules::When::Period) {
        return !listener.last.has_value() || now - *listener.last >= rules.period;
    }
    return essence != listener.told;
}

Reporting::Reporting(ue_tracking::Resources& subscriptions,
                     std::map<std::string, Kind> kinds,
                     const sbi_core::http2::TlsConfig& tls)
    : subscriptions_(subscriptions), kinds_(std::move(kinds)), client_(tls) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void Reporting::look() {
    if (looking_.exchange(true)) {
        return; // it is waiting and will see this too
    }
    if (!worker_.try_post([this] {
            looking_ = false;
            tell();
        })) {
        looking_ = false;
    }
}

void Reporting::tell() {
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto listener = listener_of(stored);
        const auto now = Clock::now();
        if (listener.over(now)) {
            subscriptions_.remove(id);
            continue;
        }
        const auto rules = parse_rules(reporting_of(listener.content));
        const auto known = kinds_.find(listener.kind);
        if (!rules.has_value() || known == kinds_.end()) {
            continue; // it was checked when it came; another version may have kept it
        }
        const auto result = known->second.result(listener.content);
        if (!result.has_value()) {
            continue;
        }
        const auto essence = known->second.essence(*result);
        if (!due(listener, *rules, essence, now) ||
            !send(listener.content.at("notifUri").get<std::string>(),
                  known->second.notification(id, listener.content, *result))) {
            continue; // the next look tries again
        }
        // It may have been removed meanwhile.
        if (auto latest = subscriptions_.get(id); latest.has_value()) {
            auto told = listener_of(*latest);
            told.last = now;
            told.told = essence;
            ++told.sent;
            if (rules->most > 0 && told.sent >= rules->most) {
                subscriptions_.remove(id); // it has all it asked for
            } else {
                subscriptions_.replace(id, to_json(told));
            }
        }
    }
}

bool Reporting::send(const std::string& uri, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = uri;
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("adaes: a notification was not taken: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }
    return true;
}

} // namespace adaes
