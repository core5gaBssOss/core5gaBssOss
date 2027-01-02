#include "ingest_sessions.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <charconv>
#include <set>
#include <utility>

// A kept ingest session: "owner", "wanted" (MBSUserDataIngSession as it was asked for), "parts",
// "rubbish" (URIs that must still be removed), "on" (a period has begun), "started" (all its data
// comes in), "gone" (only its rubbish is left).
// A part is one distribution session, by its name in the map of its maker: "id", "state", "tmgi"
// and "renew" (when the identity is this function's own), "group" (the number of its address, 0:
// it has one of its own), "smf" and "stf" (URIs while it has them), "data" (what the MBSTF chose),
// "comes" (its data comes in), "again" (not before), "failed" (what was told last).

namespace mbsf {

using nlohmann::json;

namespace {

constexpr const char* kInactive = "INACTIVE";
constexpr const char* kEstablished = "ESTABLISHED";
constexpr const char* kActive = "ACTIVE";

tl::unexpected<Refusal> refused(int status, const std::string& cause, const std::string& why) {
    return tl::unexpected(Refusal{.status = status, .cause = cause, .why = why});
}
Refusal incorrect(const std::string& why) {
    return {.status = 400, .cause = "OPTIONAL_IE_INCORRECT", .why = why};
}
tl::unexpected<Refusal> not_found(const std::string& what) {
    return refused(404, "RESOURCE_URI_STRUCTURE_NOT_FOUND", "there is no such " + what);
}
std::string text(const json& in, const char* name) {
    return in.contains(name) ? in.at(name).get<std::string>() : std::string{};
}
std::int64_t seconds(Time at) {
    return at.time_since_epoch().count();
}
std::string dotted(std::uint32_t ip) {
    return std::to_string(ip >> 24U) + "." + std::to_string((ip >> 16U) & 255U) + "." +
           std::to_string((ip >> 8U) & 255U) + "." + std::to_string(ip & 255U);
}
json changed_to(const std::string& path, const json& value) {
    return json::array({{{"op", value.is_null() ? "remove" : "add"}, {"path", path}}});
}
json put(const std::string& path, const json& value) {
    auto out = changed_to(path, value);
    if (!value.is_null()) {
        out[0]["value"] = value;
    }
    return out;
}
bool is_bit_rate(const std::string& in) {
    const auto at = in.find(' ');
    static const std::set<std::string> units{"bps", "Kbps", "Mbps", "Gbps", "Tbps"};
    return at != std::string::npos && at != 0 && units.contains(in.substr(at + 1)) &&
           std::ranges::all_of(in.substr(0, at),
                               [](unsigned char c) { return std::isdigit(c) != 0 || c == '.'; });
}
// What its maker may not set, or sends back from an earlier answer.
json as_wanted(json wanted) {
    for (const char* name : {"mbsUserServAnmt",
                             "mbsUserServiceAnmt",
                             "mbsUserServiceAnmtUrl",
                             "failedDistSessions",
                             "redMbsServAreaInfo",
                             "suppFeat"}) {
        wanted.erase(name);
    }
    for (auto& [name, info] : wanted.at("mbsDisSessInfos").items()) {
        info.erase("mbsDistSessionId");
        info.erase("mbsDistSessState");
        if (info.contains("objDistrInfo")) {
            info["objDistrInfo"].erase("objRepairUri");
            if (text(info.at("objDistrInfo"), "objAcqMethod") == "PUSH") {
                info["objDistrInfo"].erase("objIngUri");
            }
        }
    }
    return wanted;
}
// A maker that does not know the cause gets the text.
bool is_cause_of_one(const std::string& cause) { // DistSessionFailure
    static const std::set<std::string> known{"INVALID_MBS_SERVICE_INFO",
                                             "MBS_SERVICE_AREA_NOT_SUPPORTED",
                                             "MBS_SERVICE_INFO_NOT_AUTHORIZED",
                                             "MBS_DIST_SESSION_ALREADY_CREATED",
                                             "OVERLAPPING_MBS_SERVICE_AREA",
                                             "UNKNOWN_MBS_SERVICE_AREA"};
    return known.contains(cause);
}
bool is_of_policy(const std::string& cause) {
    return cause == "MBS_SERVICE_INFO_NOT_AUTHORIZED" || cause == "INVALID_MBS_SERVICE_INFO" ||
           cause == "MBS_POLICY_CONTEXT_DENIED" || cause == "CHARGING_FAILED";
}

} // namespace

std::optional<std::uint32_t> ipv4_number(const std::string& text) {
    in_addr at{};
    return ::inet_pton(AF_INET, text.c_str(), &at) == 1 ? std::optional(ntohl(at.s_addr))
                                                        : std::nullopt;
}

std::uint64_t tmgi_number(const json& tmgi) {
    std::uint64_t service = 0;
    const auto hex = tmgi.at("mbsServiceId").get<std::string>();
    std::from_chars(hex.data(), hex.data() + hex.size(), service, 16);
    const auto mcc = tmgi.at("plmnId").at("mcc").get<std::string>();
    const auto mnc = tmgi.at("plmnId").at("mnc").get<std::string>();
    const auto digit = [](char c) { return static_cast<std::uint64_t>(c - '0'); };
    const std::uint64_t third = mnc.size() > 2 ? digit(mnc[2]) : 15U;
    return (service << 24U) | (digit(mcc[1]) << 20U) | (digit(mcc[0]) << 16U) | (third << 12U) |
           (digit(mcc[2]) << 8U) | (digit(mnc[1]) << 4U) | digit(mnc[0]);
}

json status_notification(const json& news) {
    json out{{"mbsIngSessionId", news.at(0).at("session")}, {"eventNotifs", json::array()}};
    for (const auto& one : news) {
        out["eventNotifs"].push_back(one.at("event"));
    }
    return out;
}

IngestSessions::IngestSessions(nf_config::StateMap& services,
                               nf_config::StateMap& sessions,
                               Settings settings,
                               Network network,
                               ue_tracking::Mailbox& news)
    : settings_(std::move(settings)), network_(std::move(network)), news_(news),
      services_(services, settings_.most), sessions_(sessions, settings_.most),
      thread_([this](const std::stop_token& stop) { run(stop); }) {}

void IngestSessions::run(const std::stop_token& stop) {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    while (!wake.wait_for(lock, stop, settings_.tick, [] { return false; }) &&
           !stop.stop_requested()) {
        step(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    }
}

// --- services ---

IngestSessions::Result<IngestSessions::Made>
IngestSessions::create_service(const std::string& consumer, const json& wanted) {
    if (wanted.at("servType") != "BROADCAST") {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "only broadcast services are offered yet");
    }
    for (const auto& mode : wanted.at("servAnnModes")) {
        if (mode != "PASSED_BACK") {
            return tl::unexpected(incorrect("only PASSED_BACK announcements are offered yet"));
        }
    }
    for (const auto& one : wanted.at("servNameDescs")) {
        if (!one.contains("servName") && !one.contains("servDescrip")) {
            return tl::unexpected(incorrect("servNameDescs needs a name or a description"));
        }
    }
    auto service = wanted;
    service.erase("suppFeat");
    const std::lock_guard lock(changing_);
    const auto id = services_.add({{"owner", consumer}, {"service", service}});
    if (!id.has_value()) {
        return refused(500, "INSUFFICIENT_RESOURCES", "there are too many services");
    }
    return Made{.id = *id, .body = std::move(service)};
}

IngestSessions::Result<json> IngestSessions::service(const std::string& consumer,
                                                     const std::string& id) const {
    const auto kept = services_.get(id);
    if (!kept.has_value() || kept->at("owner") != consumer) {
        return not_found("service");
    }
    return kept->at("service");
}

json IngestSessions::services(const std::string& consumer) const {
    auto out = json::array();
    for (const auto& [id, kept] : services_.all()) {
        if (kept.at("owner") == consumer) {
            out.push_back(kept.at("service"));
        }
    }
    return out;
}

IngestSessions::Result<json>
IngestSessions::replace_service(const std::string& consumer, const std::string& id, json wanted) {
    const std::lock_guard lock(changing_);
    const auto before = service(consumer, id);
    if (!before.has_value()) {
        return before;
    }
    if (wanted.at("servType") != before->at("servType")) { // TS 26.502 4.5.3: immutable
        return refused(403, "MODIFICATION_NOT_ALLOWED", "servType cannot be changed");
    }
    if (std::ranges::any_of(wanted.at("servAnnModes"),
                            [](const json& mode) { return mode != "PASSED_BACK"; })) {
        return tl::unexpected(incorrect("only PASSED_BACK announcements are offered yet"));
    }
    wanted.erase("suppFeat");
    services_.replace(id, {{"owner", consumer}, {"service", wanted}});
    return wanted;
}

std::optional<Refusal> IngestSessions::remove_service(const std::string& consumer,
                                                      const std::string& id) {
    const std::lock_guard lock(changing_);
    if (const auto one = service(consumer, id); !one.has_value()) {
        return one.error();
    }
    for (const auto& [session, kept] : sessions_.all()) {
        if (!kept.at("gone").get<bool>() && kept.at("wanted").at("mbsUserServId") == id) {
            return Refusal{.status = 403,
                           .cause = "MODIFICATION_NOT_ALLOWED",
                           .why = "the service still has ingest sessions"};
        }
    }
    services_.remove(id);
    return std::nullopt;
}

// --- ingest sessions ---

std::optional<Refusal> IngestSessions::check(const json& wanted, const json& service) const {
    if (const auto schedule = Schedule::of(wanted); !schedule.has_value()) {
        return incorrect(schedule.error());
    }
    const auto& infos = wanted.at("mbsDisSessInfos");
    if (!infos.is_object() || infos.empty() || infos.size() > settings_.most_parts) {
        return incorrect("mbsDisSessInfos needs 1 to " + std::to_string(settings_.most_parts) +
                         " sessions");
    }
    if (service.at("servType") != "BROADCAST") {
        return incorrect("only broadcast services are offered yet");
    }
    for (const auto& [name, info] : infos.items()) {
        const auto wrong = [&name](const std::string& why) { return incorrect(name + ": " + why); };
        for (const char* not_yet :
             {"associatedSessionId", "nrRedCapUeInfo", "trafficMarkingInfo", "extTgtServAreas"}) {
            if (info.contains(not_yet)) {
                return wrong(std::string(not_yet) + " is not offered yet");
            }
        }
        if (info.value("multiplexedServFlag", false) || info.value("restrictedFlag", false)) {
            return wrong("sessions in one multiplex and restricted ones are not offered yet");
        }
        if (info.contains("fecConfig") &&
            (info.at("fecConfig").at("fecScheme") != "urn:ietf:rmt:fec:encoding:0" ||
             info.at("fecConfig").at("fecOverHead") != 0)) {
            return wrong("there is no forward error correction");
        }
        if (!is_bit_rate(info.at("maxContBitRate").get<std::string>())) {
            return wrong("maxContBitRate is not a bit rate");
        }
        if (info.value("locationDependent", false) && !info.contains("tgtServAreas")) {
            return wrong("a location dependent session needs tgtServAreas");
        }
        const bool objects = info.at("distrMethod") == "OBJECT";
        if (!objects && info.at("distrMethod") != "PACKET") {
            return wrong("distrMethod is OBJECT or PACKET");
        }
        if (info.contains("objDistrInfo") != objects || info.contains("pckDistrInfo") == objects) {
            return wrong("distrMethod OBJECT needs objDistrInfo only, and PACKET pckDistrInfo");
        }
        if (objects) {
            const auto& data = info.at("objDistrInfo");
            if (data.at("operatingMode") == "STREAMING") {
                return wrong("the mode STREAMING is not offered yet");
            }
            if (data.at("objAcqMethod") == "PULL" && data.at("objAcqIds").empty()) {
                return wrong("objAcqIds must name the objects to get");
            }
            if (data.contains("objDistrUri") && data.at("objAcqMethod") == "PULL" &&
                !data.contains("objIngUri")) {
                return wrong("objDistrUri needs objIngUri");
            }
        }
    }
    return std::nullopt;
}

IngestSessions::Result<IngestSessions::Made>
IngestSessions::create(const std::string& consumer, const json& asked, Time now) {
    const auto wanted = as_wanted(asked);
    const std::lock_guard lock(changing_);
    const auto parent = service(consumer, wanted.at("mbsUserServId").get<std::string>());
    if (!parent.has_value()) {
        return tl::unexpected(incorrect("there is no such service as mbsUserServId"));
    }
    if (const auto why = check(wanted, *parent); why.has_value()) {
        return tl::unexpected(*why);
    }
    if (Schedule::of(wanted)->is_over(now)) {
        return tl::unexpected(incorrect("all periods are over"));
    }
    json kept{{"owner", consumer},
              {"wanted", wanted},
              {"parts", json::object()},
              {"rubbish", json::array()},
              {"on", false},
              {"started", false},
              {"gone", false}};
    for (const auto& [name, info] : wanted.at("mbsDisSessInfos").items()) {
        kept["parts"][name] = {{"id", sbi_core::generate_uuid_v4()}, {"state", kInactive}};
    }
    const auto id = sessions_.add(kept);
    if (!id.has_value()) {
        return refused(500, "INSUFFICIENT_RESOURCES", "there are too many ingest sessions");
    }
    work(*id, kept, now);

    // TS 29.580 6.2.7.3: all failed, or some.
    json causes = json::object();
    Refusal first;
    std::size_t failed = 0;
    for (const auto& [name, part] : kept.at("parts").items()) {
        if (!part.contains("failed")) {
            continue;
        }
        const auto& why = part.at("failed");
        if (failed++ == 0) {
            first = {.status = why.at("status").get<int>(),
                     .cause = why.at("cause").get<std::string>(),
                     .why = name + ": " + why.at("why").get<std::string>()};
        }
        if (is_cause_of_one(why.at("cause").get<std::string>())) {
            causes[name] = {{"cause", why.at("cause")}};
        }
    }
    if (failed == kept.at("parts").size()) {
        for (auto& [name, part] : kept["parts"].items()) {
            forget(kept, part);
        }
        kept["gone"] = true;
        sessions_.replace(*id, kept);
        clean(kept);
        if (kept.at("rubbish").empty()) {
            sessions_.remove(*id);
        } else {
            sessions_.replace(*id, kept);
        }
        if (!causes.empty()) {
            first.causes = std::move(causes);
        }
        return tl::unexpected(std::move(first));
    }
    auto body = shown(kept, false);
    if (!causes.empty()) {
        body["failedDistSessions"] = {{"causes", std::move(causes)}};
    }
    return Made{.id = *id, .body = std::move(body)};
}

IngestSessions::Result<json> IngestSessions::get(const std::string& consumer,
                                                 const std::string& id) const {
    const auto kept = sessions_.get(id);
    if (!kept.has_value() || kept->at("owner") != consumer || kept->at("gone").get<bool>()) {
        return not_found("ingest session");
    }
    return shown(*kept, false);
}

json IngestSessions::all(const std::string& consumer) const {
    auto out = json::array();
    for (const auto& [id, kept] : sessions_.all()) {
        if (kept.at("owner") == consumer && !kept.at("gone").get<bool>()) {
            out.push_back(shown(kept, false));
        }
    }
    return out;
}

IngestSessions::Result<json> IngestSessions::replace(const std::string& consumer,
                                                     const std::string& id,
                                                     const json& asked,
                                                     Time now) {
    auto wanted = as_wanted(asked);
    const std::lock_guard lock(changing_);
    auto found = sessions_.get(id);
    if (!found.has_value() || found->at("owner") != consumer || found->at("gone").get<bool>()) {
        return not_found("ingest session");
    }
    auto& kept = *found;
    const auto& before = kept.at("wanted");
    if (wanted.at("mbsUserServId") != before.at("mbsUserServId")) {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "mbsUserServId cannot be changed");
    }
    const auto parent = service(consumer, wanted.at("mbsUserServId").get<std::string>());
    if (!parent.has_value()) {
        return not_found("service");
    }
    if (const auto why = check(wanted, *parent); why.has_value()) {
        return tl::unexpected(*why);
    }

