#include "mbs_sessions.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::problem_response;
using Response = sbi_core::http2::Response;

constexpr const char* kSessions = "/nmbsmf-mbssession/v1/mbs-sessions";
constexpr const char* kExpiry = "MBS_REL_TMGI_EXPIRY";

Response no_session() {
    return problem_response(
        404, "Not Found", "there is no such MBS session", "MBS_SESSION_CONTEXT_NOT_FOUND");
}
Response no_subscription() {
    return problem_response(
        404, "Not Found", "there is no such subscription", "SUBSCRIPTION_NOT_FOUND");
}
Response not_available() {
    return problem_response(
        500, "Internal Server Error", "the MBS session cannot be had now", "SYSTEM_FAILURE");
}
Response too_large() {
    return problem_response(
        403, "Forbidden", "no MB-SMF serves the whole area", "MBS_SERVICE_AREA_TOO_LARGE");
}
Response done() {
    Response out;
    out.status = 204;
    return out;
}

// What the MB-SMF says, in the words of table 5.20.7.3-1.
Response refusal_of(const std::optional<ClientResponse>& resp) {
    const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
    if (status != 400 && status != 403 && status != 404) {
        spdlog::warn("nef: the MB-SMF did not do a session request (status={})", status);
        return not_available();
    }
    const auto problem = json::parse(resp->body, nullptr, false);
    auto cause = problem.is_object() ? problem.value("cause", std::string{}) : std::string{};
    const auto why = problem.is_object() ? problem.value("detail", std::string{}) : std::string{};
    if (cause == "UNKNOWN_MBS_SESSION") {
        cause = "MBS_SESSION_CONTEXT_NOT_FOUND";
    } else if (cause == "FILTER_RESTRICTIONS_NOT_RESPECTED") {
        cause = "FILTER_RESTRICTIONS_NOT_OBSERVED";
    }
    return problem_response(status,
                            status == 400   ? "Bad Request"
                            : status == 403 ? "Forbidden"
                                            : "Not Found",
                            why.empty() ? "the MBS session request is refused" : why,
                            cause.empty() ? std::nullopt : std::optional(cause));
}

// Feature `number` of TS 29.571 SupportedFeatures, where the last digit has 1 to 4.
bool has_feature(const json& request, int number) {
    const auto features = request.value("suppFeat", std::string{});
    const auto digit = static_cast<std::size_t>((number - 1) / 4);
    if (features.size() <= digit) {
        return false;
    }
    const auto value =
        std::stoi(std::string(1, features[features.size() - 1 - digit]), nullptr, 16);
    return ((value >> ((number - 1) % 4)) & 1) != 0;
}
constexpr int kReducedArea = 2;

std::string root_of(const std::string& url) { // the apiRoot before the service
    return url.substr(0, url.find("/nmbsmf-mbssession/"));
}

std::optional<std::string> location_of(const ClientResponse& resp, const std::string& root) {
    const auto it = resp.headers.find("location");
    if (it == resp.headers.end()) {
        return std::nullopt;
    }
    return it->second.starts_with('/') ? root + it->second : it->second;
}

} // namespace

MbsSessions::MbsSessions(std::string self_base,
                         sbi_core::StoreLimits limits,
                         MbsTmgis& tmgis,
                         MbsTmgis::Send send,
                         MbsTmgis::Notify notify)
    : self_base_(std::move(self_base)), limits_(limits), tmgis_(tmgis), send_(std::move(send)),
      notify_(std::move(notify)) {}

std::optional<MbsSessions::Session> MbsSessions::session(const std::string& caller,
                                                         const std::string& ref) const {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    return it == sessions_.end() || it->second.caller != caller ? std::nullopt
                                                                : std::optional(it->second);
}

