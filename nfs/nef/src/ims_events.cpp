#include "ims_events.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::Response;

constexpr const char* kApi = "/3gpp-ims-ee/v1/";
constexpr const char* kSubscriber = "SUBSCRIBER_SPECIFIC";
constexpr const char* kAnyone = "NON_SUBSCRIBER_SPECIFIC";

std::string now_text() {
    return sbi_core::format_rfc3339(std::chrono::system_clock::now());
}

Response not_found() {
    return sbi_core::http2::problem_response(
        404, "Not Found", "No such IMS event subscription", "SUBSCRIPTION_NOT_FOUND");
}

Response incorrect(const char* cause, const std::string& pointer, const std::string& why) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        why,
        cause,
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), why)});
}

// Table 5.43.5.2.2-1: one of tgtUeIds and anyUeInd, and events of that kind.
std::optional<Response> refusal(const json& wanted) {
    const bool users = wanted.contains("tgtUeIds");
    if (wanted.contains("anyUeInd") && !wanted.at("anyUeInd").get<bool>()) {
        return incorrect("OPTIONAL_IE_INCORRECT", "/anyUeInd", "anyUeInd must be true");
    }
    if (users == wanted.contains("anyUeInd")) {
        return incorrect("OPTIONAL_IE_INCORRECT",
                         "/tgtUeIds",
                         "one of tgtUeIds and anyUeInd must be present, and only one");
    }
    const auto& events = wanted.at("eventReqs");
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].at("imsEventType") != (users ? kSubscriber : kAnyone)) {
            return incorrect("MANDATORY_IE_INCORRECT",
                             "/eventReqs/" + std::to_string(i) + "/imsEventType",
                             users ? "tgtUeIds needs subscriber specific events"
                                   : "anyUeInd needs events that are not subscriber specific");
        }
    }
    return std::nullopt;
}

// The events under the reference IDs 1, 2, ...
json by_reference(const json& wanted) {
    json out = json::object();
    int reference = 0;
    for (const auto& event : wanted.at("eventReqs")) {
        out[std::to_string(++reference)] = event.at("imsEventConfig");
    }
    return out;
}

std::string cause_of(const json& problem) {
    return problem.is_object() ? problem.value("cause", std::string{}) : std::string{};
}

bool has_passed(const std::string& at) {
    const auto time = sbi_core::parse_rfc3339(at);
    return time && *time <= std::chrono::system_clock::now();
}

} // namespace

ImsEvents::ImsEvents(std::string hss_base,
                     std::string self_base,
                     AfDocumentStore& store,
                     sbi_core::ImsAs& application_servers,
                     Send send,
                     Notify notify)
    : hss_base_(std::move(hss_base)), self_base_(std::move(self_base)), store_(store),
      as_(application_servers), send_(std::move(send)), notify_(std::move(notify)) {}

std::mutex& ImsEvents::lock_of(const std::string& id) {
    return locks_[std::hash<std::string>{}(id) % locks_.size()];
}

std::string ImsEvents::callback(const std::string& af_id, const std::string& id) const {
    return self_base_ + "/nnef-callback/v1/ims-event-notify/" +
           sbi_core::uri::encode_path_segment(af_id) + "/" + id;
}

std::vector<ImsEvents::Given> ImsEvents::exchange(const std::string& id, std::vector<Given> given) {
    const std::scoped_lock lock(mutex_);
    const auto it = given_.find(id);
    if (it == given_.end()) {
        return given; // removed meanwhile: the caller takes back what it gave
    }
    return std::exchange(it->second.given, std::move(given));
}

void ImsEvents::take_back(const std::vector<Given>& given) {
    for (const auto& one : given) {
        if (!one.instance.empty()) {
            as_.unsubscribe(one.location);
            continue;
        }
        const auto resp = send_("DELETE", one.location, "");
        if (!resp || (resp->status >= 300 && resp->status != 404)) {
            spdlog::warn("nef: IMS event subscription {} not deleted at the HSS", one.location);
        }
    }
}

