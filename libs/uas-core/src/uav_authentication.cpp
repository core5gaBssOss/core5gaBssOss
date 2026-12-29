#include "uas_core/uav_authentication.hpp"

#include "sbi_core/multipart.hpp"

#include <spdlog/spdlog.h>

#include "TS29256_Nnef_Authentication.hpp"

namespace uas {

using nlohmann::json;

namespace {

constexpr const char* kPath = "/nnef-authentication/v1/uav-authentications";
constexpr const char* kPart = "service-level-aa";

struct Message {
    json root;
    std::vector<sbi_core::multipart::Part> parts;
};

tl::expected<Message, std::string> open(const std::string& content_type, const std::string& body) {
    Message out;
    if (sbi_core::multipart::is_multipart_related(content_type)) {
        auto parts = sbi_core::multipart::parse(content_type, body);
        if (!parts.has_value() || parts->empty()) {
            return tl::make_unexpected("a malformed multipart/related body");
        }
        out.root = json::parse(parts->front().body, nullptr, /*allow_exceptions=*/false);
        out.parts.assign(std::next(parts->begin()), parts->end());
    } else {
        out.root = json::parse(body, nullptr, /*allow_exceptions=*/false);
    }
    if (!out.root.is_object()) {
        return tl::make_unexpected("the JSON part is not an object");
    }
    return out;
}

// The first payload. AuthContainer.authMsgType has no value defined in TS 29.256 for either kind
// of payload, so its type is what the procedure is about.
std::optional<AaPayload>
payload_of(const std::optional<std::vector<sbi_gen::AuthContainer_Nnef_Authentication>>& container,
           const std::vector<sbi_core::multipart::Part>& parts) {
    for (const auto& one :
         container.value_or(std::vector<sbi_gen::AuthContainer_Nnef_Authentication>{})) {
        const auto as_json = json(one);
        const auto id = as_json.value("/authMsgPayload/contentId"_json_pointer, std::string{});
        for (const auto& part : parts) {
            if (!id.empty() && part.content_id == id && !part.body.empty()) {
                return AaPayload{.type = kUuaaPayload,
                                 .data = {part.body.begin(), part.body.end()}};
            }
        }
    }
    return std::nullopt;
}

std::string content_type_of(const sbi_core::http2::ClientResponse& resp) {
    const auto it = resp.headers.find("content-type");
    return it == resp.headers.end() ? std::string{} : it->second;
}

} // namespace

tl::expected<UavNotice, std::string> parse_uav_notice(const std::string& content_type,
                                                      const std::string& body) {
    const auto message = open(content_type, body);
    if (!message.has_value()) {
        return tl::make_unexpected(message.error());
    }
    try {
        const auto notice = message->root.get<sbi_gen::AuthNotification>();
        UavNotice out{.gpsi = notice.gpsi,
                      .device_id = notice.serviceLevelId,
                      .notify_corr_id = notice.notifyCorrId,
                      .payload = payload_of(notice.authContainer, message->parts)};
        if (notice.notifType.value == sbi_gen::NotifType::REAUTH) {
            out.what = UavNotice::What::Reauthenticate;
        } else if (notice.notifType.value == sbi_gen::NotifType::UPDATEAUTH) {
            out.what = UavNotice::What::Update;
        } else if (notice.notifType.value != sbi_gen::NotifType::REVOKE) {
            return tl::make_unexpected("an unknown notifType " + notice.notifType.value);
        }
        return out;
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
}

UavAuthentication::UavAuthentication(std::string nef_base,
                                     const std::string& nrf_base,
                                     const std::string& nf_instance_id,
                                     std::string nf_type,
                                     sbi_core::http2::TlsConfig tls,
                                     std::chrono::milliseconds timeout)
    : nef_base_(std::move(nef_base)), nf_type_(std::move(nf_type)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", nf_instance_id, "nnef-authentication", "NEF") {
    client_.set_timeouts(std::chrono::milliseconds(5000), timeout);
}

UavLoginStep UavAuthentication::next(UavLogin& login, const std::optional<AaPayload>& payload) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("uuaa: no NEF token: {}", token.error());
        return {};
    }
    json body{{"gpsi", login.gpsi}, {"serviceLevelId", login.device_id}, {"nfType", nf_type_}};
    body["authNotificationURI"] = login.notification_uri;
    if (!login.begun) {
        const auto add = [&](const char* name, const auto& value) {
            if (value.has_value()) {
                body[name] = *value;
            }
        };
        add("pei", login.pei);
        add("dnn", login.dnn);
        add("sNssai", login.snssai);
        add("ueLocInfo", login.location);
        if (!login.server_address.empty()) {
            body["authServerAddress"] = login.server_address;
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = nef_base_ + kPath;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (payload.has_value() && !payload->data.empty()) {
        body["authContainer"] = json::array({{{"authMsgPayload", {{"contentId", kPart}}}}});
        const auto encoded = sbi_core::multipart::encode(
            {{.content_type = "application/json", .content_id = std::nullopt, .body = body.dump()},
             {.content_type = "application/octet-stream",
              .content_id = kPart,
              .body = {payload->data.begin(), payload->data.end()}}});
        req.headers.emplace("content-type", encoded.content_type_header);
        req.body = encoded.body;
    } else {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::error("uuaa: the NEF does not answer: {}", resp.error());
        return {};
    }
    if (resp->status == 403) {
        // UAVAuthFailure. Only a rejection by the USS says something about the UAV.
        const auto failure = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
        const auto cause = failure.is_object()
                               ? failure.value("/error/cause"_json_pointer, std::string{})
                               : std::string{};
        spdlog::warn("uuaa: the UAV {} is not authorized: {}", login.device_id, cause);
        return {.result = UavLoginResult::Failure,
                .payload = std::nullopt,
                .authorized_id = {},
                .notify_corr_id = {},
                .profile_index = {},
                .release_resources =
                    failure.is_object() && failure.value("uasResourceRelease", false)};
    }
    if (resp->status != 200) {
        spdlog::error("uuaa: the NEF answers HTTP {}", resp->status);
        return {};
    }
    const auto message = open(content_type_of(*resp), resp->body);
    if (!message.has_value()) {
        spdlog::error("uuaa: the answer of the NEF: {}", message.error());
        return {};
    }
    try {
        const auto answer = message->root.get<sbi_gen::UAVAuthResponse_Nnef_Authentication>();
        login.begun = true;
        UavLoginStep out;
        out.payload = payload_of(answer.authContainer, message->parts);
        std::optional<std::string> result;
        for (const auto& one : answer.authContainer.value_or(
                 std::vector<sbi_gen::AuthContainer_Nnef_Authentication>{})) {
            if (one.authResult.has_value()) {
                result = one.authResult->value;
            }
        }
        if (!result.has_value() && answer.authResult.has_value() &&
            answer.authResult->is_string()) {
            result = answer.authResult->get<std::string>(); // the deprecated place
        }
        if (!result.has_value()) {
            if (!out.payload.has_value()) {
                spdlog::error("uuaa: the NEF gives neither a result nor a message for the UE");
                return {};
            }
            out.result = UavLoginResult::GoesOn;
            return out;
        }
        if (*result != sbi_gen::AuthResult_Nnef_Authentication::AUTH_SUCCESS) {
            out.result = UavLoginResult::Failure;
            return out;
        }
        out.result = UavLoginResult::Success;
        out.authorized_id = answer.serviceLevelId.value_or(login.device_id);
        out.notify_corr_id = answer.notifyCorrId.value_or("");
        out.profile_index = answer.authProfIndex.value_or("");
        return out;
    } catch (const json::exception& e) {
        spdlog::error("uuaa: the answer of the NEF: {}", e.what());
        return {};
    }
}

} // namespace uas
