#include "calls.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

#include "TS29392_MMTel_DCAppCall.hpp"
#include "TS29392_MMTel_DCAppManagement.hpp"
#include "TS29522_ImsSessionManagement.hpp"

namespace mmtel {

using nlohmann::json;
using sbi_core::http2::problem_response;
using Response = Calls::Response;
using Status = sbi_gen::Status_MMTel_DCAppManagement;

namespace {

constexpr const char* kControl = "mmtel-callcontrol";
constexpr const char* kAppCall = "mmtel-dcappcall";

Response not_there() {
    return problem_response(404,
                            "Not Found",
                            "this application server has no such session",
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}
Response no_room() {
    return problem_response(
        503, "Service Unavailable", "there are too many calls", "INSUFFICIENT_RESOURCES");
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}
Response relayed(const std::optional<sbi_core::http2::ClientResponse>& answer) {
    const auto problem = answer ? json::parse(answer->body, nullptr, false) : json();
    // 401: of this server, not of the application.
    if (answer && answer->status >= 400 && answer->status < 500 && answer->status != 401 &&
        problem.is_object() && problem.value("cause", "") != "AF_NOT_AUTHORIZED") {
        return problem_response(static_cast<int>(answer->status),
                                problem.value("title", "Refused"),
                                problem.value("detail", ""),
                                problem.contains("cause")
                                    ? std::optional(problem.at("cause").get<std::string>())
                                    : std::nullopt);
    }
    spdlog::warn("mmtel: the NEF did not take a session (status={}): {}",
                 answer ? answer->status : 0,
                 answer ? answer->body.substr(0, 300) : "");
    return problem_response(
        503, "Service Unavailable", "the network takes no session now", "NF_CONGESTION");
}
std::string why_of(const Response& refused) {
    const auto problem = json::parse(refused.body, nullptr, false);
    return problem.is_object() ? problem.value("detail", problem.value("title", "refused"))
                               : "refused";
}

// The data channel of an application, MediaInfoExternal of TS29175_Nimsas_ImsSessionManagement.
json channel(const std::string& application, const json& endpoint) {
    json para{{"dcType", "ADC"},
              {"adcType", endpoint.is_null() ? "P2P" : "P2A"},
              {"appBindingInfo", {{"applicationId", application}}}};
    if (!endpoint.is_null()) {
        para["mdc2EndpointInfo"] = {{"mdc2Protocol", "UDP/DTLS/SCTP"},
                                    {"mdc2EndpointDcAs", endpoint}};
    }
    auto id = sbi_core::generate_uuid_v4();
    std::erase(id, '-');
    return {{"mediaType", "DC"},
            {"mediaCorrectionId", id},
            {"dcMediaParas", json::array({std::move(para)})}};
}

} // namespace

Calls::Calls(nf_config::StateMap& state, Settings settings, Send send, Notify notify)
    : settings_(std::move(settings)), send_(std::move(send)), notify_(std::move(notify)),
      kept_(state, settings_.most) {}

std::mutex& Calls::lock_of(const std::string& key) {
    return locks_[std::hash<std::string>{}(key) % locks_.size()];
}

std::optional<Calls::Mine> Calls::mine(const std::string& id, const std::string& session) const {
    if (!session.empty()) {
        for (auto& [key, record] : kept_.all()) {
            if (record.at("server") == id && record.at("session") == session) {
                return Mine{.key = key, .record = record};
            }
        }
    }
    return std::nullopt;
}

json Calls::for_nef(const json& wanted, const std::string& key) const {
    auto out = wanted;
    out["afId"] = settings_.af_id;
    out["imsSessionInfo"]["notifUri"] = settings_.self_base + "/mmtel-callback/v1/sessions/" + key;
    out["imsSessionInfo"]["notifCorrelationId"] = key;
    return out;
}

tl::expected<json, Response> Calls::make(const std::string& id,
                                         const json& asked,
                                         const std::string& api,
                                         const std::string& tell) {
    const auto all = kept_.all();
    if (static_cast<std::size_t>(std::ranges::count_if(all, [&](const auto& one) {
            return one.second.at("server") == id;
        })) >= settings_.most_of_one) {
        return tl::unexpected(problem_response(
            403, "Forbidden", "the application server has too many calls", "QUOTA_EXCEEDED"));
    }
    json record{{"server", id},
                {"session", ""},
                {"data", asked},
                {"tell", tell},
                {"api", api},
                {"adds", true}};
    // Before the request: its news can be here before its answer.
    const auto key = kept_.add(record);
    if (!key) {
        return tl::unexpected(no_room());
    }
    const std::scoped_lock lock(lock_of(*key));
    const auto answer =
        send_("POST", settings_.nef_base + "/3gpp-ims-sm/v1/ims-sessions", for_nef(asked, *key));
    const auto made =
        answer && answer->status == 201 ? json::parse(answer->body, nullptr, false) : json();
    const auto info = made.is_object() ? made.value("imsSessionInfo", json::object()) : json();
    if (!info.is_object() || !info.contains("sessionId") || !info.contains("mediaInfoSet")) {
        kept_.remove(*key);
        return tl::unexpected(relayed(answer));
    }
    record["session"] = info.at("sessionId");
    record["data"]["imsSessionInfo"]["sessionId"] = info.at("sessionId");
    record["data"]["imsSessionInfo"]["mediaInfoSet"] = info.at("mediaInfoSet");
    kept_.replace(*key, record);
    return record;
}

tl::expected<json, Response> Calls::change(const std::string& id,
                                           const std::string& session,
                                           const json& asked,
                                           const std::string& api,
                                           const std::string& tell) {
    const auto before = mine(id, session);
    json record{{"server", id},
                {"session", session},
                {"data", asked},
                {"tell", tell},
                {"api", api},
                {"adds", true}};
    record["data"]["imsSessionInfo"]["sessionId"] = session;
    // A call that began without us is known by the ID that an IMS event told (TS 23.228 AG.2.1.1).
    const auto key = before ? std::optional(before->key) : kept_.add(record);
    if (!key) {
        return tl::unexpected(no_room());
    }
    const std::scoped_lock lock(lock_of(*key));
    if (before && !kept_.get(*key)) {
        return tl::unexpected(not_there()); // it ended meanwhile
    }
    const auto media = [](const json& data) -> const json& {
        return data.at("imsSessionInfo").at("mediaInfoSet");
    };
    record["adds"] = media(asked).size() > (before ? media(before->record.at("data")).size() : 0U);
    const auto answer = send_("PUT",
                              settings_.nef_base + "/3gpp-ims-sm/v1/ims-sessions/" +
                                  sbi_core::uri::encode_path_segment(session),
                              for_nef(record.at("data"), *key));
    if (!answer || answer->status < 200 || answer->status >= 300) {
        if (!before || (answer && answer->status == 404)) {
            kept_.remove(*key);
        }
        return tl::unexpected(relayed(answer));
    }
    kept_.replace(*key, record);
    return record;
}

Response Calls::create(const std::string& id, const json& wanted) {
    const auto made = make(id, wanted, kControl, "");
    if (!made) {
        return made.error();
    }
    auto out = Response::json(201, made->at("data").dump());
    out.headers.emplace(
        "location",
        settings_.self_base + "/mmtel-callcontrol/v1/ims-sessions/" +
            sbi_core::uri::encode_path_segment(made->at("session").get<std::string>()));
    return out;
}

Response Calls::replace(const std::string& id, const std::string& session, const json& wanted) {
    const auto before = mine(id, session);
    const auto done = change(
        id, session, wanted, kControl, before ? before->record.value("tell", "") : std::string{});
    return done ? Response::json(200, done->at("data").dump()) : done.error();
}

Response Calls::patch(const std::string& id, const std::string& session, const json& changes) {
    const auto before = mine(id, session);
    if (!before) {
        return not_there();
    }
    json after;
    try {
        // The generated type refuses what the YAML does not allow.
        after = json(before->record.at("data").patch(changes).get<sbi_gen::ImsSession>());
    } catch (const std::exception& e) {
        return problem_response(400,
                                "Bad Request",
                                std::string("Invalid JSON Patch: ") + e.what(),
                                "INVALID_MSG_FORMAT");
    }
    if (after.at("afId") != id) {
        return problem_response(
            400, "Bad Request", "afId cannot be changed", "MANDATORY_IE_INCORRECT");
    }
    return replace(id, session, after);
}

Response Calls::remove(const std::string& id, const std::string& session) {
    const auto found = mine(id, session);
    if (!found) {
        return not_there();
    }
    const auto answer = send_("DELETE",
                              settings_.nef_base + "/3gpp-ims-sm/v1/ims-sessions/" +
                                  sbi_core::uri::encode_path_segment(session),
                              nullptr);
    if (answer && answer->status == 404) {
        kept_.remove(found->key); // it is over, and the news of it was lost
        return no_content();
    }
    // The record goes with the news that the call has ended.
    return answer && answer->status == 204 ? no_content() : relayed(answer);
}

json Calls::app_call(const std::string& id,
                     const Server& server,
                     const Applications& applications,
                     const json& wanted) {
    json out{{"terminatingId", wanted.at("terminatingId")}, {"callType", wanted.at("callType")}};
    const auto failed = [&out](const std::string& why) {
        out["callResult"] = Status::FAILED;
        out["failureCause"] = why;
        return out;
    };
    const bool two_phones = wanted.at("callType") == sbi_gen::CallType::P2P;
    const auto from = wanted.value("originatingId", two_phones ? "" : server.identity);
    if (from.empty()) {
        return failed("originatingId is needed");
    }
    out["originatingId"] = from;
    const auto profile = wanted.value("appProfileRequested", json());
    if (profile.is_null() && !wanted.value("dcMediaInfo", false)) {
        return failed("a call needs a data channel (dcMediaInfo): voice alone is not offered");
    }
    json media;
    if (profile.is_null()) { // the phone gets the list of its applications
        media = {{"mediaType", "DC"},
                 {"mediaCorrectionId", "list"},
                 {"dcMediaParas", json::array({{{"dcType", "BDC"}}})}};
        if (!two_phones) {
            media["dcMediaParas"][0]["targetIds"] =
                json::array({{{"calledIdentity", wanted.at("terminatingId")}}});
        }
    } else {
        const auto application = profile.value("appId", "");
        if (const auto why = applications.unusable(id, application, Applications::Clock::now())) {
            return failed(*why);
        }
        if (!two_phones && server.endpoint.is_null()) {
            return failed("the operator has set no data_channel_end for this application server");
        }
        out["appProfileRequested"] = profile;
        media = channel(application, two_phones ? json() : server.endpoint);
    }
    const json session{
        {"afId", id},
        {"imsSessionInfo",
         {{"sessionInfo", {{"callingId", from}, {"calledId", wanted.at("terminatingId")}}},
          {"mediaInfoSet", json::array({std::move(media)})}}}};
    const auto made = make(id, session, kAppCall, wanted.at("notificationInfo"));
    if (!made) {
        return failed(why_of(made.error()));
    }
    out["callResult"] = Status::SUCCESS;
    out["sessionId"] = made->at("session");
    return out;
}

json Calls::add_application(const std::string& id,
                            const Server& server,
                            const Applications& applications,
                            const json& wanted) {
    const auto session = wanted.at("sessionId").get<std::string>();
    const auto failed = [&](const std::string& why) {
        return json{{"sessionId", session}, {"result", Status::FAILED}, {"cause", why}};
    };
    const auto application = wanted.at("dcAppId").get<std::string>();
    if (const auto why = applications.unusable(id, application, Applications::Clock::now())) {
        return failed(*why);
    }
    if (server.endpoint.is_null()) {
        return failed("the operator has set no data_channel_end for this application server");
    }
    const auto before = mine(id, session);
    if (!before) {
        return failed("this application server has no such session");
    }
    auto after = before->record.at("data");
    after["imsSessionInfo"]["mediaInfoSet"].push_back(channel(application, server.endpoint));
    const auto done = change(id, session, after, kAppCall, wanted.at("notificationInfo"));
    return done ? json{{"sessionId", session}, {"result", Status::SUCCESS}}
                : failed(why_of(done.error()));
}

Response Calls::notified(const Servers& servers, const std::string& key, const json& notification) {
    News news;
    {
        const std::scoped_lock lock(lock_of(key));
        auto record = kept_.get(key);
        if (!record) {
            return problem_response(404, "Not Found", "no such session", "SUBSCRIPTION_NOT_FOUND");
        }
        auto& info = (*record)["data"]["imsSessionInfo"];
        const auto event = notification.at("eventType").get<std::string>();
        news.server_id = record->at("server");
        news.api = record->at("api");
        news.is_result = event.ends_with("_SUCCESS") && record->value("adds", false);

        auto told = notification;
        told["notifCorrelationId"] = info.value("notifCorrelationId", info.value("sessionId", key));
        if (info.contains("notifUri")) { // MMTel_CallControl_Notify, 5.5.2.5
            news.to.emplace_back(info.at("notifUri"), told);
        }
        if (const auto tell = record->value("tell", ""); !tell.empty()) {
            // MMTel_DCAppCall_Notify, 5.3.2.4. mediaResourceInfo is an object without a type: it
            // has what TS 29.175 says of the media, so the address where the channel begins too.
            news.to.emplace_back(tell,
                                 json{{"sessionId", notification.at("sessionId")},
                                      {"mediaResourceInfo", told},
                                      {"mediaDirection", "A2P"}});
        }
        const auto server = servers.find(news.server_id);
        if (server != servers.end() && !server->second.event_uri.empty() &&
            server->second.event_uri != info.value("notifUri", "")) { // 5.4.2.2
            news.to.emplace_back(server->second.event_uri, told);
        }

        if (event == "SESSION_TERMINATION" || event == "SESSION_ESTABLISHMENT_FAILURE") {
            kept_.remove(key);
        } else {
            std::set<std::string> there;
            for (const auto& media : notification.value("mediaInfoSet", json::array())) {
                there.insert(media.at("mediaCorrectionId").get<std::string>());
            }
            auto& media = info["mediaInfoSet"];
            media.erase(std::remove_if(media.begin(),
                                       media.end(),
                                       [&](const json& one) {
                                           return !there.contains(one.at("mediaCorrectionId"));
                                       }),
                        media.end());
            kept_.replace(key, *record);
        }
    }
    notify_(news);
    return no_content();
}

} // namespace mmtel