void ImsEvents::give_user(const std::string& user,
                          const json& body,
                          const std::string& id,
                          Outcome& outcome) {
    const auto resp =
        send_("POST",
              hss_base_ + "/nhss-ims-ee/v1/" + sbi_core::uri::encode_path_segment("impu-" + user) +
                  "/ee-subscriptions",
              body.dump());
    const auto answer = resp ? json::parse(resp->body, nullptr, false) : json();
    const auto location = resp ? resp->headers.find("location") : decltype(resp->headers.end()){};
    if (!resp || resp->status != 201 || location == resp->headers.end() || !answer.is_object() ||
        !answer.contains("imsEeSubscription")) {
        spdlog::warn("nef: the HSS did not take a user of IMS event subscription {} (status={})",
                     id,
                     resp ? resp->status : 0);
        outcome.failures.push_back({.user = user,
                                    .status = resp ? static_cast<int>(resp->status) : 0,
                                    .cause = cause_of(answer)});
        return;
    }
    outcome.given.push_back({.instance = {}, .location = location->second});
    const auto options =
        answer.at("imsEeSubscription").value("imsReportingOptions", json::object());
    outcome.expiries.push_back(options.contains("expiry")
                                   ? std::optional(options.at("expiry").get<std::string>())
                                   : std::nullopt);
    for (const auto& report : answer.value("statusEvents", json::array())) {
        outcome.reports.push_back(report);
    }
}

json ImsEvents::at_server(const std::string& af_id,
                          const std::string& id,
                          const json& wanted) const {
    return {{"eventList", by_reference(wanted)},
            {"anyUeInd", true},
            {"imsReportingOptions", wanted.at("imsReptReq")},
            {"notificationURI", callback(af_id, id)},
            {"notificationCorrelationId", id}};
}

void ImsEvents::give_server(const sbi_core::ImsAs::Found& server,
                            const json& body,
                            Outcome& outcome) {
    auto part = body;
    for (auto it = part["eventList"].begin(); it != part["eventList"].end();) {
        it = server.events.contains(it->at("imsEvent").get<std::string>())
                 ? std::next(it)
                 : part["eventList"].erase(it);
    }
    if (part["eventList"].empty()) {
        return; // it detects none of them
    }
    const auto answer = as_.subscribe(server.root, part);
    if (!answer || answer->status != 201 || answer->location.empty() ||
        !answer->body.contains("imsEventsSubscription")) {
        outcome.failures.push_back({.user = {},
                                    .status = answer ? answer->status : 0,
                                    .cause = answer ? cause_of(answer->body) : std::string{}});
        return;
    }
    outcome.given.push_back({.instance = server.instance, .location = answer->location});
    const auto options =
        answer->body.at("imsEventsSubscription").value("imsReportingOptions", json::object());
    outcome.expiries.push_back(options.contains("expiry")
                                   ? std::optional(options.at("expiry").get<std::string>())
                                   : std::nullopt);
    for (const auto& report : answer->body.value("eventReports", json::array())) {
        outcome.reports.push_back(report);
    }
}

ImsEvents::Outcome
ImsEvents::give(const std::string& af_id, const std::string& id, const json& wanted) {
    Outcome outcome;
    if (wanted.contains("tgtUeIds")) {
        const json body{{"notifId", id},
                        {"afId", af_id},
                        {"notificationURI", callback(af_id, id)},
                        {"subscrImsEvents", by_reference(wanted)},
                        {"imsReportingOptions", wanted.at("imsReptReq")}};
        for (const auto& user : wanted.at("tgtUeIds")) {
            give_user(user.get<std::string>(), body, id, outcome);
        }
        return outcome;
    }
    const auto servers = as_.find();
    if (!servers) {
        outcome.failures.push_back({.user = {}, .status = 0, .cause = {}});
        return outcome;
    }
    const auto body = at_server(af_id, id, wanted);
    for (const auto& server : *servers) {
        give_server(server, body, outcome);
    }
    return outcome; // no server at all is no failure: refresh() finds one that comes later
}