Response
MbsSessions::create(const std::string& caller, const std::string& path, const json& request) {
    const auto af_id = request.at("afId").get<std::string>();
    auto wanted = request.at("mbsSession");
    if (wanted.contains("extMbsServiceArea")) {
        return problem_response(403,
                                "Forbidden",
                                "only tracking areas and cells can be used",
                                "MBS_SERVICE_AREA_NOT_SUPPORTED");
    }
    {
        const std::lock_guard lock(mutex_);
        const auto mine = std::ranges::count_if(
            sessions_, [&](const auto& one) { return one.second.caller == caller; });
        if (std::cmp_greater_equal(mine, limits_.max_per_consumer)) {
            return problem_response(403,
                                    "Forbidden",
                                    "the application function has reached its number of sessions",
                                    "QUOTA_EXCEEDED"); // TS 29.122
        }
        if (std::cmp_greater_equal(sessions_.size(), limits_.max_entries)) {
            return problem_response(500,
                                    "Internal Server Error",
                                    "the NEF has no room for more sessions",
                                    "INSUFFICIENT_RESOURCES");
        }
    }
    const auto id = wanted.value("mbsSessionId", json::object());
    const auto area = wanted.value("mbsServiceArea", json());
    std::string root;
    if (id.contains("tmgi")) { // the MB-SMF that gave it out
        const auto own = tmgis_.mbsmf_of(af_id, id.at("tmgi"));
        if (!own.has_value()) {
            return problem_response(
                404, "Not Found", "the application function has no such TMGI", "UNKNOWN_TMGI");
        }
        root = *own;
    } else {
        const auto found = tmgis_.find(area);
        if (!found.has_value()) {
            return found.error();
        }
        root = *found;
    }
    const auto subscription = wanted.value("mbsSessionSubsc", json());
    wanted.erase("mbsSessionSubsc"); // the NEF has its own at the MB-SMF
    const auto resp = send_("POST", root + kSessions, json{{"mbsSession", wanted}}.dump());
    if (!resp.has_value() || resp->status != 201) {
        return refusal_of(resp);
    }
    const auto url = location_of(*resp, root);
    const auto answer = json::parse(resp->body, nullptr, false);
    if (!url.has_value() || !answer.is_object() || !answer.contains("mbsSession")) {
        return not_available();
    }
    auto made = answer.at("mbsSession");
    const bool smaller = has_feature(request, kReducedArea);
    if (made.contains("redMbsServArea") && !smaller) {
        send_("DELETE", *url, "");
        return too_large();
    }
    if (made.contains("tmgi") && made.contains("expirationTime")) {
        if (const auto until =
                sbi_core::parse_rfc3339_to_time_t(made.at("expirationTime").get<std::string>())) {
            tmgis_.adopt(af_id, root, made.at("tmgi"), *until);
        }
    }
    const auto ref = sbi_core::generate_uuid_v4();
    {
        const std::lock_guard lock(mutex_);
        sessions_[ref] = {.caller = caller,
                          .af_id = af_id,
                          .url = *url,
                          .id = made.at("mbsSessionId"),
                          .tmgi = made.value("tmgi", id.value("tmgi", json())),
                          .area_id = made.value("areaSessionId", json()),
                          .area = made.value("redMbsServArea", area),
                          .smaller_area = smaller};
    }
    if (!subscription.is_null()) {
        auto one = subscription;
        one["mbsSessionId"] = made.at("mbsSessionId");
        if (made.contains("areaSessionId")) {
            one["areaSessionId"] = made.at("areaSessionId");
        }
        const auto full = subscribed(
            caller, path + "/subscriptions", root, {{"afId", af_id}, {"subscription", one}});
        if (full.has_value()) {
            made["mbsSessionSubsc"] = full->at("subscription");
        }
    }
    json out{{"mbsSession", std::move(made)}};
    if (request.contains("suppFeat")) {
        out["suppFeat"] = smaller ? "2" : "0";
    }
    auto created = Response::json(201, out.dump());
    created.headers.emplace("location", path + "/" + ref);
    return created;
}

