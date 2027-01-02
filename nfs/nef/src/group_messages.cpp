#include "group_messages.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"

namespace nef {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using sbi_core::http2::problem_response;
using Response = GroupMessages::Response;
using Time = GroupMessages::Time;
using Kind = MbsBroadcasts::Kind;

constexpr const char* kPart = "message"; // the one distribution session, and its file
constexpr auto kTryAgain = 5s;
constexpr auto kForgotten = 24h; // after its end the company can still read how it went

Response incorrect(const std::string& why) {
    return problem_response(400, "Bad Request", why, "MANDATORY_IE_INCORRECT");
}
Response not_there() {
    return problem_response(404,
                            "Not Found",
                            "the application function has no such message",
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}
bool is_good(const Response& answer) {
    return answer.status >= 200 && answer.status < 300;
}
std::string id_of(const Response& made) {
    const auto& at = made.headers.find("location")->second;
    return at.substr(at.rfind('/') + 1);
}
std::int64_t seconds(Time at) {
    return at.time_since_epoch().count();
}
std::optional<Time> time_of(const json& wanted, const char* name) {
    const auto at = sbi_core::parse_rfc3339(wanted.at(name).get<std::string>());
    return at.has_value() ? std::optional(std::chrono::floor<std::chrono::seconds>(*at))
                          : std::nullopt;
}
json period_of(const json& wanted) {
    return json::array(
        {{{"startTime", wanted.at("startTime")}, {"stopTime", wanted.at("endTime")}}});
}
json shown(const json& record) {
    auto out = record.at("wanted");
    for (const char* name : {"delStatus", "mbsUserServAnmt"}) {
        if (record.contains(name)) {
            out[name] = record.at(name);
        }
    }
    return out;
}

} // namespace

GroupMessages::GroupMessages(nf_config::StateMap& messages,
                             nf_config::StateMap& parts,
                             Settings settings,
                             MbsTmgis::Send send,
                             Push push,
                             MbsTmgis::Notify notify,
                             MbsBroadcasts::Payer payer)
    : settings_(std::move(settings)), push_(std::move(push)), notify_(std::move(notify)),
      kept_(messages, settings_.broadcasts.most),
      broadcasts_(
          parts,
          [this] {
              auto inner = settings_.broadcasts;
              inner.most *= 3;        // a service, a session and a subscription for each
              inner.most_of_one *= 2; // of messages that are over, some are not cleaned up yet
              return inner;
          }(),
          std::move(send),
          [this](const std::string&, const std::string& id, const json& news) { heard(id, news); },
          std::move(payer)) {}

std::optional<json> GroupMessages::find(const std::string& caller, const std::string& id) const {
    auto record = kept_.get(id);
    return record.has_value() && record->at("caller") == caller && !record->contains("gone")
               ? record
               : std::nullopt;
}

std::optional<Response> GroupMessages::check(const json& wanted, Time now) const {
    const auto content = aka_crypto::eap::base64_decode(wanted.at("payload").get<std::string>());
    if (!content.has_value() || content->empty()) {
        return incorrect("payload is not base64, or empty");
    }
    if (content->size() > settings_.most_octets) {
        return problem_response(413,
                                "Content Too Large",
                                "a message has at most " + std::to_string(settings_.most_octets) +
                                    " octets",
                                std::nullopt);
    }
    const auto start = time_of(wanted, "startTime");
    const auto stop = time_of(wanted, "endTime");
    if (!start.has_value() || !stop.has_value() || *stop <= *start || *stop <= now) {
        return incorrect("endTime must come after startTime, and after now");
    }
    const auto& area = wanted.at("mbsServArea");
    if (!area.contains("taiList") && !area.contains("ncgiList")) { // this NEF has no map
        return problem_response(403,
                                "Forbidden",
                                "only tracking areas and cells are supported",
                                "MBS_SERVICE_AREA_NOT_SUPPORTED");
    }
    return std::nullopt;
}

Response GroupMessages::create(const std::string& caller,
                               const std::string& path,
                               const json& wanted,
                               Time now) {
    const std::lock_guard lock(mutex_);
    if (auto no = check(wanted, now)) {
        return *no;
    }
    const auto all = kept_.all();
    const auto has = std::ranges::count_if(all, [&](const auto& one) {
        return one.second.at("caller") == caller && !one.second.contains("gone");
    });
    if (static_cast<std::size_t>(has) >= settings_.broadcasts.most_of_one) {
        return problem_response(403,
                                "Forbidden",
                                "the application function has reached its number of messages",
                                "QUOTA_EXCEEDED"); // TS 29.122
    }
    json record{{"caller", caller}, {"wanted", wanted}, {"version", 1}, {"making", true}};
    for (const char* ours : {"delStatus", "mbsUserServAnmt", "servAreaWithoutMbs"}) {
        record["wanted"].erase(ours);
    }
    const auto id = kept_.add(record);
    if (!id.has_value()) {
        return problem_response(500,
                                "Internal Server Error",
                                "the NEF has no room for more messages",
                                "INSUFFICIENT_RESOURCES");
    }
    auto failed = make(caller, *id, record);
    if (!is_good(failed)) {
        record["gone"] = true;
        end(record);
        kept_.replace(*id, record); // step() does what is left
        return failed;
    }
    record.erase("making");
    kept_.replace(*id, record);
    auto created = Response::json(201, shown(record).dump());
    created.headers.emplace("location", settings_.broadcasts.self_base + path + "/" + *id);
    return created;
}

// TS 23.247 7.5.1 steps 3 to 8. The session gets its real time last: then nothing happens before
// the NEF has subscribed to it, and the answer has the announcement.
Response GroupMessages::make(const std::string& caller, const std::string& id, json& record) {
    const auto& wanted = record.at("wanted");
    const auto group = wanted.at("extGroupId").get<std::string>();
    const auto service = broadcasts_.create(
        Kind::Service,
        caller,
        "",
        {{"extServiceIds", {group}}, // by which its devices know it
         {"servType", "BROADCAST"},
         {"servClass", "urn:oma:bcast:oma_bsc:st:1.0"}, // the example of TS 29.580
         {"servAnnModes", {"PASSED_BACK"}},
         {"servNameDescs", json::array({{{"servName", group}, {"language", "eng"}}})}});
    if (!is_good(service)) {
        return service;
    }
    record["service"] = id_of(service);
    json part{{"distrMethod", "OBJECT"},
              {"maxContBitRate", settings_.bit_rate},
              {"tgtServAreas", wanted.at("mbsServArea")},
              {"objDistrInfo",
               {{"operatingMode", "SINGLE"}, {"objAcqMethod", "PUSH"}, {"objAcqIds", {kPart}}}}};
    if (wanted.contains("afId")) { // it pays
        part["mbsServInfo"] = {
            {"afAppId", wanted.at("afId")},
            {"mbsMediaComps",
             {{"1",
               {{"mbsMedCompNum", 1},
                {"mbsMediaInfo",
                 {{"mbsMedType", "DATA"}, {"maxReqMbsBwDl", settings_.bit_rate}}}}}}}};
    }
    if (wanted.contains("nrRedCapUeInfo")) {
        part["nrRedCapUeInfo"] = wanted.at("nrRedCapUeInfo");
    }
    const auto later = time_of(wanted, "endTime").value() + 24h;
    const auto session =
        broadcasts_.create(Kind::Session,
                           caller,
                           "",
                           {{"mbsUserServId", record.at("service")},
                            {"actPeriods",
                             json::array({{{"startTime", sbi_core::format_rfc3339(later)},
                                           {"stopTime", sbi_core::format_rfc3339(later + 1h)}}})},
                            {"mbsDisSessInfos", {{kPart, part}}}});
    if (!is_good(session)) {
        return session;
    }
    record["session"] = id_of(session);
    const auto subscription =
        broadcasts_.create(Kind::Subscription,
                           caller,
                           "",
                           {{"mbsIngSessionId", record.at("session")},
                            {"notifUri", id}, // only for heard()
                            {"eventSubscs",
                             json::array({{{"statusEvent", "SESSION_STARTED"}},
                                          {{"statusEvent", "SESSION_RELEASED"}},
                                          {{"statusEvent", "USER_DATA_ING_SESS_TERMINATED"}}})}});
    if (!is_good(subscription)) {
        return subscription;
    }
    record["subscription"] = id_of(subscription);
    auto timed = broadcasts_.one(Kind::Session,
                                 "PATCH",
                                 caller,
                                 record.at("session").get<std::string>(),
                                 {{"actPeriods", period_of(wanted)}});
    if (timed.status == 200) {
        if (const auto answer = json::parse(timed.body); answer.contains("mbsUserServiceAnmt")) {
            record["mbsUserServAnmt"] = answer.at("mbsUserServiceAnmt");
        }
    }
    return timed;
}

Response GroupMessages::list(const std::string& caller) const {
    auto out = json::array();
    for (const auto& [id, record] : kept_.all()) {
        if (record.at("caller") == caller && !record.contains("gone") &&
            !record.contains("making")) {
            out.push_back(shown(record));
        }
    }
    return Response::json(200, out.dump());
}

Response GroupMessages::get(const std::string& caller, const std::string& id) {
    const std::lock_guard lock(mutex_);
    auto record = find(caller, id);
    if (!record.has_value()) {
        return not_there();
    }
    if (!record->contains("mbsUserServAnmt") && !record->contains("over")) {
        look(*record); // there may be one now
        kept_.replace(id, *record);
    }
    return Response::json(200, shown(*record).dump());
}

// TS 23.247 7.5.2.
Response GroupMessages::change(const std::string& caller,
                               const std::string& id,
                               const json& patch,
                               Time now) {
    const std::lock_guard lock(mutex_);
    auto record = find(caller, id);
    if (!record.has_value()) {
        return not_there();
    }
    auto wanted = record->at("wanted");
    bool file = false;
    for (const char* name :
         {"payload", "mbsServArea", "startTime", "endTime", "notifUri", "nrRedCapUeInfo"}) {
        if (patch.contains(name)) {
            file = file || (wanted.value(name, json()) != patch.at(name) &&
                            std::string(name) != "notifUri");
            wanted[name] = patch.at(name);
        }
    }
    if (file) {
        if (record->contains("over")) {
            return incorrect("the message is over");
        }
        if (auto no = check(wanted, now)) {
            return *no;
        }
        json session = json::object();
        if (patch.contains("startTime") || patch.contains("endTime")) {
            session["actPeriods"] = period_of(wanted);
        }
        if (patch.contains("mbsServArea")) {
            auto area = wanted.at("mbsServArea");
            for (const char* kind : {"ncgiList", "taiList", "intendedServAreaList"}) {
                if (!area.contains(kind)) {
                    area[kind] = nullptr; // a merge patch would keep it
                }
            }
            session["mbsDisSessInfos"][kPart]["tgtServAreas"] = std::move(area);
        }
        if (patch.contains("nrRedCapUeInfo")) {
            session["mbsDisSessInfos"][kPart]["nrRedCapUeInfo"] = patch.at("nrRedCapUeInfo");
        }
        if (!session.empty()) {
            auto done = broadcasts_.one(Kind::Session,
                                        "PATCH",
                                        caller,
                                        record->at("session").get<std::string>(),
                                        std::move(session));
            if (!is_good(done)) {
                return done;
            }
        }
        (*record)["version"] = record->at("version").get<int>() + 1;
        record->erase("delStatus"); // it is told again
        if (record->contains("on")) {
            (*record)["due"] = 0;
        }
    }
    (*record)["wanted"] = std::move(wanted);
    kept_.replace(id, *record);
    return Response::json(200, shown(*record).dump());
}

Response GroupMessages::remove(const std::string& caller, const std::string& id) {
    const std::lock_guard lock(mutex_);
    auto record = find(caller, id);
    if (!record.has_value()) {
        return not_there();
    }
    auto no = end(*record);
    if (!no.has_value()) {
        (*record)["gone"] = true;
    }
    kept_.replace(id, *record);
    if (no.has_value()) {
        return *no;
    }
    if (record->contains("over")) {
        kept_.remove(id);
    }
    Response out;
    out.status = 204;
    return out;
}

std::optional<Response> GroupMessages::end(json& record) {
    const auto caller = record.at("caller").get<std::string>();
    std::optional<Response> on_the_air;
    bool all = true;
    for (const auto& [name, kind] : {std::pair{"subscription", Kind::Subscription},
                                     std::pair{"session", Kind::Session},
                                     std::pair{"service", Kind::Service}}) {
        if (!record.contains(name)) {
            continue;
        }
        auto done = broadcasts_.one(kind, "DELETE", caller, record.at(name).get<std::string>());
        if (is_good(done) || done.status == 404) {
            record.erase(name);
            continue;
        }
        all = false;
        if (kind == Kind::Session) {
            on_the_air = std::move(done);
            break;
        }
    }
    if (all) {
        record["over"] = true;
    }
    if (!on_the_air.has_value()) {
        record.erase("on");
        record.erase("due");
    }
    return on_the_air;
}

Response GroupMessages::notified(const std::string& hook, const json& news) {
    return broadcasts_.notified(hook, news);
}

void GroupMessages::heard(const std::string& id, const json& news) {
    const std::lock_guard lock(mutex_);
    auto record = kept_.get(id);
    if (!record.has_value() || record->contains("gone")) {
        return;
    }
    for (const auto& one : news.value("eventNotifs", json::array())) {
        if (one.at("statusEvent") == "SESSION_STARTED") { // a base station has it
            (*record)["on"] = true;
            (*record)["due"] = 0;
        } else {
            record->erase("on");
            record->erase("due");
        }
    }
    kept_.replace(id, *record);
}

std::optional<json> GroupMessages::look(json& record) {
    const bool known = record.contains("mbsUserServAnmt");
    const auto got = broadcasts_.one(Kind::Session,
                                     known ? "GET" : "PATCH", // only a change gives it
                                     record.at("caller").get<std::string>(),
                                     record.at("session").get<std::string>(),
                                     known ? json() : json::object());
    if (got.status != 200) {
        return std::nullopt;
    }
    auto session = json::parse(got.body);
    if (session.contains("mbsUserServiceAnmt")) {
        record["mbsUserServAnmt"] = session.at("mbsUserServiceAnmt");
    }
    return session;
}

void GroupMessages::tell(json& record, bool delivered) {
    record["delStatus"] = delivered;
    notify_(record.at("caller").get<std::string>(),
            record.at("wanted").at("notifUri").get<std::string>(),
            {{"delStatus", delivered}});
}

// TS 23.247 7.5.1 steps 11 to 16.
void GroupMessages::send(const std::string& id, json& record, Time now) {
    bool taken = false;
    if (const auto session = look(record)) {
        const auto& info = session->at("mbsDisSessInfos").at(kPart).at("objDistrInfo");
        if (info.contains("objIngUri")) {
            const auto content = aka_crypto::eap::base64_decode(
                record.at("wanted").at("payload").get<std::string>());
            taken = push_(info.at("objIngUri").get<std::string>() + kPart,
                          content.value(),
                          '"' + id + '-' + std::to_string(record.at("version").get<int>()) + '"');
        }
    }
    if (!taken) {
        record["due"] = seconds(now + kTryAgain);
        return;
    }
    if (settings_.repeat > 0s) {
        record["due"] = seconds(now + settings_.repeat);
    } else {
        record.erase("due");
    }
    if (!record.contains("delStatus")) {
        tell(record, true);
    }
}

void GroupMessages::step(Time now) {
    for (const auto& [id, unused] : kept_.all()) {
        const std::lock_guard lock(mutex_); // for each, so that requests need not wait for all
        const auto before = kept_.get(id);
        if (!before.has_value()) {
            continue;
        }
        auto record = *before;
        const auto stop = time_of(record.at("wanted"), "endTime").value();
        const bool gone = record.contains("gone") || record.contains("making"); // cut off
        if (gone || now >= stop) {
            if (!gone && !record.contains("delStatus")) {
                tell(record, false);
            }
            if (!record.contains("over") &&
                seconds(now) >= record.value("again", std::int64_t{0})) {
                end(record);
                record["again"] = seconds(now + kTryAgain);
            }
            if (record.contains("over") && (gone || now >= stop + kForgotten)) {
                kept_.remove(id);
                continue;
            }
        } else if (record.contains("due") && seconds(now) >= record.at("due").get<std::int64_t>()) {
            send(id, record, now);
        }
        if (record != *before) {
            kept_.replace(id, record);
        }
    }
}

} // namespace nef