    // What changes of each: first whether all of it may, then the work.
    struct Change {
        std::string ref;
        json patch = json::array();
        std::string name;
    };
    std::vector<Change> changes;
    for (auto& [name, info] : wanted["mbsDisSessInfos"].items()) {
        if (!kept.at("parts").contains(name)) {
            continue;
        }
        const auto& part = kept.at("parts").at(name);
        const auto& old = before.at("mbsDisSessInfos").at(name);
        if (info.contains("mbsSessionId") && !old.contains("mbsSessionId") &&
            part.contains("tmgi") &&
            info.at("mbsSessionId").value("tmgi", json()) == part.at("tmgi")) {
            info.erase("mbsSessionId"); // as it was shown
        }
        if (info.contains("mbsSessionId") && old.contains("mbsSessionId") &&
            !old.at("mbsSessionId").contains("tmgi") && part.contains("tmgi") &&
            info.at("mbsSessionId").value("tmgi", json()) == part.at("tmgi")) {
            info["mbsSessionId"].erase("tmgi");
        }
        if (info.value("mbsSessionId", json()) != old.value("mbsSessionId", json()) ||
            info.value("locationDependent", false) != old.value("locationDependent", false)) {
            return refused(403,
                           "MODIFICATION_NOT_ALLOWED",
                           name + ": mbsSessionId and locationDependent cannot be changed");
        }
        if (part.at("state") == kInactive) {
            continue;
        }
        Change change{.ref = part.at("smf").get<std::string>(), .name = name};
        auto rest_old = old;
        auto rest_new = info;
        for (const auto& [attribute, path] : {std::pair{"mbsServInfo", "/mbsServInfo"},
                                              std::pair{"tgtServAreas", "/mbsServiceArea"},
                                              std::pair{"mbsFSAId", "/mbsFsaIdList"}}) {
            const auto value = info.value(attribute, json());
            if (value != old.value(attribute, json())) {
                const auto one = put(path,
                                     std::string(attribute) == "mbsFSAId" && !value.is_null()
                                         ? json::array({value})
                                         : value);
                change.patch.push_back(one[0]);
            }
            rest_old.erase(attribute);
            rest_new.erase(attribute);
        }
        if (rest_old != rest_new) {
            return refused(403,
                           "MODIFICATION_NOT_ALLOWED",
                           name + ": only its quality and its area can be changed now");
        }
        if (!change.patch.empty()) {
            changes.push_back(std::move(change));
        }
    }
    for (const auto& change : changes) {
        const auto done = network_.change(change.ref, change.patch);
        if (!done.has_value()) {
            auto no = done.error();
            no.why = change.name + ": " + no.why;
            if (is_cause_of_one(no.cause)) {
                no.causes = {{change.name, {{"cause", no.cause}}}};
            }
            return tl::unexpected(std::move(no));
        }
        // Each one by itself, so that what is kept is what the MB-SMF has if the next is refused.
        for (const char* attribute : {"mbsServInfo", "tgtServAreas", "mbsFSAId"}) {
            auto& info = kept["wanted"]["mbsDisSessInfos"][change.name];
            const auto& now_wanted = wanted.at("mbsDisSessInfos").at(change.name);
            if (now_wanted.contains(attribute)) {
                info[attribute] = now_wanted.at(attribute);
            } else {
                info.erase(attribute);
            }
        }
        sessions_.replace(id, kept);
    }
    auto parts = json::object();
    for (auto& [name, part] : kept["parts"].items()) {
        if (wanted.at("mbsDisSessInfos").contains(name)) {
            part.erase("again"); // what was wrong may be right now
            parts[name] = part;
            continue;
        }
        stop(id, kept, part, now);
        forget(kept, part);
    }
    for (const auto& [name, info] : wanted.at("mbsDisSessInfos").items()) {
        if (!parts.contains(name)) {
            parts[name] = {{"id", sbi_core::generate_uuid_v4()}, {"state", kInactive}};
        }
    }
    kept["parts"] = std::move(parts);
    kept["wanted"] = std::move(wanted);
    sessions_.replace(id, kept);
    work(id, kept, now);
    return shown(kept, true);
}

