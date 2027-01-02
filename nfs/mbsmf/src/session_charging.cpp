#include "session_charging.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

// A record: "payer", "about" (MBSSessionChargingInformation), "since" (seconds), "rating_group",
// "chf", "at" (the resource at the CHF, empty before), "next" (invocation sequence number),
// "granted" and "told" (octets), "free" (the CHF has no price), "final" (octets, or null),
// "request" (what waits for its answer, or null) with "octets" and "kind".

namespace mbsmf {

using nlohmann::json;

namespace {
constexpr int kMostAtOnce = 200; // grants that are fetched in one round

std::int64_t seconds_of(Time at) {
    return at.time_since_epoch().count();
}
} // namespace

SessionCharging::SessionCharging(nf_config::StateMap& kept,
                                 Settings settings,
                                 std::string instance_id,
                                 Ask ask,
                                 Sent sent,
                                 Stop stop)
    : kept_(kept), instance_id_(std::move(instance_id)), ask_(std::move(ask)),
      sent_(std::move(sent)), stop_(std::move(stop)), settings_(std::move(settings)) {
    for (const auto& [ref, text] : kept_.load()) {
        records_[ref] = json::parse(text);
    }
}

void SessionCharging::set(Settings settings) {
    const std::lock_guard lock(mutex_);
    settings_ = std::move(settings);
}
SessionCharging::Settings SessionCharging::settings() const {
    const std::lock_guard lock(mutex_);
    return settings_;
}
void SessionCharging::keep(const std::string& ref, const json& record) {
    kept_.put(ref, record.dump());
    const std::lock_guard lock(mutex_);
    auto& mine = records_[ref];
    // ended() can have come meanwhile.
    const auto last = mine.is_object() ? mine.value("final", json()) : json();
    mine = record;
    if (mine.at("final").is_null() && !last.is_null()) {
        mine["final"] = last;
        kept_.put(ref, mine.dump());
    }
}
void SessionCharging::forget(const std::string& ref) {
    kept_.remove(ref);
    const std::lock_guard lock(mutex_);
    records_.erase(ref);
}

bool SessionCharging::starts_now(const json& kept, Time now) const {
    const auto& session = kept.at("session");
    if (!session.contains("startTime")) {
        return true;
    }
    const auto at = sbi_core::parse_rfc3339_to_time_t(session.at("startTime").get<std::string>());
    return !at.has_value() || *at <= seconds_of(now);
}

// Table 6.1.1.2-1.
json SessionCharging::request(const json& record, Time now) const {
    return {
        {"tenantIdentifier", record.at("payer")},
        {"nfConsumerIdentification", {{"nodeFunctionality", "MB_SMF"}, {"nFName", instance_id_}}},
        {"invocationTimeStamp", sbi_core::format_rfc3339(now)},
        {"invocationSequenceNumber", record.at("next")},
        {"mBSSessionChargingInformation", record.at("about")}};
}

SessionCharging::Answer SessionCharging::exchange(const std::string& ref, json& record) {
    const auto waits = record.at("request");
    const auto& body = waits.at("body");
    const auto kind = waits.at("kind").get<std::string>();
    const auto root =
        record.at("chf").get<std::string>() + "/nchf-convergedcharging/v3/chargingdata";
    const auto url =
        kind == "create" ? root : root + "/" + record.at("at").get<std::string>() + "/" + kind;
    const auto resp =
        ask_(url,
             body.dump(),
             instance_id_ + "-" + ref + "-" + std::to_string(record.at("next").get<int>()));
    if (!resp.has_value() || resp->status >= 500 || resp->status == 429) {
        return Answer::None;
    }
    record["request"] = nullptr;
    record["next"] = record.at("next").get<int>() + 1;
    if (resp->status < 200 || resp->status >= 300) {
        spdlog::warn("mbsmf: the CHF refuses to charge session {}: {}", ref, resp->status);
        return Answer::Refused;
    }
    record["told"] = waits.at("octets");
    if (kind == "create") {
        const auto at = resp->headers.find("location");
        if (at == resp->headers.end()) {
            return Answer::Refused;
        }
        record["at"] = at->second.substr(at->second.rfind('/') + 1);
    }
    if (kind == "release") {
        return Answer::Granted;
    }
    const auto answer = json::parse(resp->body, nullptr, false);
    for (const auto& one : answer.is_object()
                               ? answer.value("multipleUnitInformation", json::array())
                               : json::array()) {
        if (one.contains("resultCode") && one.at("resultCode") != "SUCCESS") {
            return Answer::No_credit;
        }
        const auto granted = one.value("grantedUnit", json::object());
        const auto more = granted.value("totalVolume", std::uint64_t{0});
        record["free"] = more == 0; // a price that is not by volume, or none
        record["granted"] = record.at("granted").get<std::uint64_t>() + more;
    }
    return Answer::Granted;
}

// What was used since the last report, and the wish for more.
void SessionCharging::report(
    const std::string& ref, json& record, std::uint64_t octets, bool last, Time now) {
    const auto told = record.at("told").get<std::uint64_t>();
    json container{
        {"localSequenceNumber", record.at("next")},
        {"triggerTimestamp", sbi_core::format_rfc3339(now)},
        {"time",
         std::max<std::int64_t>(seconds_of(now) - record.at("counted").get<std::int64_t>(), 0)},
        {"downlinkVolume", octets > told ? octets - told : 0}};
    record["counted"] = seconds_of(now);
    json usage{{"ratingGroup", record.at("rating_group")},
               {"usedUnitContainer", json::array({std::move(container)})}};
    if (last) {
        record["about"]["mBSEndTime"] = sbi_core::format_rfc3339(now);
    } else {
        usage["requestedUnit"] = json::object();
    }
    auto body = request(record, now);
    body["multipleUnitUsage"] = json::array({std::move(usage)});
    record["request"] = {{"kind", last ? "release" : "update"},
                         {"octets", std::max(octets, told)},
                         // Read back through the generated type, so a wrong shape fails here.
                         {"body", body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>()}};
    keep(ref, record);
}

std::optional<Refusal> SessionCharging::open(const std::string& ref, const json& kept, Time now) {
    const auto with = settings();
    if (!with.enabled || !starts_now(kept, now)) {
        return std::nullopt;
    }
    const std::lock_guard working(working_);
    {
        const std::lock_guard lock(mutex_);
        if (records_.contains(ref)) {
            return std::nullopt;
        }
    }
    const auto& session = kept.at("session");
    const auto payer =
        session.value("mbsServInfo", json::object()).value("afAppId", with.default_payer);
    if (payer.empty()) {
        return std::nullopt;
    }
    json id = session.value("mbsSessionId", json::object());
    id["tmgi"] = kept.at("tmgi");
    json record{{"payer", payer},
                {"about",
                 {{"mBSSessionID", std::move(id)},
                  {"mBSServiceType", session.at("serviceType")},
                  {"mBSStartTime", sbi_core::format_rfc3339(now)}}},
                {"counted", seconds_of(now)},
                {"rating_group", with.rating_group},
                {"chf", with.chf_base_url},
                {"at", ""},
                {"next", 1},
                {"granted", 0},
                {"told", 0},
                {"free", false},
                {"final", nullptr}};
    auto body = request(record, now);
    body["multipleUnitUsage"] =
        json::array({{{"ratingGroup", with.rating_group}, {"requestedUnit", json::object()}}});
    record["request"] = {{"kind", "create"},
                         {"octets", 0},
                         {"body", body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>()}};
    keep(ref, record);
    const auto answer = exchange(ref, record);
    if (answer == Answer::Granted || (answer == Answer::None && with.serve_without_answer)) {
        keep(ref, record);
        return std::nullopt;
    }
    if (answer == Answer::None) { // the CHF can have it: it is closed when it answers
        record["final"] = 0;
        keep(ref, record);
        return Refusal{.status = 500,
                       .cause = "SYSTEM_FAILURE",
                       .why = "the CHF does not answer, so nobody pays for the session"};
    }
    if (answer == Answer::No_credit) { // it is open at the CHF
        record["final"] = 0;
        keep(ref, record);
    } else {
        forget(ref);
    }
    return Refusal{.status = 403,
                   .cause = "MBS_POLICY_CONTEXT_DENIED",
                   .why = "the account of " + payer + " does not cover the session"};
}

void SessionCharging::ended(const std::string& ref, std::uint64_t octets) {
    const std::lock_guard lock(mutex_);
    const auto it = records_.find(ref);
    if (it != records_.end() && it->second.at("final").is_null()) {
        it->second["final"] = octets;
        kept_.put(ref, it->second.dump());
    }
}

void SessionCharging::step(const std::map<std::string, json>& sessions, Time now) {
    for (const auto& [ref, kept] : sessions) { // those with a start time
        if (open(ref, kept, now).has_value()) {
            stop_(ref);
        }
    }
    const auto with = settings();
    const std::lock_guard working(working_);
    std::map<std::string, json> all;
    {
        const std::lock_guard lock(mutex_);
        all = records_;
    }
    for (auto& [ref, record] : all) {
        bool stopped = false;
        for (int i = 0; i < kMostAtOnce; ++i) {
            if (!record.at("request").is_null()) {
                const bool last = record.at("request").at("kind") == "release";
                const auto answer = exchange(ref, record);
                if (answer == Answer::None) {
                    break; // in the next round
                }
                if (last || (answer == Answer::Refused && record.at("at") == "")) {
                    forget(ref);
                    if (!last && sessions.contains(ref)) {
                        stop_(ref);
                    }
                    break;
                }
                keep(ref, record);
                if (answer != Answer::Granted) { // no credit, or the CHF lost the session
                    stopped = true;
                    if (sessions.contains(ref)) {
                        stop_(ref);
                        break; // what was sent until the stop is in the last report
                    }
                }
                const std::lock_guard lock(mutex_);
                record = records_.at(ref);
            }
            const bool over = !sessions.contains(ref);
            const auto sent = sent_(ref);
            if (record.at("final").is_null() && over && !sent.has_value()) {
                record["final"] = record.at("told"); // it never had data here
            }
            const bool last = !record.at("final").is_null();
            const auto octets = last ? record.at("final").get<std::uint64_t>() : sent.value_or(0);
            const auto granted = record.at("granted").get<std::uint64_t>();
            const bool more =
                !stopped && !record.at("free").get<bool>() &&
                octets > record.at("told").get<std::uint64_t>() &&
                (last ? octets > granted
                      : octets * 100 >= granted * static_cast<unsigned>(with.ask_at_percent));
            // The CHF counts use as far as it is granted: so a grant comes first, also at the end.
            if (more) {
                report(ref,
                       record,
                       std::min(octets, std::max(granted, record.at("told").get<std::uint64_t>())),
                       false,
                       now);
            } else if (last) {
                report(ref, record, octets, true, now);
            } else {
                break;
            }
        }
    }
}

} // namespace mbsmf
