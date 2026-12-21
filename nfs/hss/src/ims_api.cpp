#include "ims_api.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <utility>
#include <vector>

#include "TS29503_Nudm_UEAU_grp.hpp"
#include "TS29562_Nhss_imsSDM.hpp"
#include "TS29562_Nhss_imsUECM.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/milenage.hpp"
#include "av.hpp"

namespace hss {

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kUecm = "/nhss-ims-uecm/v1";
constexpr const char* kSdm = "/nhss-ims-sdm/v1";
constexpr const char* kUeau = "/nhss-ims-ueau/v1";
constexpr const char* kStatusPath = "/ims-data/registration-status";
constexpr const char* kServerPath = "/ims-data/location-data/server-name";
// SipNumberAuthItems has no maximum in the YAML; each vector uses up one SQN.
constexpr std::int64_t kMaxAuthItems = 5;

http2::Response no_content() {
    http2::Response r;
    r.status = 204;
    return r;
}

http2::Response ok(const json& body) {
    return http2::Response::json(200, body.dump());
}

http2::Response ie_incorrect(const std::string& pointer, const std::string& reason) {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

http2::Response data_not_found(const std::string& what) {
    return http2::problem_response(404, "Not Found", what, "DATA_NOT_FOUND");
}

// `uecm`: which table of application errors applies (6.1.7.3-1, else 6.2.7.3-1 / 6.3.7.3-1).
http2::Response refusal(const ImsFailure& f, bool uecm) {
    switch (f.error) {
        case ImsError::UserNotFound:
            return http2::problem_response(404, "Not Found", f.detail, "USER_NOT_FOUND");
        case ImsError::IdentitiesDoNotMatch:
            return http2::problem_response(403, "Forbidden", f.detail, "IDENTITIES_DO_NOT_MATCH");
        case ImsError::ErrorInRegistrationType:
            return http2::problem_response(
                403, "Forbidden", f.detail, "ERROR_IN_REGISTRATION_TYPE");
        case ImsError::IdentityAlreadyRegistered: {
            // Table 6.1.3.2.3.1-3: ExtendedProblemDetails names the assigned S-CSCF.
            auto pd = json(sbi_core::make_problem_details(
                403, "Forbidden", f.detail, std::string("IDENTITY_ALREADY_REGISTERED")));
            pd["invalidParams"] =
                json::array({{{"param", "cscfServerName"}, {"reason", "not the assigned S-CSCF"}}});
            pd["scscfServerName"] = f.current_scscf;
            http2::Response r;
            r.status = 403;
            r.headers.emplace("content-type", "application/problem+json");
            r.body = pd.dump();
            return r;
        }
        case ImsError::ImpiMissing:
            return http2::problem_response(
                400,
                "Bad Request",
                f.detail,
                "MANDATORY_IE_MISSING",
                {sbi_core::invalid_body_ie(json::json_pointer("/impi"))});
        case ImsError::DataNotFound:
            // Table 6.1.7.3-1 defines no cause for missing restoration information.
            return http2::problem_response(404,
                                           "Not Found",
                                           f.detail,
                                           uecm ? std::nullopt
                                                : std::optional<std::string>("DATA_NOT_FOUND"));
        case ImsError::NotAuthorized:
            break;
    }
    return http2::problem_response(403, "Forbidden", f.detail, std::nullopt);
}

const json& profile_of(const ImsView& v) {
    return v.subscription.sets[v.set].profile;
}

// The monitored resource's path under {imsUeId}, when it is one of this API's for this UE.
std::optional<std::string> monitored_path(const std::string& uri, const std::string& ue_id) {
    for (const auto& id : {ue_id, sbi_core::uri::encode_path_segment(ue_id)}) {
        const auto prefix = std::string(kSdm) + "/" + id + "/";
        if (const auto at = uri.find(prefix); at != std::string::npos) {
            return uri.substr(at + prefix.size() - 1);
        }
    }
    return std::nullopt;
}

bool monitorable(const std::string& path) {
    return path == kStatusPath || path == kServerPath || path == "/ims-data/profile-data" ||
           path.starts_with("/ims-data/profile-data/");
}

bool expired(const json& subscription) {
    const auto at = subscription.value("expires", std::string{});
    const auto t = at.empty() ? std::nullopt : sbi_core::parse_rfc3339(at);
    return t && *t <= std::chrono::system_clock::now();
}

// Tells the subscribers of every changed identity its new status and server.
void notify_changes(ImsApi& api, const std::vector<std::string>& impus) {
    for (const auto& impu : impus) {
        const auto ue_id = "impu-" + impu;
        const auto v = api.ims.view(ue_id);
        if (!v) {
            continue;
        }
        for (const auto& [id, data] : api.subscriptions.of_ue(ue_id)) {
            if (expired(data)) {
                continue;
            }
            json items = json::array();
            for (const auto& uri : data.at("monitoredResourceUris")) {
                const auto path = monitored_path(uri.get<std::string>(), ue_id);
                json change;
                if (path == kStatusPath) {
                    change = {{"op", "REPLACE"},
                              {"path", "/imsUserStatus"},
                              {"newValue", to_string(v->state)}};
                } else if (path == kServerPath) {
                    change = v->scscf_name.empty() ? json{{"op", "REMOVE"}, {"path", "/scscfName"}}
                                                   : json{{"op", "REPLACE"},
                                                          {"path", "/scscfName"},
                                                          {"newValue", v->scscf_name}};
                } else {
                    continue;
                }
                items.push_back({{"resourceId", uri}, {"changes", json::array({change})}});
            }
            if (!items.empty()) {
                api.notifier.post(data.at("callbackReference").get<std::string>(),
                                  {{"notifyItems", items}, {"subscriptionId", id}});
            }
        }
    }
}

// ---- Nhss_imsUEContextManagement ----------------------------------------------------------------

http2::Response authorize(ImsApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::AuthorizationRequest>(req, err);
    if (!body) {
        return err;
    }
    const auto& type = body->authorizationType.value;
    if (type != sbi_gen::AuthorizationType::REGISTRATION &&
        type != sbi_gen::AuthorizationType::DEREGISTRATION) {
        return ie_incorrect("/authorizationType", "not REGISTRATION or DEREGISTRATION");
    }
    const auto a = api.ims.authorize(req.path_params.at("impu"),
                                     body->impi,
                                     type == sbi_gen::AuthorizationType::DEREGISTRATION,
                                     body->visitedNetworkIdentifier,
                                     body->emergencyIndicator.value_or(false));
    if (!a) {
        return refusal(a.error(), true);
    }
    // AuthorizationResponse: oneOf cscfServerName / scscfSelectionAssistanceInfo.
    using R = sbi_gen::AuthorizationResult_Nhss_imsUECM;
    return a->subsequent ? ok({{"authorizationResult", R::SUBSEQUENT_REGISTRATION},
                               {"cscfServerName", a->scscf_name}})
                         : ok({{"authorizationResult", R::FIRST_REGISTRATION},
                               {"scscfSelectionAssistanceInfo", a->scscf_selection}});
}

http2::Response put_registration(ImsApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::ScscfRegistration>(req, err);
    if (!body) {
        return err;
    }
    const auto& ue_id = req.path_params.at("imsUeId");
    auto out = api.ims.put_registration(ue_id, json(*body));
    if (!out) {
        return refusal(out.error(), true);
    }
    for (const auto& n : out->notices) {
        api.notifier.post(
            n.callback_uri,
            {{"deregReason", {{"reasonCode", n.reason_code}, {"reasonText", n.reason_text}}},
             {"impi", n.impi}});
    }
    notify_changes(api, out->changed);
    if (out->registration.is_null()) {
        return no_content();
    }
    auto& reg = out->registration;
    reg.erase("supportedFeatures"); // no optional feature of Table 6.1.8-1 exists to agree on
    if (const auto v = api.ims.view(ue_id)) {
        // "which are in the Implicit Registration Set", the barred ones left out; the associated
        // IMPIs only when there are several.
        json impus = json::array();
        for (const auto& p : v->subscription.sets[v->set].impus) {
            if (!p.barred) {
                impus.push_back(p.impu);
            }
        }
        if (!impus.empty()) {
            reg["irsImpus"] = impus;
        }
        if (v->subscription.impis.size() > 1) {
            json impis = json::array();
            for (const auto& p : v->subscription.impis) {
                impis.push_back(p.impi);
            }
            reg["associatedImpis"] = impis;
        }
    }
    if (!out->created) {
        return ok(reg);
    }
    auto resp = http2::Response::json(201, reg.dump());
    resp.headers.emplace("location",
                         api.self_base + kUecm + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                             "/scscf-registration");
    return resp;
}

http2::Response put_restoration(ImsApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::ScscfRestorationInfoRequest>(req, err);
    if (!body) {
        return err;
    }
    if (!body->scscfRestorationInfoRequest) {
        return ie_incorrect("/scscfRestorationInfoRequest", "missing");
    }
    const auto& ue_id = req.path_params.at("imsUeId");
    const json info = *body->scscfRestorationInfoRequest;
    const auto created = api.ims.put_restoration(ue_id, info);
    if (!created) {
        return refusal(created.error(), true);
    }
    if (!*created) {
        return no_content();
    }
    auto resp = http2::Response::json(
        201, json{{"scscfRestorationInfoResponse", json::array({info})}}.dump());
    resp.headers.emplace("location",
                         api.self_base + kUecm + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                             "/scscf-registration/scscf-restoration-info");
    return resp;
}

// ---- Nhss_imsUEAuthentication
// --------------------------------------------------------------------

http2::Response generate_sip_auth_data(ImsApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::SipAuthenticationInfoRequest>(req, err);
    if (!body) {
        return err;
    }
    if (body->sipAuthenticationScheme.value != sbi_gen::SipAuthenticationScheme::DIGEST_AKAV1_MD5) {
        return http2::problem_response(501,
                                       "Not Implemented",
                                       "only DIGEST-AKAV1-MD5 (IMS AKA) is supported",
                                       "UNSUPPORTED_SIP_AUTHENTICATION_SCHEME");
    }
    const std::int64_t items = body->sipNumberAuthItems.value_or(1);
    if (items < 1) {
        return ie_incorrect("/sipNumberAuthItems", "less than 1");
    }
    std::optional<aka_crypto::Key128> rand;
    std::optional<aka_crypto::Auts> auts;
    if (body->resynchronizationInfo) {
        rand = aka_crypto::from_hex<16>(body->resynchronizationInfo->rand);
        auts = aka_crypto::from_hex<14>(body->resynchronizationInfo->auts);
        if (!rand) {
            return ie_incorrect("/resynchronizationInfo/rand", "not 32 hex digits");
        }
        if (!auts) {
            return ie_incorrect("/resynchronizationInfo/auts", "not 28 hex digits");
        }
    }
    const auto& impi = req.path_params.at("impi");
    const auto imsi = api.ims.begin_authentication(impi, body->cscfServerName, auts.has_value());
    if (!imsi) {
        return imsi.error().error == ImsError::UserNotFound
                   ? refusal(imsi.error(), false)
                   : http2::problem_response(
                         403, "Forbidden", imsi.error().detail, "AUTHENTICATION_REJECTED");
    }
    if (auts) {
        const auto verified = api.subscribers.resynchronise(*imsi, *rand, *auts);
        if (!verified || !*verified) {
            return http2::problem_response(403,
                                           "Forbidden",
                                           "resynchronizationInfo.auts does not verify for " + impi,
                                           "AUTHENTICATION_REJECTED");
        }
    }
    json avs = json::array();
    for (std::int64_t i = 0; i < std::min(items, kMaxAuthItems); ++i) {
        const auto m = api.subscribers.next_av_material(*imsi);
        if (!m) {
            return refusal({ImsError::UserNotFound, "no key material for " + impi, {}}, false);
        }
        avs.push_back(generate_ims_aka_av(*m, aka_crypto::generate_rand()));
    }
    return ok({{"impi", impi}, {"3gAkaAvs", avs}});
}

// ---- Nhss_imsSubscriberDataManagement
// ------------------------------------------------------------

using Reader = http2::Response (*)(const ImsView&, const http2::Request&);

http2::Response read_server_name(const ImsView& v, const http2::Request&) {
    if (v.scscf_name.empty()) {
        return data_not_found("no S-CSCF is assigned");
    }
    return ok({{"scscfName", v.scscf_name}});
}

http2::Response read_status(const ImsView& v, const http2::Request&) {
    return ok({{"imsUserStatus", to_string(v.state)}});
}

http2::Response read_selection(const ImsView& v, const http2::Request&) {
    return ok(v.subscription.scscf_selection);
}

http2::Response read_capabilities(const ImsView& v, const http2::Request&) {
    const auto& s = v.subscription.scscf_selection;
    return s.contains("scscfCapabilityList")
               ? ok(s.at("scscfCapabilityList"))
               : data_not_found("no S-CSCF capabilities are configured");
}

// DataSetName of TS29562_Nhss_imsSDM.yaml: without dataset-names the whole profile is returned.
http2::Response read_profile(const ImsView& v, const http2::Request& req) {
    json profile = profile_of(v);
    const auto range = req.query_params.equal_range("dataset-names");
    if (range.first == range.second) {
        return ok(profile);
    }
    std::vector<std::string> wanted;
    for (auto it = range.first; it != range.second; ++it) {
        for (auto& name : http2::split_form_array(it->second)) {
            wanted.push_back(std::move(name));
        }
    }
    const auto want = [&](const char* name) {
        return std::ranges::find(wanted, name) != wanted.end();
    };
    if (!want("CHARGING_DATA")) {
        profile.erase("chargingInfo");
    }
    if (!want("TRACE_DATA")) {
        profile.erase("serviceLevelTraceInfo");
    }
    if (!want("PRIORITY_DATA")) {
        profile.erase("servicePriorityLevelList");
        profile.erase("servicePriorityLevel");
    }
    for (auto& sp : profile.at("imsServiceProfiles")) {
        if (!want("IFC_DATA")) {
            sp.erase("ifcs");
        }
    }
    return ok(profile);
}

// The service profile that holds the identity asked for; the first one for an IMPI.
const json& service_profile(const ImsView& v, const http2::Request& req) {
    const auto& profiles = profile_of(v).at("imsServiceProfiles");
    const auto& ue_id = req.path_params.at("imsUeId");
    for (const auto& sp : profiles) {
        for (const auto& id : sp.at("publicIdentifierList")) {
            const auto impu = id.at("publicIdentity").at("imsPublicId").get<std::string>();
            if (ue_id == impu || ue_id == "impu-" + impu) {
                return sp;
            }
        }
    }
    return profiles.at(0);
}

http2::Response read_ifcs(const ImsView& v, const http2::Request& req) {
    const auto& sp = service_profile(v, req);
    return sp.contains("ifcs") ? ok(sp.at("ifcs")) : data_not_found("no initial filter criteria");
}

http2::Response read_charging(const ImsView& v, const http2::Request&) {
    const auto& p = profile_of(v);
    return p.contains("chargingInfo") ? ok(p.at("chargingInfo"))
                                      : data_not_found("no charging information");
}

http2::Response read_priority(const ImsView& v, const http2::Request&) {
    const auto& p = profile_of(v);
    if (!p.contains("servicePriorityLevelList")) {
        return data_not_found("no service priority levels");
    }
    json out{{"servicePriorityLevelList", p.at("servicePriorityLevelList")}};
    if (p.contains("servicePriorityLevel")) {
        out["servicePriorityLevel"] = p.at("servicePriorityLevel");
    }
    return ok(out);
}

http2::Response read_trace(const ImsView& v, const http2::Request&) {
    const auto& p = profile_of(v);
    return p.contains("serviceLevelTraceInfo") ? ok(p.at("serviceLevelTraceInfo"))
                                               : data_not_found("no service level trace");
}

http2::Response read_associated(const ImsView& v, const http2::Request&) {
    json ids = json::array();
    bool has_default = false;
    for (const auto& p : v.subscription.sets[v.set].impus) {
        json id{{"imsPublicId", p.impu}, {"identityType", "DISTINCT_IMPU"}};
        // TS 29.228 6.5.1.1: the first identity that is not barred is the default one.
        if (!p.barred && !has_default) {
            id["irsIsDefault"] = true;
            has_default = true;
        }
        ids.push_back(std::move(id));
    }
    return ok(
        {{"irsState", to_string(v.state)}, {"publicIdentities", {{"publicIdentities", ids}}}});
}

// TS 29.562 5.3.2.2.2.3: the IMS Private User Identities of the set and their IMSIs (ADR-0841).
http2::Response read_private(const ImsView& v, const http2::Request&) {
    json ids = json::array();
    for (const auto& impi : v.subscription.sets[v.set].impis) {
        ids.push_back({{"privateIdentity", impi}, {"privateIdentityType", "IMPI"}});
    }
    for (const auto& p : v.subscription.impis) {
        if (v.subscription.sets[v.set].impis.contains(p.impi) && !p.imsi.empty()) {
            ids.push_back({{"privateIdentity", p.imsi}, {"privateIdentityType", "IMSI"}});
        }
    }
    return ok({{"privateIdentities", ids}});
}

std::optional<http2::Response> check_monitored(const json& subscription, const std::string& ue_id) {
    for (const auto& uri : subscription.at("monitoredResourceUris")) {
        const auto path = monitored_path(uri.get<std::string>(), ue_id);
        if (!path || !monitorable(*path)) {
            return http2::problem_response(501,
                                           "Not Implemented",
                                           uri.get<std::string>() + " is not monitored here",
                                           "UNSUPPORTED_RESOURCE_URI");
        }
    }
    return std::nullopt;
}

http2::Response subscribe(ImsApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::ImsSdmSubscription>(req, err);
    if (!body) {
        return err;
    }
    const auto& ue_id = req.path_params.at("imsUeId");
    if (const auto v = api.ims.view(ue_id); !v) {
        return refusal(v.error(), false);
    }
    const json data = *body;
    if (auto bad = check_monitored(data, ue_id)) {
        return *bad;
    }
    const auto id = api.subscriptions.create(req.token_sub, {ue_id, data});
    if (!id) {
        return http2::problem_response(500,
                                       "Internal Server Error",
                                       "Nhss_imsSDM subscriptions: the store limit is reached",
                                       "INSUFFICIENT_RESOURCES");
    }
    auto resp = http2::Response::json(201, data.dump());
    resp.headers.emplace("location",
                         api.self_base + kSdm + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                             "/subscriptions/" + *id);
    return resp;
}

http2::Response modify_subscription(ImsApi& api, const http2::Request& req) {
    const auto& ue_id = req.path_params.at("imsUeId");
    const auto& id = req.path_params.at("subscriptionId");
    const auto current = api.subscriptions.get(ue_id, id);
    if (!current) {
        return http2::problem_response(
            404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
    }
    auto patched = http2::apply_json_patch_body(req, current->data);
    if (!patched) {
        return patched.error();
    }
    try {
        static_cast<void>(patched->get<sbi_gen::ImsSdmSubscription>());
    } catch (const json::exception& e) {
        return http2::problem_response(
            400,
            "Bad Request",
            std::string("the patched subscription is not an ImsSdmSubscription: ") + e.what(),
            http2::dto_error_cause(e));
    }
    if (auto bad = check_monitored(*patched, ue_id)) {
        return *bad;
    }
    api.subscriptions.replace(ue_id, id, std::move(*patched));
    return no_content();
}

} // namespace

ImsNotifier::ImsNotifier(http2::TlsConfig tls)
    : client_(std::move(tls)), worker_([this](const std::stop_token& stop) { run(stop); }) {}

void ImsNotifier::post(std::string url, json body) {
    {
        const std::scoped_lock lock(mutex_);
        if (queue_.size() >= kMaxQueued) {
            spdlog::warn("hss: notification queue full, dropping one for {}", url);
            return;
        }
        queue_.emplace_back(std::move(url), std::move(body));
    }
    wake_.notify_one();
}

void ImsNotifier::run(const std::stop_token& stop) {
    while (true) {
        std::pair<std::string, json> next;
        {
            std::unique_lock lock(mutex_);
            if (!wake_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                return;
            }
            next = std::move(queue_.front());
            queue_.pop_front();
        }
        http2::ClientRequest req;
        req.method = "POST";
        req.url = next.first;
        req.headers.emplace("content-type", "application/json");
        req.body = next.second.dump();
        const auto resp = client_.send(req);
        if (!resp.has_value() || (resp->status != 204 && resp->status != 200)) {
            spdlog::warn("hss: notification to {} failed ({})",
                         next.first,
                         resp.has_value() ? std::to_string(resp->status) : "no answer");
        }
    }
}

void add_ims_routes(http2::Server& server, ImsApi& api) {
    const auto uecm = [&](const char* method, const std::string& path, auto handler) {
        server.add_route(method, kUecm + path, [&api, handler](const http2::Request& req) {
            return handler(api, req);
        });
    };
    const std::string registration = "/{imsUeId}/scscf-registration";
    const std::string restoration = registration + "/scscf-restoration-info";
    uecm("POST", "/{impu}/authorize", authorize);
    uecm("PUT", registration, put_registration);
    uecm("PUT", restoration, put_restoration);
    uecm("GET", restoration, [](ImsApi& a, const http2::Request& req) {
        const auto info = a.ims.restoration(req.path_params.at("imsUeId"));
        return info ? ok({{"scscfRestorationInfoResponse", *info}}) : refusal(info.error(), true);
    });
    uecm("DELETE", restoration, [](ImsApi& a, const http2::Request& req) {
        const auto done = a.ims.delete_restoration(req.path_params.at("imsUeId"));
        return done ? no_content() : refusal(done.error(), true);
    });

    server.add_route(
        "POST",
        std::string(kUeau) + "/{impi}/security-information/generate-sip-auth-data",
        [&api](const http2::Request& req) { return generate_sip_auth_data(api, req); });

    static constexpr std::array<std::pair<const char*, Reader>, 11> kReads{{
        {kStatusPath, read_status},
        {kServerPath, read_server_name},
        {"/ims-data/location-data/scscf-capabilities", read_capabilities},
        {"/ims-data/location-data/scscf-selection-assistance-info", read_selection},
        {"/ims-data/profile-data", read_profile},
        {"/ims-data/profile-data/ifcs", read_ifcs},
        {"/ims-data/profile-data/charging-info", read_charging},
        {"/ims-data/profile-data/priority-levels", read_priority},
        {"/ims-data/profile-data/service-level-trace-information", read_trace},
        {"/identities/ims-associated-identities", read_associated},
        {"/identities/private-identities", read_private},
    }};
    for (const auto& [path, reader] : kReads) {
        server.add_route("GET",
                         std::string(kSdm) + "/{imsUeId}" + path,
                         [&api, reader](const http2::Request& req) {
                             const auto v = api.ims.view(req.path_params.at("imsUeId"));
                             return v ? reader(*v, req) : refusal(v.error(), false);
                         });
    }
    const auto subs = std::string(kSdm) + "/{imsUeId}/subscriptions";
    server.add_route(
        "POST", subs, [&api](const http2::Request& req) { return subscribe(api, req); });
    server.add_route("PATCH", subs + "/{subscriptionId}", [&api](const http2::Request& req) {
        return modify_subscription(api, req);
    });
    server.add_route("DELETE", subs + "/{subscriptionId}", [&api](const http2::Request& req) {
        if (!api.subscriptions.remove(req.path_params.at("imsUeId"),
                                      req.path_params.at("subscriptionId"))) {
            return http2::problem_response(
                404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
        }
        return no_content();
    });
}

} // namespace hss