std::optional<Refusal>
IngestSessions::remove(const std::string& consumer, const std::string& id, Time now) {
    const std::lock_guard lock(changing_);
    auto kept = sessions_.get(id);
    if (!kept.has_value() || kept->at("owner") != consumer || kept->at("gone").get<bool>()) {
        return not_found("ingest session").value();
    }
    (*kept)["wanted"]["actPeriods"] =
        json::array({{{"startTime", sbi_core::format_rfc3339(now - std::chrono::hours(2))},
                      {"stopTime", sbi_core::format_rfc3339(now - std::chrono::hours(1))}}});
    (*kept)["wanted"].erase("actPeriodsRepRule");
    sessions_.replace(id, *kept); // if it stops here, it is over after the restart
    work(id, *kept, now);
    return std::nullopt;
}

// --- what happens when ---

void IngestSessions::step(Time now) {
    for (const auto& [id, unused] : sessions_.all()) {
        const std::lock_guard lock(changing_);
        auto kept = sessions_.get(id); // as it is now
        if (!kept.has_value()) {
            continue;
        }
        try {
            work(id, *kept, now);
        } catch (const std::exception& e) { // one that cannot be used must not end the others
            spdlog::error("mbsf: ingest session {}: {}", id, e.what());
        }
    }
    // Subscriptions to what is no more, after their last news.
    std::set<std::pair<std::string, std::string>> over;
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        if (reader.nothing_waits &&
            !sessions_.get(reader.content.at("mbsIngSessionId").get<std::string>()).has_value()) {
            over.emplace(reader.owner, reader.id);
        }
        return json::array();
    });
    for (const auto& [owner, id] : over) {
        static_cast<void>(news_.end(owner, id));
    }
}

