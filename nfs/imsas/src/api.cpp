#include "api.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"

#include "TS29175_Nimsas_ImsEE.hpp"
#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // MediaInstructionData (TS29175_Nimsas_MediaControl.yaml)

namespace imsas {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;
using Body = sbi_gen::ImsEventsSubscription;

http2::Response refused(const Refusal& r) {
    static const std::map<int, std::string> kTitles{{400, "Bad Request"},
                                                    {403, "Forbidden"},
                                                    {404, "Not Found"},
                                                    {500, "Internal Server Error"},
                                                    {501, "Not Implemented"}};
    std::vector<sbi_core::InvalidParam> params;
    if (!r.pointer.empty()) {
        params.push_back(sbi_core::invalid_body_ie(json::json_pointer(r.pointer), r.detail));
    }
    return http2::problem_response(r.status,
                                   kTitles.at(r.status),
                                   r.detail,
                                   r.cause.empty() ? std::nullopt : std::optional(r.cause),
                                   params);
}

http2::Response not_found() {
    return refused({.status = 404,
                    .cause = "SUBSCRIPTION_NOT_FOUND",
                    .detail = "no such subscription",
                    .pointer = {}});
}

// ImsEventsSubscriptionCreated: of a creation and of every change.
http2::Response answer(int status, const Events::Accepted& made) {
    json body{{"imsEventsSubscription", made.subscription}};
    if (!made.reports.empty()) {
        body["eventReports"] = made.reports;
    }
    return http2::Response::json(status, body.dump());
}

} // namespace

void add_event_routes(http2::Server& server, Events& events, const std::string& self_base) {
    const std::string collection = "/nimsas-ee/v1/subscriptions";
    const auto one = collection + "/{subscriptionId}";
    server.add_route(
        "POST", collection, [&events, base = self_base + collection](const http2::Request& req) {
            http2::Response err;
            const auto body = http2::parse_json_body<Body>(req, err);
            if (!body) {
                return err;
            }
            const auto made = events.create(req.token_sub, json(*body));
            if (!made) {
                return refused(made.error());
            }
            auto resp = answer(201, *made);
            resp.headers.emplace("location", base + "/" + made->id);
            return resp;
        });
    server.add_route("GET", one, [&events](const http2::Request& req) {
        const auto body = events.get(req.path_params.at("subscriptionId"));
        return body ? http2::Response::json(200, body->dump()) : not_found();
    });
    server.add_route("PUT", one, [&events](const http2::Request& req) {
        http2::Response err;
        const auto body = http2::parse_json_body<Body>(req, err);
        if (!body) {
            return err;
        }
        const auto made = events.replace(req.path_params.at("subscriptionId"), json(*body));
        return made ? answer(200, *made) : refused(made.error());
    });
    server.add_route("PATCH", one, [&events](const http2::Request& req) {
        const auto& id = req.path_params.at("subscriptionId");
        const auto now = events.get(id);
        if (!now) {
            return not_found();
        }
        const auto patched = http2::apply_json_patch_body(req, *now);
        if (!patched) {
            return patched.error();
        }
        json body;
        try {
            body = patched->get<Body>();
        } catch (const json::exception& e) {
            return http2::problem_response(
                400,
                "Bad Request",
                std::string("the patched subscription is not an ImsEventsSubscription: ") +
                    e.what(),
                http2::dto_error_cause(e));
        }
        const auto made = events.replace(id, std::move(body));
        return made ? answer(200, *made) : refused(made.error());
    });
    server.add_route("DELETE", one, [&events](const http2::Request& req) {
        if (!events.remove(req.path_params.at("subscriptionId"))) {
            return not_found();
        }
        http2::Response r;
        r.status = 204;
        return r;
    });
}

// TS 29.175 5.3.2.2.2. Nothing goes back in the answer, so it is a 204.
void add_control_routes(http2::Server& server, Control& control) {
    server.add_route("POST",
                     "/nimsas-mc/v1/call-sessions/{sessionId}/media-instruction",
                     [&control](const http2::Request& req) {
                         http2::Response err;
                         const auto body =
                             http2::parse_json_body<sbi_gen::MediaInstructionData>(req, err);
                         if (!body) {
                             return err;
                         }
                         const auto no =
                             control.instruct(req.path_params.at("sessionId"), json(*body));
                         if (no) {
                             return refused(*no);
                         }
                         http2::Response r;
                         r.status = 204;
                         return r;
                     });
}

} // namespace imsas
