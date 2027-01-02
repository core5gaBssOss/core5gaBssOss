#include "resource_routes.hpp"

#include "sbi_core/json_body.hpp"

#include "TS29549_SS_NetworkResourceAdaptation.hpp"
#include "answers.hpp"

namespace seal {

using nlohmann::json;
using sbi_core::http2::parse_json_body;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

void add_resource_routes(const Route& route,
                         const std::string& self_base,
                         NetworkQuality& quality) {
    const auto shown = [](const tl::expected<json, Refusal>& content) {
        return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
    };
    route("POST", kUnicast, "order_quality", [&quality, self_base](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::UnicastSubscription>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = quality.create(req.token_sub, json(*body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        auto resp = Response::json(201, made->content.dump());
        resp.headers.emplace("location", self_base + kUnicast + "/" + made->id);
        return resp;
    });
    const auto one = std::string(kUnicast) + "/{id}";
    route("GET", one, "quality", [&quality, shown](const Request& req) {
        return shown(quality.read(req.token_sub, req.path_params.at("id")));
    });
    route("PUT", one, "change_quality", [&quality, shown](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::UnicastSubscription>(req, no);
        return body.has_value()
                   ? shown(quality.replace(req.token_sub, req.path_params.at("id"), json(*body)))
                   : no;
    });
    // Its YAML has this PATCH as application/json, unlike each other PATCH of the API.
    route("PATCH", one, "change_quality", [&quality, shown](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::UnicastSubscriptionPatch>(req, no);
        return body.has_value()
                   ? shown(quality.change(req.token_sub, req.path_params.at("id"), json(*body)))
                   : no;
    });
    route("DELETE", one, "end_quality", [&quality](const Request& req) {
        const auto ended = quality.end(req.token_sub, req.path_params.at("id"));
        return ended.has_value() ? no_content() : refuse(ended.error());
    });
}

} // namespace seal