void IngestSessions::work(const std::string& id, json& kept, Time now) {
    const auto before = kept;
    clean(kept);
    if (kept.at("gone").get<bool>()) {
        if (kept.at("rubbish").empty()) {
            sessions_.remove(id);
        } else if (kept != before) {
            sessions_.replace(id, kept);
        }
        return;
    }
    const auto schedule = Schedule::of(kept.at("wanted")).value();
    const bool on = schedule.is_on(now);
    bool near = on;
    for (std::chrono::seconds ahead{0}; !near && ahead <= settings_.before; ++ahead) {
        near = schedule.is_on(now + ahead);
    }
    const bool over = schedule.is_over(now);
    if (near && !kept.at("on").get<bool>()) {
        kept["on"] = true;
        tell(id, "USER_DATA_ING_SESS_STARTING", json(), now);
    }
    for (auto& [name, part] : kept["parts"].items()) {
        if (!near) {
            stop(id, kept, part, now);
            if (over) {
                forget(kept, part);
            }
        }
        const bool may = seconds(now) >= part.value("again", std::int64_t{0});
        std::optional<Refusal> failed;
        std::string event;
        if (!over && may) { // before the identity ends, also between two periods
            failed = identity(kept.at("wanted").at("mbsDisSessInfos").at(name), part, now);
            event = "DIST_SESS_SERV_MNGT_FAILURE";
        }
        if (!failed.has_value() && near && may && part.at("state") == kInactive) {
            failed = establish(id, kept, name, part, now);
            if (failed.has_value()) {
                event = failed->status == 502         ? "DIST_SESS_EST_FAILURE"
                        : is_of_policy(failed->cause) ? "DIST_SESS_POL_CRTL_FAILURE"
                                                      : "DIST_SESS_SERV_MNGT_FAILURE";
                if (part.contains("smf")) { // without the MBSTF it is of no use
                    kept["rubbish"].push_back(part.at("smf"));
                    part.erase("smf");
                }
            }
        }
        if (!failed.has_value() && on && may && part.at("state") == kEstablished) {
            failed = activate(kept, name, part);
            if (!failed.has_value()) {
                tell(id, "DIST_SESS_ACTIVATED", part, now);
            } else {
                event = is_of_policy(failed->cause) ? "DIST_SESS_POL_CRTL_FAILURE"
                                                    : "DIST_SESS_SERV_MNGT_FAILURE";
            }
        }
        if (!on && near && part.at("state") == kActive &&
            network_
                .change(part.at("stf").get<std::string>(), put("/distSessionState", kEstablished))
                .has_value()) { // the next period is near
            part["state"] = kEstablished;
            tell(id, "DIST_SESS_TERMINATED", part, now);
        }
        if (failed.has_value()) {
            const json why{
                {"status", failed->status}, {"cause", failed->cause}, {"why", failed->why}};
            if (part.value("failed", json()) != why) { // once, not each time
                spdlog::warn("mbsf: distribution session {} of {}: {}", name, id, failed->why);
                tell(id, event, part, now, failed->why);
            }
            part["failed"] = why;
            part["again"] = seconds(now + settings_.again);
        } else if (may && near) {
            part.erase("failed");
            part.erase("again");
        }
    }
    if (near && !kept.at("started").get<bool>() &&
        std::ranges::all_of(kept.at("parts"),
                            [](const json& part) { return part.value("comes", false); })) {
        kept["started"] = true;
        tell(id, "USER_DATA_ING_SESS_STARTED", json(), now);
        tell(id, "USER_SER_AD", json(), now);
    }
    if (!near && kept.at("on").get<bool>()) {
        kept["on"] = false;
        kept["started"] = false;
        tell(id, "USER_DATA_ING_SESS_TERMINATED", json(), now);
    }
    if (over) {
        kept["gone"] = true;
        clean(kept);
        if (kept.at("rubbish").empty()) {
            sessions_.remove(id);
            return;
        }
    }
    if (kept != before) {
        sessions_.replace(id, kept);
    }
}

