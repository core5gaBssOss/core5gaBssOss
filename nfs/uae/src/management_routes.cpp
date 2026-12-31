#include "management_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "TS29257_UAE_C2OperationModeManagement.hpp"
#include "TS29257_UAE_ChangeUSSManagement.hpp"
#include "TS29257_UAE_DAASupport.hpp"
#include "TS29257_UAE_FlightPathMonitoring.hpp"
#include "TS29257_UAE_NTZManagement.hpp"

namespace uae {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using Api = Management::Api;

Response refused(const Management::Wrong& wrong, const std::string& inside = "") {
    return problem_response(
        400,
        "Bad Request",
        wrong.why,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(inside + wrong.where), wrong.why)});
}
Response not_there() {
    return problem_response(404, "Not Found", "no such resource", std::nullopt);
}
Response empty() {
    Response out;
    out.status = 204;
    return out;
}
Response answer_of(Management::Told told) {
    switch (told) {
        case Management::Told::Yes:
            return empty();
        case Management::Told::NoPolicy:
            return problem_response(
                403, "Forbidden", "the caller has no policy here that allows this", std::nullopt);
        default:
            return problem_response(503,
                                    "Service Unavailable",
                                    "a drone was not reached or did not agree",
                                    std::nullopt);
    }
}

// A set of policies: how its YAML names things.
struct Set {
    Api api;
    std::string root;    // with the resource
    std::string wrapper; // in the request and the answer that create one
    int created;
    std::set<std::string> changeable; // the members of its Patch type
};

template <typename Policy, typename Wanted, typename Patch>
void serve(const ManagementRoutes& routes, Management& management, const Set& set) {
    const auto name = set.root.substr(0, set.root.rfind('/'));
    const auto one = set.root + "/{id}";
    auto& resources = management.resources(set.api);

    routes.add("GET", set.root, name, [&resources](const Request&) {
        json out = json::array();
        for (const auto& [id, kept] : resources.all()) {
            out.push_back(kept.at("policy"));
        }
        return Response::json(200, out.dump());
    });
    routes.add("POST", set.root, name, [&management, routes, set](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<Wanted>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json wanted = *body;
        const auto kept = management.check(set.api, wanted.at(set.wrapper));
        if (!kept.has_value()) {
            return refused(kept.error(), "/" + set.wrapper);
        }
        const auto id = management.create(set.api, *kept, req.token_sub);
        if (!id.has_value()) {
            return problem_response(
                500, "Internal Server Error", "too many policies", "INSUFFICIENT_RESOURCES");
        }
        routes.follow();
        json out{{set.wrapper, wanted.at(set.wrapper)}};
        if (wanted.contains("suppFeat")) {
            out["suppFeat"] = "0"; // no optional feature is there
        }
        auto resp = Response::json(set.created, out.dump());
        resp.headers.emplace("location", routes.self_base + set.root + "/" + *id);
        return resp;
    });
    routes.add("GET", one, name, [&resources](const Request& req) {
        const auto kept = resources.get(req.path_params.at("id"));
        return kept.has_value() ? Response::json(200, kept->at("policy").dump()) : not_there();
    });
    const auto change = [&management, routes, set](const std::string& id, const json& wanted) {
        const auto kept = management.check(set.api, wanted);
        if (!kept.has_value()) {
            return refused(kept.error());
        }
        if (!management.replace(set.api, id, *kept)) {
            return not_there();
        }
        routes.follow();
        return Response::json(200, wanted.dump());
    };
    routes.add("PUT", one, name, [&resources, change](const Request& req) {
        const auto& id = req.path_params.at("id");
        if (!resources.get(id).has_value()) {
            return not_there();
        }
        Response no;
        const auto body = sbi_core::http2::parse_json_body<Policy>(req, no);
        return body.has_value() ? change(id, json(*body)) : no;
    });
    routes.add("PATCH", one, name, [&resources, change, set](const Request& req) {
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
            it = set.changeable.contains(it.key()) ? std::next(it) : patch.erase(it);
        }
        if constexpr (std::is_same_v<Patch, sbi_gen::FlightPathMonConfigPatch>) {
            for (const char* link : {"paramsUuPc5", "paramsPc5"}) {
                // C2LinkQualityThrlds in the YAML's Patch, but QoSThresholds in what it changes.
                if (patch.contains(link) && patch.at(link).is_object() &&
                    patch.at(link).contains("qosParams") &&
                    !patch.at(link).at("qosParams").is_null()) {
                    return refused({.where = std::string("/") + link + "/qosParams",
                                    .why = "the QoS thresholds are changed with PUT"});
                }
            }
        }
        auto wanted = kept->at("policy");
        wanted.merge_patch(patch);
        try {
            return change(id, json(wanted.template get<Policy>()));
        } catch (const json::exception& e) {
            return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
        }
    });
    routes.add("DELETE", one, name, [&management, routes, set](const Request& req) {
        if (!management.remove(set.api, req.path_params.at("id"))) {
            return not_there();
        }
        routes.follow();
        return empty();
    });
}

} // namespace