Response
MbsSessions::update(const std::string& caller, const std::string& ref, const json& changes) {
    const auto known = session(caller, ref);
    if (!known.has_value()) {
        return no_session();
    }
    for (const auto& change : changes) {
        if (change.at("path").get<std::string>().starts_with("/extMbsServiceArea")) {
            return problem_response(403,
                                    "Forbidden",
                                    "only tracking areas and cells can be used",
                                    "MBS_SERVICE_AREA_NOT_SUPPORTED");
        }
    }
    const auto patch = [&](const json& items) {
        std::optional<ClientResponse> resp;
        resp = send_("PATCH", known->url, items.dump());
        return resp;
    };
    const auto resp = patch(changes);
    if (!resp.has_value() || (resp->status != 200 && resp->status != 204)) {
        if (resp.has_value() && resp->status == 404) { // it ended there
            const std::lock_guard lock(mutex_);
            sessions_.erase(ref);
        }
        return refusal_of(resp);
    }
    if (resp->status == 204) {
        // The area as it is now, for a later change that the MB-SMF cannot do fully.
        try {
            const json before{{"mbsServiceArea", known->area}};
            auto only_area = json::array();
            for (const auto& change : changes) {
                if (change.at("path").get<std::string>().starts_with("/mbsServiceArea")) {
                    only_area.push_back(change);
                }
            }
            const auto after = before.patch(only_area).value("mbsServiceArea", json());
            const std::lock_guard lock(mutex_);
            if (const auto it = sessions_.find(ref); it != sessions_.end()) {
                it->second.area = after;
            }
        } catch (const json::exception& e) {
            spdlog::warn("nef: the area of MBS session {} is not known: {}", ref, e.what());
        }
        return done();
    }
    const auto answer = json::parse(resp->body, nullptr, false);
    const auto area =
        answer.is_object()
            ? answer.value("mbsSession", json::object()).value("redMbsServArea", json())
            : json();
    if (area.is_null()) {
        return not_available();
    }
    if (!known->smaller_area) { // it could not be told: then it is as before
        const auto back =
            known->area.is_null()
                ? json{{"op", "remove"}, {"path", "/mbsServiceArea"}}
                : json{{"op", "add"}, {"path", "/mbsServiceArea"}, {"value", known->area}};
        const auto restored = patch(json::array({back}));
        if (!restored.has_value() || restored->status != 204) {
            spdlog::warn("nef: MBS session {} keeps a smaller area than asked for", ref);
        }
        return too_large();
    }
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = sessions_.find(ref); it != sessions_.end()) {
            it->second.area = area;
        }
    }
    return Response::json(200, json{{"reducedMbsServArea", area}}.dump());
}

Response MbsSessions::remove(const std::string& caller, const std::string& ref) {
    const auto known = session(caller, ref);
    if (!known.has_value()) {
        return no_session();
    }
    const auto resp = send_("DELETE", known->url, "");
    const auto status = resp.has_value() ? resp->status : 0;
    if (status == 204 || status == 404) {
        const std::lock_guard lock(mutex_);
        sessions_.erase(ref);
        std::erase_if(subscriptions_, [&](const auto& one) { // the MB-SMF ends them too
            const auto& content = one.second.content.at("subscription");
            return content.value("mbsSessionId", json()) == known->id &&
                   content.value("areaSessionId", json()) == known->area_id;
        });
    }
    return status == 204 ? done() : refusal_of(resp);
}

tl::expected<json, Response> MbsSessions::subscribed(const std::string& caller,
                                                     const std::string& path,
                                                     const std::string& root,
                                                     const json& request) {
    const auto id = sbi_core::generate_uuid_v4();
    auto full = request;
    {
        const std::lock_guard lock(mutex_);
        const auto mine = std::ranges::count_if(
            subscriptions_, [&](const auto& one) { return one.second.caller == caller; });
        if (std::cmp_greater_equal(mine, limits_.max_per_consumer) ||
            std::cmp_greater_equal(subscriptions_.size(), limits_.max_entries)) {
            return tl::unexpected(problem_response(
                403, "Forbidden", "there are too many subscriptions", "QUOTA_EXCEEDED"));
        }
        // Before the MB-SMF knows it, as its first news may be faster than its answer.
        subscriptions_[id] = {.caller = caller, .url = "", .content = request};
    }
    auto own = request.at("subscription");
    own["notifyUri"] = self_base_ + "/nnef-callback/v1/mbs-session-notify/" + id;
    own.erase("notifyCorrelationId");
    own.erase("nfcInstanceId");
    const auto resp =
        send_("POST", root + kSessions + "/subscriptions", json{{"subscription", own}}.dump());
    const auto url =
        resp.has_value() && resp->status == 201 ? location_of(*resp, root) : std::nullopt;
    const auto answer = url.has_value() ? json::parse(resp->body, nullptr, false) : json();
    const std::lock_guard lock(mutex_);
    if (!answer.is_object() || !answer.contains("subscription")) {
        subscriptions_.erase(id);
        return tl::unexpected(refusal_of(resp));
    }
    full["subscriptionId"] = id;
    auto& content = full["subscription"];
    content["mbsSessionSubscUri"] = self_base_ + path + "/" + id;
    if (answer.at("subscription").contains("expiryTime")) {
        content["expiryTime"] = answer.at("subscription").at("expiryTime");
    }
    if (const auto it = subscriptions_.find(id); it != subscriptions_.end()) {
        it->second.url = *url;
        it->second.content = full;
    }
    return full;
}