std::optional<Refusal> IngestSessions::identity(const json& wanted, json& part, Time now) {
    if (wanted.contains("mbsSessionId") && wanted.at("mbsSessionId").contains("tmgi")) {
        return std::nullopt; // its maker's own
    }
    if (part.contains("tmgi") && seconds(now) < part.at("renew").get<std::int64_t>()) {
        return std::nullopt;
    }
    const auto given =
        network_.tmgi(part.contains("tmgi") ? json{{"tmgiList", json::array({part.at("tmgi")})}}
                                            : json{{"tmgiNumber", 1}});
    if (!given.has_value()) {
        if (part.contains("tmgi") && given.error().status == 404 && part.at("state") == kInactive) {
            part.erase("tmgi"); // it ended; the next time there is a new one
        }
        return given.error();
    }
    const auto until =
        sbi_core::parse_rfc3339_to_time_t(given->at("expirationTime").get<std::string>());
    part["tmgi"] = given->at("tmgiList").at(0);
    part["renew"] = (seconds(now) + until.value_or(seconds(now))) / 2; // at half of its time
    return std::nullopt;
}

std::uint32_t IngestSessions::free_group() const {
    std::set<std::uint32_t> taken;
    for (const auto& [id, kept] : sessions_.all()) {
        for (const auto& part : kept.at("parts")) {
            taken.insert(part.value("group", 0U));
        }
    }
    for (std::uint32_t i = 1; i <= settings_.groups; ++i) {
        const auto next = (last_group_ + i - 1) % settings_.groups + 1;
        if (!taken.contains(next)) {
            return next;
        }
    }
    return 0;
}

json IngestSessions::address(const json& part) const {
    const auto& own = part.at("address");
    return {{"destIpAddr", {{"ipv4Addr", own.at("to")}}},
            {"srcIpAddr", {{"ipv4Addr", own.at("from")}}},
            {"portNumber", own.at("port")},
            {"transportSessionId", own.at("tsi")}};
}

