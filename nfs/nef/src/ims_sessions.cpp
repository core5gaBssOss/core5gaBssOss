#include "ims_sessions.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <ranges>
#include <set>
#include <utility>

#include "TS29522_ImsSessionManagement.hpp"
#include "discovery.hpp"

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using Response = sbi_core::http2::Response;

constexpr const char* kSessions = "/nimsas-ism/v1/ims-sessions";

Response not_there() {
    return problem_response(404,
                            "Not Found",
                            "the application function has no such session",
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}
Response failed(const std::string& why) {
    return problem_response(500, "Internal Server Error", why, "SYSTEM_FAILURE");
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}
// 4.4.46.2: an application error of the IMS AS is relayed.
Response relayed(const std::optional<sbi_core::http2::ClientResponse>& answer) {
    const auto problem = answer ? json::parse(answer->body, nullptr, false) : json();
    if (answer && answer->status >= 400 && answer->status < 500 && answer->status != 401 &&
        problem.is_object() && problem.contains("cause")) {
        return problem_response(static_cast<int>(answer->status),
                                problem.value("title", "Refused"),
                                problem.value("detail", ""),
                                problem.at("cause").get<std::string>());
    }
    spdlog::warn("nef: an IMS AS did not take a session (status={})", answer ? answer->status : 0);
    return failed("no IMS application server takes it now");
}
bool worked(const std::optional<sbi_core::http2::ClientResponse>& answer) {
    return answer && answer->status >= 200 && answer->status < 300;
}

} // namespace

ImsSessions::ImsSessions(nf_config::StateMap& kept,
                         Settings settings,
                         MbsTmgis::Send send,
                         Notify notify,
                         MbsBroadcasts::Payer payer)
    : settings_(std::move(settings)), send_(std::move(send)), notify_(std::move(notify)),
      payer_(std::move(payer)), kept_(kept, settings_.most) {}

std::mutex& ImsSessions::lock_of(const std::string& key) {
    return locks_[std::hash<std::string>{}(key) % locks_.size()];
}

std::optional<ImsSessions::Mine> ImsSessions::mine(const std::string& caller,
                                                   const std::string& session) const {
    for (auto& [key, record] : kept_.all()) {
        if (record.at("caller") == caller && record.at("session") == session) {
            return Mine{.key = key, .record = record};
        }
    }
    return std::nullopt;
}

std::vector<std::string> ImsSessions::servers_of(const json& info) const {
    std::vector<std::string> users;
    const auto add = [&](const json& from, const char* name) {
        if (from.contains(name) &&
            !std::ranges::contains(users, from.at(name).get<std::string>())) {
            users.push_back(from.at(name).get<std::string>());
        }
    };
    for (const auto& media : info.at("mediaInfoSet")) {
        for (const auto& para : media.value("dcMediaParas", json::array())) {
            add(para, "targetId");
            for (const auto& target : para.value("targetIds", json::array())) {
                add(target, "calledIdentity");
                add(target, "callingIdentity");
            }
        }
    }
    add(info.at("sessionInfo"), "calledId");
    add(info.at("sessionInfo"), "callingId");
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& user : users) {
        const auto answer =
            send_("GET",
                  settings_.hss_base + "/nhss-ims-uecm/v1/" +
                      sbi_core::uri::encode_path_segment("impu-" + user) + "/imsas-registrations",
                  "");
        const auto body = worked(answer) ? json::parse(answer->body, nullptr, false) : json();
        if (!body.is_object()) {
            continue;
        }
        for (const auto& one : body.value("imsAsRegistrationList", json::array())) {
            const auto instance = one.value("imsasInstanceId", "");
            if (instance.empty() || !seen.insert(instance).second) {
                continue;
            }
            for (auto& root :
                 service_roots(send_, settings_.nrf_base, "IMS_AS", "nimsas-ism", instance)) {
                out.push_back(std::move(root));
            }
        }
    }
    return out;
}

json ImsSessions::for_ims_as(const json& info, const std::string& key) const {
    auto out = info;
    out["notifUri"] = settings_.self_base + "/nnef-callback/v1/ims-session-notify/" + key;
    out["notifCorrelationId"] = key;
    return out;
}

std::optional<ImsSessions::Response> ImsSessions::refusal(const std::string& caller,
                                                          json& wanted) const {
    const auto who = payer_(caller, wanted.at("afId").get<std::string>());
    if (!who) {
        return problem_response(403,
                                "Forbidden",
                                "the caller is not this application function",
                                "AF_NOT_AUTHORIZED"); // 5.42.7.3
    }
    wanted["afId"] = *who;
    const auto& info = wanted.at("imsSessionInfo");
    if (info.contains("notifUri") != info.contains("notifCorrelationId")) {
        return problem_response(400,
                                "Bad Request",
                                "notifUri and notifCorrelationId belong together",
                                "MANDATORY_IE_INCORRECT");
    }
    return std::nullopt;
}

