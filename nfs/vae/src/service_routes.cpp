#include "service_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <type_traits>
#include <utility>

#include "TS29486_VAE_ApplicationRequirement.hpp"
#include "TS29486_VAE_DynamicGroup.hpp"
#include "TS29486_VAE_MessageDelivery.hpp"
#include "TS29486_VAE_PC5ProvisioningRequirement.hpp"
#include "TS29486_VAE_ServiceAndQoSControlInfo.hpp"
#include "TS29486_VAE_SessionOrientedService.hpp"
#include "TS29486_VAE_V2PApplicationRequirement.hpp"
#include "TS29486_VAE_V2VConfigRequirement.hpp"

namespace vae {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using Api = Services::Api;

Response refused(const Services::Wrong& wrong) {
    if (wrong.status == 400) {
        return problem_response(
            400,
            "Bad Request",
            wrong.why,
            "MANDATORY_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer(wrong.where), wrong.why)});
    }
    return problem_response(
        wrong.status, wrong.status == 403 ? "Forbidden" : "Not Found", wrong.why, std::nullopt);
}
Response not_there() {
    return problem_response(404, "Not Found", "no such resource", std::nullopt);
}
Response empty() {
    Response out;
    out.status = 204;
    return out;
}
Response too_many() {
    return problem_response(
        500, "Internal Server Error", "too many resources", "INSUFFICIENT_RESOURCES");
}
json seen(json data) { // no optional feature is there
    if (data.contains("suppFeat")) {
        data["suppFeat"] = "0";
    }
    return data;
}

struct None {}; // no such method in the YAML

template <typename Data, typename Put = Data, typename Patch = None>
void serve(const ServiceRoutes& routes,
           Services& services,
           Api api,
           const std::string& root, // with the resource
           const std::set<std::string>& changeable = {}) {
    const auto name = root.substr(0, root.rfind('/'));
    const auto one = root + "/{id}";
    auto& resources = services.resources(api);

    routes.add("POST", root, name, [&services, routes, api, root](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<Data>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json data = seen(*body);
        if (const auto right = services.check(api, data); !right.has_value()) {
            return refused(right.error());
        }
        const auto id = services.create(api, data);
        if (!id.has_value()) {
            return too_many();
        }
        auto resp = Response::json(201, data.dump());
        resp.headers.emplace("location", routes.self_base + root + "/" + *id);
        return resp;
    });
    routes.add("GET", one, name, [&resources](const Request& req) {
        const auto kept = resources.get(req.path_params.at("id"));
        return kept.has_value() ? Response::json(200, kept->at("data").dump()) : not_there();
    });
    const auto change = [&services, api](const std::string& id, const json& data) {
        if (const auto right = services.check(api, data); !right.has_value()) {
            return refused(right.error());
        }
        const auto done = services.replace(api, id, data);
        if (!done.has_value()) {
            return refused(done.error());
        }
        return *done ? Response::json(200, data.dump()) : not_there();
    };
    if constexpr (!std::is_same_v<Put, None>) {
        routes.add("PUT", one, name, [&resources, change](const Request& req) {
            const auto& id = req.path_params.at("id");
            if (!resources.get(id).has_value()) {
                return not_there();
            }
            Response no;
            const auto body = sbi_core::http2::parse_json_body<Data>(req, no);
            return body.has_value() ? change(id, seen(*body)) : no;
        });
    }
    if constexpr (!std::is_same_v<Patch, None>) {
        routes.add("PATCH", one, name, [&resources, change, changeable](const Request& req) {
            const auto type = req.headers.find("content-type");
            if (type == req.headers.end() ||
                !type->second.starts_with("application/merge-patch+json")) {
                auto resp = problem_response(415,
                                             "Unsupported Media Type",
                                             "PATCH needs application/merge-patch+json",
                                             std::nullopt);
                resp.headers.emplace("accept-patch", "application/merge-patch+json");
                return resp;
            }
            const auto& id = req.path_params.at("id");
            const auto kept = resources.get(id);
            if (!kept.has_value()) {
                return not_there();
            }
            Response no;
            if (!sbi_core::http2::parse_json_body<Patch>(req, no).has_value()) {
                return no;
            }
            // The body itself is merged, for a null in it takes a member away (RFC 7396).
            auto patch = json::parse(req.body);
            for (auto it = patch.begin(); it != patch.end();) {
                it = changeable.contains(it.key()) ? std::next(it) : patch.erase(it);
            }
            auto data = kept->at("data");
            if (patch.contains("subscTarget")) { // one of three, not a mixture of two
                data.erase("subscTarget");
            }
            data.merge_patch(patch);
            try {
                return change(id, json(data.template get<Data>()));
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
        });
    }
    routes.add("DELETE", one, name, [&services, api](const Request& req) {
        switch (services.remove(api, req.path_params.at("id"))) {
            case Services::Removed::Yes:
                return empty();
            case Services::Removed::NotThere:
                return not_there();
            default:
                return problem_response(503,
                                        "Service Unavailable",
                                        "the vehicle has not ended the session",
                                        std::nullopt);
        }
    });
}

} // namespace

void add_routes(const ServiceRoutes& routes, Services& services) {
    const std::string messages = "/vae-message-delivery/v1/subscriptions";
    serve<sbi_gen::MessageDeliverySubscriptionData,
          sbi_gen::MessageDeliverySubscriptionData,
          sbi_gen::MsgDelSubscDataPatch>(
        routes, services, Api::Messages, messages, {"geoId", "notifUri"});
    serve<sbi_gen::GroupConfigurationData, None>(
        routes, services, Api::Groups, "/vae-dynamic-group/v1/group-configurations");
    serve<sbi_gen::SessionOrientedData>( // the capital letter is in the YAML
        routes,
        services,
        Api::Sessions,
        "/vae-session-Oriented-service/v1/subscriptions");
    serve<sbi_gen::V2vConfigurationData>(
        routes, services, Api::V2v, "/vae-v2v-config-req/v1/configurations");
    serve<sbi_gen::ProvisioningRequirement>(
        routes, services, Api::Pc5, "/vae-pc5-prov-req/v1/subscriptions");
    serve<sbi_gen::V2pAppReqData, sbi_gen::V2pAppReqData, sbi_gen::V2pAppReqDataPatch>(
        routes,
        services,
        Api::V2p,
        "/vae-v2P-app-req/v1/provisionings",
        {"v2pQosReqs", "trafficPattern", "paramOverPc5"});
    serve<sbi_gen::ApplicationRequirementData, None>(
        routes, services, Api::Requirements, "/vae-app-req/v1/application-requirements");
    serve<sbi_gen::ServAdaptQoSCtrlSubsc,
          sbi_gen::ServAdaptQoSCtrlSubsc,
          sbi_gen::ServAdaptQoSCtrlSubscPatch>(
        routes, services, Api::Control, "/vae-sqci/v1/subscriptions", {"subscTarget", "notifUri"});

    // The messages to vehicles of one subscription.
    const std::string api = "/vae-message-delivery/v1";
    const auto all = messages + "/{subscriptionId}/message-deliveries";
    const auto one = all + "/{dlDeliveryId}";
    routes.add("POST", all, api, [&services, routes, messages](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::DownlinkMessageDeliveryData>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json data = seen(*body);
        const auto& subscription = req.path_params.at("subscriptionId");
        const auto made = services.deliver(subscription, data);
        if (!made.has_value()) {
            return refused(made.error());
        }
        if (!made->has_value()) {
            return too_many();
        }
        auto resp = Response::json(201, data.dump());
        resp.headers.emplace("location",
                             routes.self_base + messages + "/" + subscription +
                                 "/message-deliveries/" + **made);
        return resp;
    });
    const auto find = [&services](const Request& req) {
        auto kept = services.deliveries().get(req.path_params.at("dlDeliveryId"));
        return kept.has_value() && kept->at("subscription") == req.path_params.at("subscriptionId")
                   ? kept
                   : std::nullopt;
    };
    routes.add("GET", one, api, [find](const Request& req) {
        const auto kept = find(req);
        return kept.has_value() ? Response::json(200, kept->at("data").dump()) : not_there();
    });
    routes.add("DELETE", one, api, [&services, find](const Request& req) {
        return find(req).has_value() &&
                       services.deliveries().remove(req.path_params.at("dlDeliveryId"))
                   ? empty()
                   : not_there();
    });
}

} // namespace vae