std::optional<Refusal> IngestSessions::establish(
    const std::string& id, const json& kept, const std::string& name, json& part, Time now) {
    const auto& info = kept.at("wanted").at("mbsDisSessInfos").at(name);
    auto session_id = info.value("mbsSessionId", json::object());
    if (part.contains("tmgi")) {
        session_id["tmgi"] = part.at("tmgi");
    }
    if (!part.contains("group")) { // the same in all its periods
        if (session_id.contains("ssm")) {
            part["group"] = 0;
            part["address"] = {
                {"to", session_id.at("ssm").at("destIpAddr").value("ipv4Addr", "")},
                {"from", session_id.at("ssm").at("sourceIpAddr").value("ipv4Addr", "")}};
        } else {
            const auto group = free_group();
            if (group == 0) {
                return Refusal{.status = 500,
                               .cause = "INSUFFICIENT_RESOURCES",
                               .why = "all group addresses are in use"};
            }
            last_group_ = group;
            part["group"] = group;
            part["address"] = {{"to", dotted(settings_.first_group + group - 1)},
                               {"from", settings_.source}};
        }
        part["address"]["port"] = settings_.port;
        part["address"]["tsi"] =
            part.at("group").get<std::uint32_t>() != 0 ? part.at("group").get<std::uint32_t>() : 1U;
    }
    const auto rate = info.at("maxContBitRate");
    json session{
        {"serviceType", "BROADCAST"},
        {"mbsSessionId", session_id},
        {"ingressTunAddrReq", true},
        // Without a service its rate is asked for, so that the network refuses what is too much.
        {"mbsServInfo",
         info.value(
             "mbsServInfo",
             json{{"mbsMediaComps",
                   {{"1",
                     {{"mbsMedCompNum", 1},
                      {"mbsMediaInfo", {{"mbsMedType", "DATA"}, {"maxReqMbsBwDl", rate}}}}}}}})},
        {"mbsSessionSubsc",
         {{"eventList",
           json::array({{{"eventType", "BROADCAST_DELIVERY_STATUS"}},
                        {{"eventType", "INGRESS_TUNNEL_ADD_CHANGE"}}})},
          {"notifyUri", settings_.callbacks + "/broadcasts/" + part.at("id").get<std::string>()}}}};
    if (info.contains("tgtServAreas")) {
        session["mbsServiceArea"] = info.at("tgtServAreas");
    }
    if (info.contains("mbsFSAId")) {
        session["mbsFsaIdList"] = json::array({info.at("mbsFSAId")});
    }
    if (info.value("locationDependent", false)) {
        session["locationDependent"] = true;
    }
    const auto reserved = network_.reserve(session);
    if (!reserved.has_value()) {
        return reserved.error();
    }
    part["smf"] = reserved->ref;
    const auto tunnels = reserved->body.value("ingressTunAddr", json::array());
    if (tunnels.empty()) {
        return Refusal{.status = 500,
                       .cause = "INSUFFICIENT_RESOURCES",
                       .why = "the MB-SMF gave no tunnel for the data"};
    }

    json distribution{
        {"distSessionId", part.at("id")},
        {"distSessionState", kEstablished},
        {"mbUpfTunAddr", tunnels.at(0)},
        {"upTrafficFlowInfo", address(part)},
        {"mbr", rate},
        {"distSessionSubscription",
         {{"eventList",
           {"DATA_INGEST_FAILURE",
            "DATA_INGEST_SESSION_ESTABLISHED",
            "SERVICE_MANAGEMENT_FAILURE"}},
          {"notifyUri",
           settings_.callbacks + "/distributions/" + part.at("id").get<std::string>()}}}};
    if (info.contains("objDistrInfo")) {
        const auto& data = info.at("objDistrInfo");
        json objects{{"objDistributionOperatingMode", data.at("operatingMode")},
                     {"objAcquisitionMethod", data.at("objAcqMethod")}};
        if (data.at("objAcqMethod") == "PULL") {
            objects["objAcquisitionIdsPull"] = data.at("objAcqIds");
            if (data.contains("objIngUri")) {
                objects["objIngestBaseUrl"] = data.at("objIngUri");
            }
        } else {
            objects["objAcquisitionIdPush"] =
                data.at("objAcqIds").empty() ? json("") : data.at("objAcqIds").at(0);
        }
        if (data.contains("objDistrUri")) {
            objects["objDistributionBaseUrl"] = data.at("objDistrUri");
        }
        distribution["objDistributionData"] = std::move(objects);
    } else {
        const auto& data = info.at("pckDistrInfo");
        distribution["pktDistributionData"] = {
            {"pktDistributionOperatingMode", data.at("operatingMode")},
            {"pktIngestMethod", data.at("pckIngMethod")},
            {"mbStfIngestAddr", data.at("ingEndpointAddrs")}};
    }
    const auto made = network_.distribute(distribution);
    if (!made.has_value()) {
        auto no = made.error();
        if (no.status != 400) {
            no.status = 502; // told as DIST_SESS_EST_FAILURE
        }
        return no;
    }
    part["stf"] = made->ref;
    part["data"] = made->body.contains("objDistributionData")
                       ? made->body.at("objDistributionData")
                       : made->body.value("pktDistributionData", json::object());
    part["state"] = kEstablished;
    part["comes"] = false;
    tell(id, "DIST_SESS_STARTING", part, now);
    return std::nullopt;
}

std::optional<Refusal>
IngestSessions::activate(const json& kept, const std::string& name, json& part) {
    const auto& info = kept.at("wanted").at("mbsDisSessInfos").at(name);
    Refusal why{.status = 500, .cause = "SYSTEM_FAILURE", .why = "the MBSTF did not start it"};
    bool done = false;
    const bool may =
        network_.charged(info.contains("mbsServInfo") && info.at("mbsServInfo").contains("afAppId")
                             ? text(info.at("mbsServInfo"), "afAppId")
                             : kept.at("owner").get<std::string>(),
                         part.at("id").get<std::string>(),
                         [&] {
                             const auto out = network_.change(part.at("stf").get<std::string>(),
                                                              put("/distSessionState", kActive));
                             done = out.has_value();
                             if (!done) {
                                 why.why = out.error().why;
                             }
                             return done ? 200 : 500;
                         });
    if (!may) {
        return Refusal{.status = 403,
                       .cause = "CHARGING_FAILED",
                       .why = "its provider has no credit for this broadcast"};
    }
    if (!done) {
        return why;
    }
    part["state"] = kActive;
    return std::nullopt;
}

void IngestSessions::stop(const std::string& id, json& kept, json& part, Time now) {
    if (part.at("state") != kInactive) {
        part["state"] = kInactive;
        tell(id, "DIST_SESS_TERMINATED", part, now);
    }
    for (const char* name : {"stf", "smf"}) { // first nothing is sent, then nothing is there for it
        if (part.contains(name)) {
            kept["rubbish"].push_back(part.at(name));
            part.erase(name);
        }
    }
    for (const char* name : {"data", "comes", "failed"}) {
        part.erase(name);
    }
    clean(kept);
}

void IngestSessions::forget(json& kept, json& part) {
    for (const char* name : {"stf", "smf", "tmgi"}) {
        if (part.contains(name)) {
            kept["rubbish"].push_back(part.at(name));
            part.erase(name);
        }
    }
}

void IngestSessions::clean(json& kept) {
    auto left = json::array();
    for (const auto& one : kept.at("rubbish")) {
        // In order: what comes after one that is still there waits.
        if (!left.empty() || !(one.is_string() ? network_.remove(one.get<std::string>())
                                               : network_.give_back(one))) {
            left.push_back(one);
        }
    }
    kept["rubbish"] = std::move(left);
}