void add_routes(const ManagementRoutes& routes, Management& management) {
    // 200 for a new policy, not 201, in the YAML of these two, against the text of 5.4 and 5.5.
    serve<sbi_gen::USSChangePolicy, sbi_gen::USSChangePolReq, sbi_gen::USSChangePolicyPatch>(
        routes,
        management,
        {.api = Api::Uss,
         .root = "/uae-ucm/v1/policies",
         .wrapper = "ussChangePol",
         .created = 200,
         .changeable = {"notifUri", "uasRegArea", "uasAllowedRoute", "multiUssPol"}});
    serve<sbi_gen::DAAPolicy, sbi_gen::DAAPolReq, sbi_gen::DAAPolicyPatch>(
        routes,
        management,
        {.api = Api::Daa,
         .root = "/uae-daa/v1/policies",
         .wrapper = "daaPol",
         .created = 200,
         .changeable = {"targetUasIds", "ldgsArea", "notifUri", "daaAppPol"}});
    serve<sbi_gen::FlightPathMonConfig,
          sbi_gen::FlightPathMonConfigReq,
          sbi_gen::FlightPathMonConfigPatch>(
        routes,
        management,
        {.api = Api::FlightPath,
         .root = "/uae-fpm/v1/configurations",
         .wrapper = "monConfig",
         .created = 201,
         .changeable = {"notifUri", "paramsUuPc5", "paramsPc5"}});
    // The callbacks of its YAML name "/monConfig/notifUri", a member that NTZConfigReq does not
    // have; TS 29.257 5.9.2.3 has the notifUri of the configuration, which is used.
    serve<sbi_gen::NTZConfig, sbi_gen::NTZConfigReq, sbi_gen::NTZConfigPatch>(
        routes,
        management,
        {.api = Api::Ntz,
         .root = "/uae-ntz/v1/configurations",
         .wrapper = "ntzConfig",
         .created = 201,
         .changeable = {"ntzPolicies", "notifUri"}});

    routes.add("POST",
               "/uae-c2opmode-mngt/v1/initiate",
               "/uae-c2opmode-mngt/v1",
               [&management, routes](const Request& req) {
                   Response no;
                   const auto body =
                       sbi_core::http2::parse_json_body<sbi_gen::ConfigureData>(req, no);
                   if (!body.has_value()) {
                       return no;
                   }
                   const json data = *body;
                   for (const char* key :
                        {"c2ServiceArea", "c2DirectAvailRepReqs"}) { // no element for them
                       if (data.contains(key)) {
                           return refused({.where = std::string("/") + key,
                                           .why = "a drone cannot be told of this"});
                       }
                   }
                   if (data.contains("dualNetAssistC2Info") && data.contains("dualUTMNavC2Info")) {
                       return refused({.where = "/dualUTMNavC2Info",
                                       .why = "a drone can be told of one of the two"});
                   }
                   const auto gpsis = management.members(data.at("uasId"), "/uasId");
                   if (!gpsis.has_value()) {
                       return refused(gpsis.error());
                   }
                   json out{{"c2OpConfirmed", management.initiate_c2(data, *gpsis)}};
                   if (data.contains("suppFeat")) {
                       out["suppFeat"] = "0";
                   }
                   routes.follow();
                   return Response::json(200, out.dump());
               });
    routes.add(
        "POST", "/uae-ucm/v1/request-usschange", "/uae-ucm/v1", [&management](const Request& req) {
            Response no;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::USSChangeReq>(req, no);
            if (!body.has_value()) {
                return no;
            }
            const json wanted = *body;
            const auto gpsis = management.members(wanted.at("uasId"), "/uasId");
            return gpsis.has_value()
                       ? answer_of(management.change_uss(wanted, *gpsis, req.token_sub))
                       : refused(gpsis.error());
        });
    routes.add(
        "POST", "/uae-daa/v1/inform-events", "/uae-daa/v1", [&management](const Request& req) {
            Response no;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::InformDAAEventsReq>(req, no);
            if (!body.has_value()) {
                return no;
            }
            const json wanted = *body;
            if (wanted.at("daaEventsInfo").empty()) {
                return refused({.where = "/daaEventsInfo", .why = "at least one is needed"});
            }
            const auto gpsis = management.members(wanted.at("uasId"), "/uasId");
            return gpsis.has_value() ? answer_of(management.inform_daa(
                                           wanted.at("daaEventsInfo"), *gpsis, req.token_sub))
                                     : refused(gpsis.error());
        });
}

} // namespace uae
