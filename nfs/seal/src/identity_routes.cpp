#include "identity_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <utility>

#include "TS29549_SS_IdmParameterProvisioning.hpp"
#include "TS29549_SS_KMParametersProvisioning.hpp"
#include "answers.hpp"

namespace seal {

using nlohmann::json;
using sbi_core::http2::parse_json_body;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

void add_user_routes(const Route& route, const std::string& self_base, const Identities& with) {
    auto& users = with.users;
    route("POST", kOwnUsers, "set_users", [with, &users, self_base](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::VALServicesConfig>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = users.create(*with.operators(), req.token_sub, json(*body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        with.changed();
        auto resp = Response::json(201, made->content.dump());
        resp.headers.emplace("location", self_base + kOwnUsers + "/" + made->id);
        return resp;
    });
    route("GET", kOwnUsers, "own_users", [&users](const Request& req) {
        if (const auto server = query(req, "val-server-id");
            !server.empty() && server != req.token_sub) {
            return problem_response(
                403, "Forbidden", "the caller sees its own configurations", std::nullopt);
        }
        return Response::json(200, users.list(req.token_sub, query_all(req, "config-ids")).dump());
    });
    const auto one = std::string(kOwnUsers) + "/{id}";
    route("GET", one, "own_users", [&users](const Request& req) {
        const auto content = users.read(req.token_sub, req.path_params.at("id"));
        return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
    });
    const auto replaced = [with, &users](const Request& req, json content) {
        const auto now = users.replace(
            *with.operators(), req.token_sub, req.path_params.at("id"), std::move(content));
        if (!now.has_value()) {
            return refuse(now.error());
        }
        with.changed();
        return Response::json(200, now->dump());
    };
    route("PUT", one, "change_users", [replaced](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::VALServicesConfig>(req, no);
        return body.has_value() ? replaced(req, json(*body)) : no;
    });
    route("PATCH", one, "change_users", [replaced, &users](const Request& req) {
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
        }
        Response no;
        const auto body = parse_json_body<sbi_gen::VALServicesConfigPatch>(req, no);
        if (!body.has_value()) {
            return no;
        }
        auto content = users.read(req.token_sub, req.path_params.at("id"));
        if (!content.has_value()) {
            return refuse(content.error());
        }
        content->merge_patch(json(*body));
        return replaced(req, *std::move(content));
    });
    route("DELETE", one, "end_users", [with, &users](const Request& req) {
        const auto ended = users.end(req.token_sub, req.path_params.at("id"));
        if (!ended.has_value()) {
            return refuse(ended.error());
        }
        with.changed();
        return no_content();
    });
}

} // namespace

void add_identity_routes(const Route& route, const std::string& self_base, Identities with) {
    add_user_routes(route, self_base, with);
    if (with.keys == nullptr) {
        return;
    }
    auto& keys = *with.keys;
    route("POST", kSetKey, "set_key", [with, &keys](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::VALKeyPpReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto answer = keys.put(*with.services(), req.token_sub, json(*body));
        return answer.has_value() ? Response::json(200, answer->dump()) : refuse(answer.error());
    });
    route("GET", kKeyRecords, "key", [with, &keys](const Request& req) {
        const auto service = query(req, "val-service-id");
        if (service.empty()) {
            return wrong_query("val-service-id is missing", "MANDATORY_QUERY_PARAM_MISSING");
        }
        json target;
        if (const auto asked = query(req, "val-tgt-ue"); !asked.empty()) {
            target = json::parse(asked, nullptr, /*allow_exceptions=*/false);
            if (!target.is_object() || target.contains("valUserId") == target.contains("valUeId")) {
                return wrong_query("val-tgt-ue is a user or a UE",
                                   "OPTIONAL_QUERY_PARAM_INCORRECT");
            }
        }
        const auto key = keys.get(*with.services(), req.token_sub, service, target);
        if (!key.has_value()) {
            return refuse(key.error());
        }
        auto resp = Response::json(200, key->dump());
        resp.headers.emplace("cache-control", "no-store");
        return resp;
    });
}

} // namespace seal