bool IngestSessions::heard(const std::string& which, const std::string& event, Time now) {
    const std::lock_guard lock(changing_);
    for (auto& [id, found] : sessions_.all()) {
        for (const auto& [name, unused] : found.at("parts").items()) {
            if (unused.at("id") != which) {
                continue;
            }
            auto kept = found;
            auto& part = kept["parts"][name];
            if (event == "DATA_INGEST_SESSION_ESTABLISHED") {
                if (!part.value("comes", false) && part.at("state") != kInactive) {
                    part["comes"] = true;
                    tell(id, "DIST_SESS_STARTED", part, now);
                }
            } else if (event == "DATA_INGEST_FAILURE") {
                tell(id, event, part, now);
            } else if (event == "SERVICE_MANAGEMENT_FAILURE") { // made again with the next step
                tell(id, "DIST_SESS_SERV_MNGT_FAILURE", part, now);
                stop(id, kept, part, now);
            } else if (event == "STARTED") {
                tell(id, "SESSION_STARTED", part, now);
                tell(id, "DELIVERY_STARTED", part, now);
            } else if (event == "TERMINATED" && part.contains("smf")) {
                tell(id, "SESSION_RELEASED", part, now);
                // No base station sends it now, or the MB-SMF ended it, for example because its
                // provider has no more credit. The same value again tells which.
                const auto& info = kept.at("wanted").at("mbsDisSessInfos").at(name);
                const auto there =
                    network_.change(part.at("smf").get<std::string>(),
                                    put("/mbsServiceArea", info.value("tgtServAreas", json())));
                if (!there.has_value() && there.error().status == 404) {
                    stop(id, kept, part, now);
                    part["again"] = seconds(now + settings_.again);
                }
            }
            if (kept != found) {
                sessions_.replace(id, kept);
            }
            return true;
        }
    }
    return false;
}

bool IngestSessions::moved(const std::string& which, const json& tunnel) {
    const std::lock_guard lock(changing_);
    for (const auto& [id, kept] : sessions_.all()) {
        for (const auto& part : kept.at("parts")) {
            if (part.at("id") == which) {
                return !part.contains("stf") ||
                       network_
                           .change(part.at("stf").get<std::string>(), put("/mbUpfTunAddr", tunnel))
                           .has_value(); // or it is told again
            }
        }
    }
    return false;
}

// --- what others see ---

void IngestSessions::tell(const std::string& id,
                          const std::string& event,
                          const json& part,
                          Time now,
                          const std::string& more) {
    json note{{"statusEvent", event}, {"timeStamp", sbi_core::format_rfc3339(now)}};
    if (part.is_object()) {
        note["mbsDisSessionId"] = part.at("id");
        if (part.contains("tmgi")) {
            note["mbsSessionId"] = {{"tmgi", part.at("tmgi")}};
        }
    }
    if (!more.empty()) {
        note["statusAddInfo"] = more;
    }
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        auto out = json::array();
        const auto wants = [&](const json& one) {
            const auto named = text(one, "statusEvent");
            return (named == event || (named == "SESSION_TERMINATED" && // both mean the same
                                       event == "USER_DATA_ING_SESS_TERMINATED")) &&
                   (!one.contains("mbsDistSessionId") ||
                    one.at("mbsDistSessionId") == note.value("mbsDisSessionId", ""));
        };
        if (reader.content.at("mbsIngSessionId") == id) {
            const auto& wanted = reader.content.at("eventSubscs");
            if (const auto it = std::ranges::find_if(wanted, wants); it != wanted.end()) {
                auto mine = note;
                mine["statusEvent"] = it->at("statusEvent");
                out.push_back({{"session", id}, {"event", std::move(mine)}});
            }
        }
        return out;
    });
}

json IngestSessions::shown(const json& kept, bool after_change) const {
    auto out = kept.at("wanted");
    for (auto& [name, info] : out["mbsDisSessInfos"].items()) {
        const auto& part = kept.at("parts").at(name);
        info["mbsDistSessionId"] = part.at("id");
        info["mbsDistSessState"] = part.at("state");
        if (part.contains("tmgi")) {
            info["mbsSessionId"]["tmgi"] = part.at("tmgi");
        }
        const auto data = part.value("data", json::object());
        if (info.contains("objDistrInfo")) {
            if (data.contains("objIngestBaseUrl")) {
                info["objDistrInfo"]["objIngUri"] = data.at("objIngestBaseUrl");
            }
        } else if (data.contains("mbStfIngestAddr")) {
            info["pckDistrInfo"]["ingEndpointAddrs"].update(data.at("mbStfIngestAddr"));
        }
    }
    // TS 29.580 table 6.2.6.2.2-1: only after a change, and when all of them are there.
    if (after_change && std::ranges::none_of(kept.at("parts"), [](const json& part) {
            return part.at("state") == kInactive;
        })) {
        out["mbsUserServiceAnmt"] = announcement(kept);
    }
    return out;
}

// UserServiceDescription, TS 26.517 5.2.
json IngestSessions::announcement(const json& kept) const {
    const auto& wanted = kept.at("wanted");
    const auto parent = services_.get(wanted.at("mbsUserServId").get<std::string>()).value();
    const auto& service = parent.at("service");
    json out{{"serviceIds", service.at("extServiceIds")},
             {"class", service.at("servClass")},
             {"distributionSessionDescriptions", json::array()}};
    for (const auto& one : service.at("servNameDescs")) {
        if (one.contains("servName")) {
            out["names"].push_back({{"name", one.at("servName")}, {"lang", one.at("language")}});
        }
        if (one.contains("servDescrip")) {
            out["descriptions"].push_back(
                {{"description", one.at("servDescrip")}, {"lang", one.at("language")}});
        }
    }
    if (service.contains("mainServLang")) {
        out["serviceLanguage"] = service.at("mainServLang");
    }
    for (const auto& [name, info] : wanted.at("mbsDisSessInfos").items()) {
        json one{{"distributionMethod", info.at("distrMethod")},
                 {"sessionDescriptionLocator",
                  settings_.descriptions + "/" +
                      kept.at("parts").at(name).at("id").get<std::string>() + ".sdp"}};
        json where = json::object();
        for (const char* list : {"ncgiList", "taiList"}) {
            if (!info.contains("tgtServAreas") || !info.at("tgtServAreas").contains(list)) {
                continue;
            }
            auto area = info.at("tgtServAreas").at(list);
            if (std::string(list) == "ncgiList") { // there by tracking area
                auto cells = json::array();
                for (const auto& tai : area) {
                    for (const auto& cell : tai.at("cellList")) {
                        cells.push_back(cell);
                    }
                }
                area = std::move(cells);
            }
            where["targetServiceAreas"].push_back({{list, area}});
        }
        if (info.contains("mbsFSAId")) {
            where["mbsFSAId"] = info.at("mbsFSAId");
        }
        if (!where.empty()) {
            one["availabilityInfos"] = json::array({where});
        }
        out["distributionSessionDescriptions"].push_back(std::move(one));
    }
    int number = 0;
    const auto schedule = [&](json when) {
        when["id"] = "period-" + std::to_string(++number);
        when["version"] = 1;
        out["serviceScheduleDescriptions"].push_back(std::move(when));
    };
    for (const auto& one : wanted.value("actPeriods", json::array())) {
        schedule({{"start", one.at("startTime")}, {"stop", one.at("stopTime")}});
    }
    if (wanted.contains("actPeriodsRepRule")) {
        schedule({{"repetitionRule", wanted.at("actPeriodsRepRule")}});
    }
    return out;
}