namespace {

// The error of a request that nobody took. An application error is relayed, 4.4.47.2.
Response all_failed(int status, const std::string& cause) {
    if (!cause.empty() && (status == 403 || status == 404)) {
        return sbi_core::http2::problem_response(status,
                                                 status == 403 ? "Forbidden" : "Not Found",
                                                 "the IMS did not take the subscription",
                                                 cause);
    }
    return sbi_core::http2::problem_response(
        500, "Internal Server Error", "the IMS did not take the subscription", "SYSTEM_FAILURE");
}

// The resource as the AF sees it: the last of the confirmed expiries, and the present state.
json represented(json wanted, const std::vector<std::optional<std::string>>& expiries) {
    std::optional<std::string> last;
    const bool all = !expiries.empty() &&
                     std::ranges::all_of(expiries, [](const auto& at) { return at.has_value(); });
    for (const auto& at : expiries) {
        if (all && (!last || sbi_core::parse_rfc3339(*at) > sbi_core::parse_rfc3339(*last))) {
            last = at;
        }
    }
    if (last) {
        wanted["imsReptReq"]["expiry"] = *last;
    }
    return wanted;
}

json with_reports(json resource, const json& reports) {
    const auto now = now_text();
    for (const auto& report : reports) {
        json one{{"imsEvent", report.at("imsEvent")}, {"timeStamp", now}};
        if (report.contains("eventReport")) {
            one["eventRptInfo"] = report.at("eventReport");
        }
        resource["immReports"].push_back(std::move(one));
    }
    return resource;
}

} // namespace

void ImsEvents::tell_failures(const std::string& af_id,
                              const std::string& id,
                              const json& wanted,
                              const std::vector<Failure>& failures) {
    for (const auto& failure : failures) {
        json out{{"subscriptionId", id},
                 {"notifCorrelationId", wanted.at("notifCorrelationId")},
                 {"imsFailureCause", failure.cause.empty() ? "SYSTEM_FAILURE" : failure.cause}};
        if (!failure.user.empty()) {
            out["tgtUeId"] = failure.user;
        }
        notify_(af_id, wanted.at("notifUri").get<std::string>(), out);
    }
}

Response
ImsEvents::create(const std::string& af_id, const std::string& consumer, const json& asked) {
    if (const auto refused = refusal(asked)) {
        return *refused;
    }
    auto wanted = asked;
    wanted.erase("immReports"); // of answers only
    const auto made = store_.create(af_id, wanted, consumer);
    if (!made) {
        return sbi_core::http2::problem_response(500,
                                                 "Internal Server Error",
                                                 "no room for another IMS event subscription",
                                                 "INSUFFICIENT_RESOURCES");
    }
    const auto& id = *made;
    const std::scoped_lock order(lock_of(id));
    {
        const std::scoped_lock lock(mutex_);
        given_[id].af_id = af_id;
    }
    const auto outcome = give(af_id, id, wanted);
    if (outcome.given.empty() && !outcome.failures.empty()) {
        store_.remove(af_id, id);
        const std::scoped_lock lock(mutex_);
        given_.erase(id);
        return all_failed(outcome.failures.front().status, outcome.failures.front().cause);
    }
    exchange(id, outcome.given);
    const auto resource = represented(wanted, outcome.expiries);
    store_.put(af_id, id, resource);
    tell_failures(af_id, id, wanted, outcome.failures);
    auto resp = Response::json(201, with_reports(resource, outcome.reports).dump());
    resp.headers.emplace("location", self_base_ + kApi + af_id + "/subscriptions/" + id);
    return resp;
}

Response ImsEvents::replace(const std::string& af_id, const std::string& id, const json& asked) {
    if (const auto refused = refusal(asked)) {
        return *refused;
    }
    auto wanted = asked;
    wanted.erase("immReports");
    const std::scoped_lock order(lock_of(id));
    if (!store_.get(af_id, id)) {
        return not_found();
    }
    const auto outcome = give(af_id, id, wanted);
    if (outcome.given.empty() && !outcome.failures.empty()) {
        return all_failed(outcome.failures.front().status, outcome.failures.front().cause);
    }
    // An IMS AS knows a subscription by its notification URI and correlation ID, so the new one of
    // the same server may be the old resource: that one stays.
    auto before = exchange(id, outcome.given);
    std::erase_if(before, [&](const Given& old) {
        return std::ranges::any_of(outcome.given,
                                   [&](const Given& now) { return now.location == old.location; });
    });
    take_back(before);
    const auto resource = represented(wanted, outcome.expiries);
    store_.put(af_id, id, resource);
    tell_failures(af_id, id, wanted, outcome.failures);
    return Response::json(200, with_reports(resource, outcome.reports).dump());
}