Response
MbsSessions::subscribe(const std::string& caller, const std::string& path, const json& request) {
    const auto& wanted = request.at("subscription");
    std::string root;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [ref, one] : sessions_) {
            if (one.caller == caller && one.id == wanted.value("mbsSessionId", json())) {
                root = root_of(one.url);
            }
        }
    }
    if (root.empty()) {
        return no_session();
    }
    const auto full = subscribed(caller, path, root, request);
    if (!full.has_value()) {
        return full.error();
    }
    auto created = Response::json(201, full->dump());
    created.headers.emplace("location", path + "/" + full->at("subscriptionId").get<std::string>());
    return created;
}

Response MbsSessions::subscriptions(const std::string& caller) const {
    auto out = json::array();
    const std::lock_guard lock(mutex_);
    for (const auto& [id, one] : subscriptions_) {
        if (one.caller == caller && !one.url.empty()) {
            out.push_back(one.content);
        }
    }
    return Response::json(200, out.dump());
}

Response MbsSessions::subscription(const std::string& caller, const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto it = subscriptions_.find(id);
    return it == subscriptions_.end() || it->second.caller != caller
               ? no_subscription()
               : Response::json(200, it->second.content.dump());
}

Response MbsSessions::unsubscribe(const std::string& caller, const std::string& id) {
    std::string url;
    {
        const std::lock_guard lock(mutex_);
        const auto it = subscriptions_.find(id);
        if (it == subscriptions_.end() || it->second.caller != caller) {
            return no_subscription();
        }
        url = it->second.url;
    }
    const auto resp = send_("DELETE", url, "");
    if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
        return refusal_of(resp);
    }
    const std::lock_guard lock(mutex_);
    subscriptions_.erase(id);
    return done();
}

Response MbsSessions::notified(const std::string& id, const json& news) {
    json content;
    {
        const std::lock_guard lock(mutex_);
        const auto it = subscriptions_.find(id);
        if (it == subscriptions_.end()) {
            return no_subscription();
        }
        content = it->second.content;
        const auto& reports = news.at("eventList").at("eventReportList");
        if (std::ranges::any_of(reports,
                                [](const json& one) { return one.at("eventType") == kExpiry; })) {
            const auto& about = content.at("subscription");
            std::erase_if(sessions_, [&](const auto& one) {
                return one.second.id == about.value("mbsSessionId", json()) &&
                       one.second.area_id == about.value("areaSessionId", json());
            });
            subscriptions_.erase(it); // nothing more can come
        }
    }
    const auto& wanted = content.at("subscription");
    json list{{"eventReportList", news.at("eventList").at("eventReportList")}};
    if (wanted.contains("notifyCorrelationId")) {
        list["notifyCorrelationId"] = wanted.at("notifyCorrelationId");
    }
    notify_(content.at("afId").get<std::string>(),
            wanted.at("notifyUri").get<std::string>(),
            {{"eventList", std::move(list)}});
    return done();
}

void MbsSessions::sweep(std::chrono::system_clock::time_point now) {
    const auto time = std::chrono::system_clock::to_time_t(now);
    const std::lock_guard lock(mutex_);
    std::erase_if(sessions_, [&](const auto& one) {
        const auto& session = one.second;
        return !session.tmgi.is_null() && !tmgis_.mbsmf_of(session.af_id, session.tmgi).has_value();
    });
    std::erase_if(subscriptions_, [&](const auto& one) {
        const auto& content = one.second.content.at("subscription");
        const auto ends = sbi_core::parse_rfc3339_to_time_t(content.value("expiryTime", ""));
        return !one.second.url.empty() && ends.has_value() && *ends <= time;
    });
}

} // namespace nef
