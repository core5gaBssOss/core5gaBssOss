#include "oam_provisioning.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <regex>
#include <sbi_core/json_body.hpp>

namespace udr::oam {

using nlohmann::json;

namespace {

bool matches(const json& v, const std::regex& re) {
    return v.is_string() && std::regex_match(v.get<std::string>(), re);
}

// AuthMethod (TS29505_Subscription_Data.yaml) is an anyOf enum-or-string; only the enum values are
// accepted here, since UDM can only act on those.
bool known_auth_method(const json& v) {
    static const std::vector<std::string> kMethods = {
        "5G_AKA", "EAP_AKA_PRIME", "EAP_TLS", "EAP_TTLS", "NONE"};
    return v.is_string() &&
           std::find(kMethods.begin(), kMethods.end(), v.get<std::string>()) != kMethods.end();
}

tl::unexpected<std::string> bad(const std::string& msg) {
    return tl::unexpected(msg);
}

} // namespace

bool peer_allowed(const sbi_core::http2::Request& req, const std::vector<std::string>& allowed) {
    const auto on_list = [&allowed](const std::string& id) {
        return !id.empty() && std::find(allowed.begin(), allowed.end(), id) != allowed.end();
    };
    if (on_list(req.peer_cert_cn)) {
        return true;
    }
    return std::any_of(req.peer_cert_dns_names.begin(), req.peer_cert_dns_names.end(), on_list);
}

namespace {

// Supi pattern (TS29571_CommonData.yaml) also admits gci-/gli- forms; this API accepts an IMSI, the
// form bss/provisioning allocates, and a NAI with the characters the UDM accepts (ADR-0908).
bool usable_supi(const std::string& ue_id) {
    static const std::regex kSupi("^(imsi-[0-9]{5,15}|nai-[A-Za-z0-9._+=!~-]+@[A-Za-z0-9.-]+)$");
    return ue_id.size() <= 253 && std::regex_match(ue_id, kSupi);
}

} // namespace

tl::expected<nlohmann::json, std::string>
parse_authentication_subscription(const std::string& ue_id, const json& auth) {
    static const std::regex kHex128("^[A-Fa-f0-9]{32}$");
    static const std::regex kAmf("^[A-Fa-f0-9]{4}$");
    static const std::regex kSqn("^[A-Fa-f0-9]{12}$");

    if (!usable_supi(ue_id)) {
        return bad("ueId must be a SUPI: imsi-<5..15 digits> or nai-<user>@<realm>");
    }
    if (!auth.is_object()) {
        return bad("authenticationSubscription must be an object");
    }
    // AuthenticationSubscription (TS29505_Subscription_Data.yaml): authenticationMethod required.
    if (!known_auth_method(auth.value("authenticationMethod", json()))) {
        return bad("authenticationSubscription.authenticationMethod missing or not an AuthMethod");
    }
    const auto method = auth["authenticationMethod"].get<std::string>();
    if (method == "5G_AKA" || method == "EAP_AKA_PRIME") {
        // AKA needs K and OPc (TS 35.206: 128-bit each). The YAML types both as plain strings;
        // 32 hex digits is this API's own stricter requirement.
        if (!matches(auth.value("encPermanentKey", json()), kHex128)) {
            return bad("authenticationSubscription.encPermanentKey must be 32 hex digits for AKA");
        }
        if (!matches(auth.value("encOpcKey", json()), kHex128)) {
            return bad("authenticationSubscription.encOpcKey must be 32 hex digits for AKA");
        }
    }
    if (auth.contains("authenticationManagementField") &&
        !matches(auth["authenticationManagementField"], kAmf)) {
        return bad("authenticationSubscription.authenticationManagementField must be 4 hex digits");
    }
    if (auth.contains("sequenceNumber")) {
        const json& sn = auth["sequenceNumber"];
        if (!sn.is_object() || (sn.contains("sqn") && !matches(sn["sqn"], kSqn))) {
            return bad("authenticationSubscription.sequenceNumber.sqn must be 12 hex digits");
        }
    }
    if (auth.contains("supi") && auth["supi"] != ue_id) {
        return bad("authenticationSubscription.supi does not match the ueId in the path");
    }
    return auth;
}

tl::expected<SubscriberDocuments, std::string> parse_subscriber_documents(const std::string& ue_id,
                                                                          const json& body) {
    static const std::regex kPlmn("^[0-9]{5,6}$");

    if (!usable_supi(ue_id)) {
        return bad("ueId must be a SUPI: imsi-<5..15 digits> or nai-<user>@<realm>");
    }
    if (!body.is_object()) {
        return bad("body must be a JSON object");
    }
    SubscriberDocuments docs;
    if (!matches(body.value("servingPlmnId", json()), kPlmn)) {
        return bad("servingPlmnId must be MCC+MNC (5 or 6 digits)");
    }
    docs.serving_plmn_id = body["servingPlmnId"].get<std::string>();

    // ADR-0569: authenticationSubscription is optional. Without it the subscriber's credentials
    // stay as the keys-only route wrote them, so a network-data write never carries K/OPc.
    for (const char* key :
         {"amData", "smfSelectionData", "smData", "amPolicyData", "smPolicyData"}) {
        if (!body.contains(key) || !body[key].is_object()) {
            return bad(std::string(key) + " is required and must be an object");
        }
    }

    // SessionManagementSubscriptionData: singleNssai is required (TS29503_Nudm_SDM.yaml).
    if (!body["smData"].contains("singleNssai") || !body["smData"]["singleNssai"].is_object()) {
        return bad("smData.singleNssai is required (SessionManagementSubscriptionData)");
    }
    // SmPolicyData: smPolicySnssaiData is required, minProperties 1 (TS29519_Policy_Data.yaml).
    const json& sm_pol = body["smPolicyData"];
    if (!sm_pol.contains("smPolicySnssaiData") || !sm_pol["smPolicySnssaiData"].is_object() ||
        sm_pol["smPolicySnssaiData"].empty()) {
        return bad("smPolicyData.smPolicySnssaiData is required with at least one S-NSSAI");
    }

    if (body.contains("authenticationSubscription")) {
        auto auth = parse_authentication_subscription(ue_id, body["authenticationSubscription"]);
        if (!auth.has_value()) {
            return tl::unexpected(auth.error());
        }
        docs.authentication_subscription = std::move(*auth);
    }

    // ADR-0852: SmsSubscriptionData and SmsManagementSubscriptionData (TS29503_Nudm_SDM.yaml).
    for (const auto& [key, target] :
         {std::pair{"smsData", &docs.sms_data}, std::pair{"smsMngData", &docs.sms_mng_data}}) {
        if (!body.contains(key)) {
            continue;
        }
        if (!body[key].is_object()) {
            return bad(std::string(key) + " must be an object");
        }
        for (const char* flag : {"smsSubscribed",
                                 "mtSmsSubscribed",
                                 "mtSmsBarringAll",
                                 "mtSmsBarringRoaming",
                                 "moSmsSubscribed",
                                 "moSmsBarringAll",
                                 "moSmsBarringRoaming"}) {
            if (body[key].contains(flag) && !body[key][flag].is_boolean()) {
                return bad(std::string(key) + "." + flag + " must be true or false");
            }
        }
        *target = body[key];
    }

    docs.am_data = body["amData"];
    docs.smf_selection_data = body["smfSelectionData"];
    docs.sm_data = body["smData"];
    docs.am_policy_data = body["amPolicyData"];
    docs.sm_policy_data = sm_pol;
    return docs;
}

namespace {

sbi_core::http2::Response refuse_peer(const sbi_core::http2::Request& req) {
    spdlog::warn("udr: OAM provisioning refused for mTLS peer CN='{}'", req.peer_cert_cn);
    return sbi_core::http2::problem_response(
        403, "Forbidden", "mTLS peer is not an authorised provisioning client", std::nullopt);
}

// parse_error's what() can quote the offending input, which may contain K/OPc.
std::optional<json> parse_body(const sbi_core::http2::Request& req) {
    try {
        return std::optional<json>(std::in_place, json::parse(req.body));
    } catch (const json::parse_error&) {
        return std::nullopt;
    }
}

sbi_core::http2::Response malformed() {
    return sbi_core::http2::problem_response(
        400, "Malformed JSON", "request body is not valid JSON", "INVALID_MSG_FORMAT");
}

sbi_core::http2::Response status_only(int status) {
    sbi_core::http2::Response resp;
    resp.status = status;
    return resp;
}

} // namespace

void register_routes(sbi_core::http2::Server& server,
                     SubscriberProvisioningStore& store,
                     std::vector<std::string> allowed_clients,
                     ChangeListener on_change) {
    server.add_route(
        "PUT",
        std::string(kOamProvisioningRoot) + "/subscribers/{ueId}",
        [&store, allowed = allowed_clients, on_change](const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            const auto body = parse_body(req);
            if (!body.has_value()) {
                return malformed();
            }
            const auto& ue_id = req.path_params.at("ueId");
            auto docs = parse_subscriber_documents(ue_id, *body);
            if (!docs.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", docs.error(), "UNSPECIFIED_MSG_FAILURE");
            }
            const auto outcome = store.replace(ue_id, *docs);
            if (outcome == ProvisionWrite::NoCredentials) {
                return sbi_core::http2::problem_response(
                    409,
                    "Conflict",
                    "subscriber has no credentials; PUT its authentication-subscription first or "
                    "include authenticationSubscription",
                    std::nullopt);
            }
            const bool created = outcome == ProvisionWrite::Created;
            spdlog::info("udr: OAM provisioning {} subscriber {}{}",
                         created ? "created" : "replaced",
                         ue_id,
                         docs->authentication_subscription ? "" : " (network data only)");
            if (on_change) {
                on_change(ue_id,
                          docs->serving_plmn_id,
                          json{{"am-data", docs->am_data}, {"sm-data", docs->sm_data}});
            }
            return status_only(created ? 201 : 204);
        },
        // Not an SBI API: no OAuth2 bearer, the mTLS peer allow-list above decides (ADR-0382,
        // ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-1110: what the subscriber has, for the operator console. Never the credentials.
    server.add_route(
        "GET",
        std::string(kOamProvisioningRoot) + "/subscribers/{ueId}",
        [&store, allowed = allowed_clients](const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            const auto found = store.read(req.path_params.at("ueId"));
            return found.has_value() ? sbi_core::http2::Response::json(200, found->dump())
                                     : sbi_core::http2::problem_response(
                                           404, "Not Found", "no such subscriber", std::nullopt);
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0876: the subscription ends. The credentials go too, so the SIM is refused from then on.
    server.add_route(
        "DELETE",
        std::string(kOamProvisioningRoot) + "/subscribers/{ueId}",
        [&store, allowed = allowed_clients, on_change](const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            const auto& ue_id = req.path_params.at("ueId");
            const auto removed = store.remove(ue_id);
            if (!removed.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "no such subscriber", std::nullopt);
            }
            spdlog::info("udr: OAM provisioning removed subscriber {}", ue_id);
            if (on_change) {
                for (const auto& plmn : *removed) {
                    on_change(ue_id, plmn, json{{"am-data", nullptr}, {"sm-data", nullptr}});
                }
            }
            return status_only(204);
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0569: the keys-only write. The body is one AuthenticationSubscription
    // (TS29505_Subscription_Data.yaml); nothing else of the subscriber changes.
    server.add_route(
        "PUT",
        std::string(kOamProvisioningRoot) + "/subscribers/{ueId}/authentication-subscription",
        [&store, allowed = std::move(allowed_clients)](const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            const auto body = parse_body(req);
            if (!body.has_value()) {
                return malformed();
            }
            const auto& ue_id = req.path_params.at("ueId");
            auto auth = parse_authentication_subscription(ue_id, *body);
            if (!auth.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", auth.error(), "UNSPECIFIED_MSG_FAILURE");
            }
            const bool created = store.replace_authentication(ue_id, *auth);
            spdlog::info("udr: OAM provisioning {} credentials of {}",
                         created ? "created" : "replaced",
                         ue_id);
            return status_only(created ? 201 : 204);
        },
        sbi_core::http2::RouteAuth::None);
}

void register_consent_routes(sbi_core::http2::Server& server,
                             UcDataStore& consents,
                             std::vector<std::string> allowed_clients) {
    const auto path = std::string(kOamProvisioningRoot) + "/subscribers/{ueId}/uc-data";
    const auto not_there = [] {
        return sbi_core::http2::problem_response(
            404, "Not Found", "no such subscriber", std::nullopt);
    };
    server.add_route(
        "GET",
        path,
        [&consents, allowed = allowed_clients](const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            // Nothing recorded: the customer has agreed to nothing.
            return sbi_core::http2::Response::json(
                200, consents.get(req.path_params.at("ueId")).value_or(json::object()).dump());
        },
        sbi_core::http2::RouteAuth::None);
    server.add_route(
        "PATCH",
        path,
        [&consents, not_there, allowed = std::move(allowed_clients)](
            const sbi_core::http2::Request& req) {
            if (!peer_allowed(req, allowed)) {
                return refuse_peer(req);
            }
            const auto type = req.headers.find("content-type");
            if (type == req.headers.end() ||
                !type->second.starts_with("application/merge-patch+json")) {
                return sbi_core::http2::problem_response(415,
                                                         "Unsupported Media Type",
                                                         "application/merge-patch+json is needed",
                                                         std::nullopt);
            }
            const auto body = parse_body(req);
            if (!body.has_value()) {
                return malformed();
            }
            const auto given = body->find("userConsentPerPurposeList");
            const bool usable = body->size() == 1 && given != body->end() && given->is_object() &&
                                !given->empty() && std::ranges::all_of(*given, [](const json& one) {
                                    return one == "CONSENT_GIVEN" || one == "CONSENT_NOT_GIVEN";
                                });
            if (!usable) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "userConsentPerPurposeList: CONSENT_GIVEN or CONSENT_NOT_GIVEN by purpose",
                    "MANDATORY_IE_INCORRECT");
            }
            const auto& ue_id = req.path_params.at("ueId");
            const auto now = consents.change(ue_id, *body);
            if (!now.has_value()) {
                return not_there();
            }
            spdlog::info("udr: the consent of {} is recorded", ue_id);
            return sbi_core::http2::Response::json(200, now->dump());
        },
        sbi_core::http2::RouteAuth::None);
}

} // namespace udr::oam