Response ImsEvents::patch(const std::string& af_id, const std::string& id, const json& changes) {
    auto resource = store_.get(af_id, id);
    if (!resource) {
        return not_found();
    }
    for (const char* name : {"eventReqs", "imsReptReq", "notifUri"}) { // ImsEESubscPatch
        if (changes.contains(name)) {
            (*resource)[name] = changes.at(name);
        }
    }
    return replace(af_id, id, *resource);
}

Response ImsEvents::remove(const std::string& af_id, const std::string& id) {
    const std::scoped_lock order(lock_of(id));
    if (!store_.remove(af_id, id)) {
        return not_found();
    }
    std::vector<Given> given;
    {
        const std::scoped_lock lock(mutex_);
        given = std::move(given_[id].given);
        given_.erase(id);
    }
    take_back(given);
    Response resp;
    resp.status = 204;
    return resp;
}

Response
ImsEvents::notified(const std::string& af_id, const std::string& id, const json& notification) {
    const auto resource = store_.get(af_id, id);
    if (!resource) {
        return not_found();
    }
    // tgtUeId and sessionId are of a whole ImsEENotif, so each pair gets one.
    std::map<std::pair<std::string, std::string>, json> by_user_and_session;
    for (const auto& event : notification.at("eventNotifications")) {
        json report{{"imsEvent", event.at("event")}, {"timeStamp", event.at("timestamp")}};
        if (event.contains("eventReport")) {
            report["eventRptInfo"] = event.at("eventReport");
        }
        by_user_and_session[{event.at("subscriberId").get<std::string>(),
                             event.value("sessionId", std::string{})}]
            .push_back(std::move(report));
    }
    for (const auto& [of, reports] : by_user_and_session) {
        json out{{"subscriptionId", id},
                 {"notifCorrelationId", resource->at("notifCorrelationId")},
                 {"tgtUeId", of.first},
                 {"reports", reports}};
        if (!of.second.empty()) {
            out["sessionId"] = of.second;
        }
        notify_(af_id, resource->at("notifUri").get<std::string>(), out);
    }
    Response resp;
    resp.status = 204;
    return resp;
}

void ImsEvents::refresh() {
    std::vector<std::pair<std::string, std::string>> all; // subscription, AF
    {
        const std::scoped_lock lock(mutex_);
        for (const auto& [id, kept] : given_) {
            all.emplace_back(id, kept.af_id);
        }
    }
    std::optional<std::vector<sbi_core::ImsAs::Found>> servers;
    bool looked = false;
    for (const auto& [id, af_id] : all) {
        const auto resource = store_.get(af_id, id);
        if (!resource) {
            continue;
        }
        if (has_passed(resource->at("imsReptReq").value("expiry", std::string{}))) {
            remove(af_id, id);
            continue;
        }
        if (resource->contains("tgtUeIds")) {
            continue; // the HSS follows its users
        }
        if (!std::exchange(looked, true)) {
            servers = as_.find();
        }
        if (!servers) {
            continue;
        }
        const std::scoped_lock order(lock_of(id));
        const auto current = store_.get(af_id, id);
        if (!current) {
            continue;
        }
        std::vector<Given> given;
        {
            const std::scoped_lock lock(mutex_);
            given = given_.at(id).given;
        }
        // One that left the NRF is gone with its subscriptions.
        std::erase_if(given, [&](const Given& one) {
            return std::ranges::none_of(
                *servers, [&](const auto& server) { return server.instance == one.instance; });
        });
        Outcome outcome;
        for (const auto& server : *servers) {
            if (std::ranges::none_of(
                    given, [&](const Given& one) { return one.instance == server.instance; })) {
                give_server(server, at_server(af_id, id, *current), outcome);
            }
        }
        given.insert(given.end(), outcome.given.begin(), outcome.given.end());
        exchange(id, std::move(given));
    }
}

} // namespace nef