ImsSessions::Response ImsSessions::create(const std::string& caller, const json& asked) {
    auto wanted = asked;
    if (auto no = refusal(caller, wanted)) {
        return *no;
    }
    const auto all = kept_.all();
    if (static_cast<std::size_t>(std::ranges::count_if(all, [&](const auto& one) {
            return one.second.at("caller") == caller;
        })) >= settings_.most_of_one) {
        return problem_response(403,
                                "Forbidden",
                                "the application function has reached its number of them",
                                "QUOTA_EXCEEDED"); // TS 29.122
    }
    const auto servers = servers_of(wanted.at("imsSessionInfo"));
    if (servers.empty()) {
        return problem_response(
            404, "Not Found", "no IMS application server serves these users", "USER_NOT_FOUND");
    }
    // Before the request: its news can be here before its answer.
    const auto key = kept_.add(
        {{"caller", caller}, {"session", ""}, {"root", servers.front()}, {"data", wanted}});
    if (!key) {
        return problem_response(500,
                                "Internal Server Error",
                                "the NEF has no room for more of them",
                                "INSUFFICIENT_RESOURCES");
    }
    const std::scoped_lock lock(lock_of(*key));
    const auto answer = send_(
        "POST", servers.front() + kSessions, for_ims_as(wanted.at("imsSessionInfo"), *key).dump());
    const auto made = worked(answer) ? json::parse(answer->body, nullptr, false) : json();
    if (!made.is_object() || !made.contains("sessionId") || !made.contains("mediaInfoSet")) {
        kept_.remove(*key);
        return relayed(answer);
    }
    const auto session = made.at("sessionId").get<std::string>();
    auto& info = wanted["imsSessionInfo"];
    info["sessionId"] = session;
    info["mediaInfoSet"] = made.at("mediaInfoSet"); // with the IDs of the IMS AS
    kept_.replace(*key,
                  {{"caller", caller},
                   {"session", session},
                   {"root", servers.front()},
                   {"data", wanted},
                   {"adds", true}});
    auto out = Response::json(201, wanted.dump());
    out.headers.emplace("location",
                        settings_.self_base + "/3gpp-ims-sm/v1/ims-sessions/" +
                            sbi_core::uri::encode_path_segment(session));
    return out;
}

ImsSessions::Response ImsSessions::list(const std::string& caller) const {
    auto out = json::array();
    for (const auto& [key, record] : kept_.all()) {
        if (record.at("caller") == caller && record.at("session") != "") {
            out.push_back(record.at("data"));
        }
    }
    return Response::json(200, out.dump());
}

ImsSessions::Response ImsSessions::get(const std::string& caller,
                                       const std::string& session) const {
    const auto found = session.empty() ? std::nullopt : mine(caller, session);
    return found ? Response::json(200, found->record.at("data").dump()) : not_there();
}