// TS 26.517 6.2.2 and 7.2.3, RFC 8866, RFC 4570.
std::optional<std::string> IngestSessions::description(const std::string& which) const {
    for (const auto& [id, kept] : sessions_.all()) {
        for (const auto& [name, part] : kept.at("parts").items()) {
            if (part.at("id") != which || !part.contains("address")) {
                continue;
            }
            const auto& wanted = kept.at("wanted");
            const auto& info = wanted.at("mbsDisSessInfos").at(name);
            const auto& own = part.at("address");
            const auto tmgi = part.contains("tmgi") ? part.at("tmgi")
                                                    : info.at("mbsSessionId").value("tmgi", json());
            const auto span = Schedule::of(wanted).value().span();
            constexpr std::int64_t kSince1900 = 2'208'988'800;
            const auto ntp = [](const std::optional<Time>& at) {
                return std::to_string(at.has_value() ? seconds(*at) + kSince1900 : 0);
            };
            const auto from = own.at("from").get<std::string>();
            const auto to = own.at("to").get<std::string>();
            const bool files = info.at("distrMethod") == "OBJECT";
            std::string out = "v=0\r\no=- " + std::to_string(own.at("tsi").get<std::uint32_t>()) +
                              " 1 IN IP4 " + from + "\r\ns=" + which + "\r\nt=" + ntp(span.start) +
                              " " + ntp(span.end) + "\r\n";
            if (tmgi.is_object()) {
                out += "a=mbs-servicetype:broadcast " + std::to_string(tmgi_number(tmgi)) + "\r\n";
            }
            if (files) {
                out += "a=FEC-declaration:0 encoding-id=0\r\n";
            }
            out += "a=source-filter: incl IN IP4 * " + from + "\r\n";
            if (files) {
                out += "a=flute-tsi:" + std::to_string(own.at("tsi").get<std::uint32_t>()) + "\r\n";
            }
            out += "m=application " + std::to_string(own.at("port").get<int>()) +
                   (files ? " FLUTE/UDP 0\r\n" : " UDP 0\r\n") + "c=IN IP4 " + to + "/1\r\n";
            if (files) {
                out += "a=FEC:0\r\n";
            }
            return out;
        }
    }
    return std::nullopt;
}

IngestSessions::Counts IngestSessions::counts() const {
    Counts out;
    for (const auto& [id, kept] : sessions_.all()) {
        if (kept.at("gone").get<bool>()) {
            continue;
        }
        ++out.sessions;
        out.on_air += std::ranges::count_if(
            kept.at("parts"), [](const json& part) { return part.at("state") == kActive; });
    }
    return out;
}

// --- subscriptions ---

IngestSessions::Result<IngestSessions::Made> IngestSessions::subscribe(const std::string& consumer,
                                                                       const json& wanted) {
    if (!get(consumer, wanted.at("mbsIngSessionId").get<std::string>()).has_value()) {
        return not_found("ingest session");
    }
    const auto id = news_.add({.owner = consumer,
                               .uri = wanted.at("notifUri").get<std::string>(),
                               .content = wanted,
                               .until = news_.end_of(std::nullopt),
                               .most = 0});
    if (!id.has_value()) {
        return refused(500, "INSUFFICIENT_RESOURCES", id.error().why);
    }
    return Made{.id = *id, .body = wanted};
}

IngestSessions::Result<json> IngestSessions::subscription(const std::string& consumer,
                                                          const std::string& id) const {
    auto content = news_.content(consumer, id);
    return content.has_value() ? Result<json>(*std::move(content))
                               : Result<json>(not_found("subscription"));
}

json IngestSessions::subscriptions(const std::string& consumer) const {
    auto out = json::array();
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        if (reader.owner == consumer) {
            out.push_back(reader.content);
        }
        return json::array();
    });
    return out;
}

IngestSessions::Result<json> IngestSessions::replace_subscription(const std::string& consumer,
                                                                  const std::string& id,
                                                                  const json& wanted) {
    const auto before = news_.content(consumer, id);
    if (!before.has_value()) {
        return not_found("subscription");
    }
    if (wanted.at("mbsIngSessionId") != before->at("mbsIngSessionId")) {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "mbsIngSessionId cannot be changed");
    }
    const auto done = news_.replace(id,
                                    {.owner = consumer,
                                     .uri = wanted.at("notifUri").get<std::string>(),
                                     .content = wanted,
                                     .until = news_.end_of(std::nullopt),
                                     .most = 0});
    return done.has_value() ? Result<json>(wanted) : Result<json>(not_found("subscription"));
}

std::optional<Refusal> IngestSessions::unsubscribe(const std::string& consumer,
                                                   const std::string& id) {
    if (!news_.end(consumer, id).has_value()) {
        return not_found("subscription").value();
    }
    return std::nullopt;
}

} // namespace mbsf
