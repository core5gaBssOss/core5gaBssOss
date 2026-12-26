#include "gba_api.hpp"

#include "sbi_core/impi.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <utility>

#include "TS29562_Nhss_gbaSDM.hpp"
#include "TS29562_Nhss_gbaUEAU.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/milenage.hpp"
#include "av.hpp"

namespace hss {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kUeau = "/nhss-gba-ueau/v1";
constexpr const char* kSdm = "/nhss-gba-sdm/v1";

http2::Response user_not_found(const std::string& ue_id) {
    return http2::problem_response(404, "Not Found", "no such user: " + ue_id, "USER_NOT_FOUND");
}

http2::Response ie_incorrect(const char* pointer, const std::string& reason) {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + (": " + reason),
        "OPTIONAL_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

http2::Response generate_auth_data(GbaApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body =
        http2::parse_json_body<sbi_gen::AuthenticationInfoRequest_Nhss_gbaUEAU>(req, err);
    if (!body) {
        return err;
    }
    using Scheme = sbi_gen::AuthenticationScheme;
    if (body->authenticationScheme &&
        body->authenticationScheme->value != Scheme::DIGEST_AKAV1_MD5) {
        return http2::problem_response(
            501, "Not Implemented", "only DIGEST_AKAV1_MD5 is supported", std::nullopt);
    }
    const auto& ue_id = req.path_params.at("ueId");
    const auto user = gba_user(api, ue_id);
    if (!user) {
        return user_not_found(ue_id);
    }
    if (body->resynchronizationInfo) {
        const auto rand = aka_crypto::from_hex<16>(body->resynchronizationInfo->rand);
        const auto auts = aka_crypto::from_hex<14>(body->resynchronizationInfo->auts);
        if (!rand) {
            return ie_incorrect("/resynchronizationInfo/rand", "not 32 hex digits");
        }
        if (!auts) {
            return ie_incorrect("/resynchronizationInfo/auts", "not 28 hex digits");
        }
        if (!api.subscribers.resynchronise(user->imsi, *rand, *auts).value_or(false)) {
            return http2::problem_response(
                403, "Forbidden", "the auts is not one of this user", "OPERATION_NOT_ALLOWED");
        }
    }
    const auto material = api.subscribers.next_av_material(user->imsi);
    if (!material) {
        return user_not_found(ue_id);
    }
    json out{{"3gAkaAv", generate_ims_aka_av(*material, aka_crypto::generate_rand())}};
    if (!user->impi.empty()) {
        out["impi"] = user->impi;
    }
    return http2::Response::json(200, out.dump());
}

http2::Response subscriber_data(GbaApi& api, const http2::Request& req) {
    const auto& ue_id = req.path_params.at("ueId");
    const auto user = gba_user(api, ue_id);
    if (!user) {
        return user_not_found(ue_id);
    }
    json out = json::object();
    if (const auto guss = api.subscribers.gba_of(user->imsi); guss && !guss->guss.is_null()) {
        out["guss"] = guss->guss;
    }
    return http2::Response::json(200, out.dump());
}

// The one resource there is to monitor: the subscriber data of this user.
std::optional<http2::Response> check_monitored(const json& subscription, const std::string& ue_id) {
    for (const auto& item : subscription.at("monitoredResourceUris")) {
        const auto uri = item.get<std::string>();
        if (!uri.ends_with("/" + ue_id + "/subscriber-data") &&
            !uri.ends_with("/" + sbi_core::uri::encode_path_segment(ue_id) + "/subscriber-data")) {
            return http2::problem_response(
                501, "Not Implemented", uri + " is not monitored here", "UNSUPPORTED_RESOURCE_URI");
        }
    }
    return std::nullopt;
}

http2::Response subscribe(GbaApi& api, const http2::Request& req) {
    http2::Response err;
    const auto body = http2::parse_json_body<sbi_gen::GbaSdmSubscription>(req, err);
    if (!body) {
        return err;
    }
    const auto& ue_id = req.path_params.at("ueId");
    if (!gba_user(api, ue_id)) {
        return user_not_found(ue_id);
    }
    const json data = *body;
    if (auto bad = check_monitored(data, ue_id)) {
        return *bad;
    }
    const auto id = api.subscriptions.create(req.token_sub, {ue_id, data});
    if (!id) {
        return http2::problem_response(500,
                                       "Internal Server Error",
                                       "Nhss_gbaSDM subscriptions: the store limit is reached",
                                       "INSUFFICIENT_RESOURCES");
    }
    auto resp = http2::Response::json(201, data.dump());
    resp.headers.emplace("location",
                         api.self_base + kSdm + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                             "/subscriptions/" + *id);
    return resp;
}

http2::Response no_subscription() {
    return http2::problem_response(404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
}

http2::Response modify_subscription(GbaApi& api, const http2::Request& req) {
    const auto& ue_id = req.path_params.at("ueId");
    const auto& id = req.path_params.at("subscriptionId");
    const auto current = api.subscriptions.get(ue_id, id);
    if (!current) {
        return no_subscription();
    }
    auto patched = http2::apply_json_patch_body(req, current->data);
    if (!patched) {
        return patched.error();
    }
    try {
        static_cast<void>(patched->get<sbi_gen::GbaSdmSubscription>());
    } catch (const json::exception& e) {
        return http2::problem_response(
            400,
            "Bad Request",
            std::string("the patched subscription is not a GbaSdmSubscription: ") + e.what(),
            http2::dto_error_cause(e));
    }
    if (auto bad = check_monitored(*patched, ue_id)) {
        return *bad;
    }
    api.subscriptions.replace(ue_id, id, std::move(*patched));
    http2::Response resp;
    resp.status = 204;
    return resp;
}

} // namespace

std::optional<GbaUser> gba_user(const GbaApi& api, const std::string& ue_id) {
    const auto known = [&](const std::string& imsi, std::string impi) -> std::optional<GbaUser> {
        const auto own = api.subscribers.gba_of(imsi);
        if (!own) {
            return std::nullopt;
        }
        return GbaUser{imsi, impi.empty() ? own->impi : std::move(impi)};
    };
    if (ue_id.starts_with("imsi-")) {
        return known(ue_id.substr(5), "");
    }
    if (ue_id.starts_with("msisdn-")) {
        const auto imsi = api.subscribers.imsi_of_msisdn(ue_id.substr(7));
        return imsi ? known(*imsi, "") : std::nullopt;
    }
    const auto id =
        ue_id.starts_with("impi-") || ue_id.starts_with("impu-") ? ue_id.substr(5) : ue_id;
    if (!ue_id.starts_with("impu-")) {
        if (const auto imsi = api.subscribers.imsi_of_impi(id)) {
            return known(*imsi, id);
        }
    }
    if (const auto view = api.ims.view(ue_id)) {
        // An IMPI has its own IMSI; for a public identity it is that of the first private one.
        const auto& impis = view->subscription.impis;
        const auto& in_set = view->subscription.sets.at(view->set).impis;
        const auto exact = std::ranges::find_if(impis, [&](const auto& p) { return p.impi == id; });
        const auto it =
            exact != impis.end() ? exact : std::ranges::find_if(impis, [&](const auto& p) {
                return in_set.contains(p.impi);
            });
        return it == impis.end() || it->imsi.empty() ? std::nullopt : known(it->imsi, it->impi);
    }
    if (!ue_id.starts_with("impu-")) {
        if (const auto imsi = sbi_core::impi::imsi_of(id)) {
            return known(*imsi, id);
        }
    }
    return std::nullopt;
}

void add_gba_routes(http2::Server& server, GbaApi& api) {
    server.add_route("POST",
                     std::string(kUeau) + "/{ueId}/security-information/generate-auth-data",
                     [&api](const http2::Request& req) { return generate_auth_data(api, req); });
    server.add_route("GET",
                     std::string(kSdm) + "/{ueId}/subscriber-data",
                     [&api](const http2::Request& req) { return subscriber_data(api, req); });
    const auto subs = std::string(kSdm) + "/{ueId}/subscriptions";
    server.add_route(
        "POST", subs, [&api](const http2::Request& req) { return subscribe(api, req); });
    server.add_route("PATCH", subs + "/{subscriptionId}", [&api](const http2::Request& req) {
        return modify_subscription(api, req);
    });
    server.add_route("DELETE", subs + "/{subscriptionId}", [&api](const http2::Request& req) {
        if (!api.subscriptions.remove(req.path_params.at("ueId"),
                                      req.path_params.at("subscriptionId"))) {
            return no_subscription();
        }
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
}

} // namespace hss