ImsSessions::Response
ImsSessions::replace(const std::string& caller, const std::string& session, const json& asked) {
    auto wanted = asked;
    if (auto no = refusal(caller, wanted)) {
        return *no;
    }
    wanted["imsSessionInfo"]["sessionId"] = session;
    const auto& info = wanted.at("imsSessionInfo");
    const auto before = session.empty() ? std::nullopt : mine(caller, session);
    if (before && before->record.at("data").at("afId") != wanted.at("afId")) {
        return problem_response(
            400, "Bad Request", "afId cannot be changed", "MANDATORY_IE_INCORRECT");
    }
    const auto servers =
        before ? std::vector{before->record.at("root").get<std::string>()} : servers_of(info);
    const auto key =
        before
            ? std::optional(before->key)
            : kept_.add({{"caller", caller}, {"session", session}, {"root", ""}, {"data", wanted}});
    if (!key) {
        return problem_response(500,
                                "Internal Server Error",
                                "the NEF has no room for more of them",
                                "INSUFFICIENT_RESOURCES");
    }
    const std::scoped_lock lock(lock_of(*key));
    if (before && !kept_.get(*key)) {
        return not_there(); // it ended meanwhile
    }
    const auto already =
        before ? before->record.at("data").at("imsSessionInfo").at("mediaInfoSet").size()
               : std::size_t{0};
    std::optional<sbi_core::http2::ClientResponse> answer;
    for (const auto& root : servers) {
        const auto at = root + kSessions + "/" + sbi_core::uri::encode_path_segment(session);
        if (info.at("mediaInfoSet").empty() && before) {
            // ImsSessionInfo has at least one media, so the last ones go with a PATCH.
            const auto& old = before->record.at("data").at("imsSessionInfo").at("mediaInfoSet");
            auto changes = json::array();
            for (std::size_t i = old.size(); i-- > 0;) {
                const auto path = "/mediaInfoSet/" + std::to_string(i);
                changes.push_back({{"op", "test"},
                                   {"path", path + "/mediaCorrectionId"},
                                   {"value", old[i].at("mediaCorrectionId")}});
                changes.push_back({{"op", "remove"}, {"path", path}});
            }
            answer = changes.empty() ? sbi_core::http2::ClientResponse{.status = 204,
                                                                       .headers = {},
                                                                       .body = {},
                                                                       .tls_exports = {}}
                                     : send_("PATCH", at, changes.dump());
        } else {
            answer = send_("PUT", at, for_ims_as(info, *key).dump());
        }
        if (worked(answer)) {
            kept_.replace(*key,
                          {{"caller", caller},
                           {"session", session},
                           {"root", root},
                           {"data", wanted},
                           {"adds", info.at("mediaInfoSet").size() > already}});
            return Response::json(200, wanted.dump());
        }
        if (!answer || answer->status != 404) {
            break; // 404: the other user's IMS AS may have it
        }
    }
    if (!before) {
        kept_.remove(*key);
    }
    return servers.empty() ? not_there() : relayed(answer);
}

ImsSessions::Response
ImsSessions::patch(const std::string& caller, const std::string& session, const json& changes) {
    const auto before = session.empty() ? std::nullopt : mine(caller, session);
    if (!before) {
        return not_there();
    }
    json after;
    try {
        after = before->record.at("data").patch(changes);
        // The generated type refuses what the YAML does not allow. The last media may go.
        after = json(after.get<sbi_gen::ImsSession>());
    } catch (const std::exception& e) {
        return problem_response(400,
                                "Bad Request",
                                std::string("Invalid JSON Patch: ") + e.what(),
                                "INVALID_MSG_FORMAT");
    }
    return replace(caller, session, after);
}

ImsSessions::Response ImsSessions::remove(const std::string& caller, const std::string& session) {
    const auto found = session.empty() ? std::nullopt : mine(caller, session);
    if (!found) {
        return not_there();
    }
    const auto answer = send_("DELETE",
                              found->record.at("root").get<std::string>() + kSessions + "/" +
                                  sbi_core::uri::encode_path_segment(session),
                              "");
    if (!worked(answer) && !(answer && answer->status == 404)) {
        return relayed(answer);
    }
    if (answer->status == 404) { // it is over already, and the news of it was lost
        kept_.remove(found->key);
    }
    return no_content(); // the record goes with SESSION_TERMINATION, which the company hears too
}

ImsSessions::Response ImsSessions::notified(const std::string& key, const json& news) {
    const std::scoped_lock lock(lock_of(key));
    auto record = kept_.get(key);
    if (!record) {
        return problem_response(404, "Not Found", "no such session", "SUBSCRIPTION_NOT_FOUND");
    }
    auto& info = (*record)["data"]["imsSessionInfo"];
    const auto event = news.at("eventType").get<std::string>();
    if (event == "SESSION_TERMINATION" || event == "SESSION_ESTABLISHMENT_FAILURE") {
        kept_.remove(key);
    } else {
        // What is there now. The IMS AS adds the MF's addresses, which are no part of the request.
        std::set<std::string> there;
        for (const auto& media : news.value("mediaInfoSet", json::array())) {
            there.insert(media.at("mediaCorrectionId").get<std::string>());
        }
        auto left = json::array();
        for (const auto& media : info.at("mediaInfoSet")) {
            if (there.contains(media.at("mediaCorrectionId").get<std::string>())) {
                left.push_back(media);
            }
        }
        if (left != info.at("mediaInfoSet")) {
            info["mediaInfoSet"] = std::move(left);
            kept_.replace(key, *record);
        }
    }
    const bool result = event.ends_with("_SUCCESS") && record->value("adds", false);
    if (info.contains("notifUri")) {
        auto out = news;
        out["notifCorrelationId"] = info.at("notifCorrelationId");
        notify_(record->at("data").at("afId").get<std::string>(),
                info.at("notifUri").get<std::string>(),
                out,
                result);
    }
    return no_content();
}

} // namespace nef
