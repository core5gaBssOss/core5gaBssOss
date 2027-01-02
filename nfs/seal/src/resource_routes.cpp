#include "resource_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <functional>
#include <utility>

#include "TS29549_SS_NetworkResourceAdaptation.hpp"
#include "answers.hpp"
#include "quality.hpp"

namespace seal {

using nlohmann::json;
using sbi_core::http2::parse_json_body;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

using Patched = std::function<json(json content, const json& patch)>;

template <typename Content, typename Patch>
void add_resource(const Route& route,
                  const std::string& self_base,
                  const std::string& path,
                  const std::string& name,
                  Standing& standing,
                  const std::string& patch_type,
                  const Patched& patched) {
    const auto shown = [](const tl::expected<json, Refusal>& content) {
        return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
    };
    route("POST", path, "order_" + name, [&standing, uri = self_base + path](const Request& req) {
        Response no;
        const auto body = parse_json_body<Content>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = standing.create(req.token_sub, json(*body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        auto resp = Response::json(201, made->content.dump());
        resp.headers.emplace("location", uri + "/" + made->id);
        return resp;
    });
    const auto one = path + "/{id}";
    route("GET", one, name, [&standing, shown](const Request& req) {
        return shown(standing.read(req.token_sub, req.path_params.at("id")));
    });
    route("PUT", one, "change_" + name, [&standing, shown](const Request& req) {
        Response no;
        const auto body = parse_json_body<Content>(req, no);
        return body.has_value() ? shown(standing.change(req.token_sub,
                                                        req.path_params.at("id"),
                                                        [&](const json&) { return json(*body); }))
                                : no;
    });
    route("PATCH",
          one,
          "change_" + name,
          [&standing, shown, patch_type, patched](const Request& req) {
              if (!has_type(req, patch_type)) {
                  return wrong_patch_type(patch_type);
              }
              Response no;
              const auto body = parse_json_body<Patch>(req, no);
              return body.has_value() ? shown(standing.change(req.token_sub,
                                                              req.path_params.at("id"),
                                                              [&](json content) {
                                                                  return patched(std::move(content),
                                                                                 json(*body));
                                                              }))
                                      : no;
          });
    route("DELETE", one, "end_" + name, [&standing](const Request& req) {
        const auto ended = standing.end(req.token_sub, req.path_params.at("id"));
        return ended.has_value() ? no_content() : refuse(ended.error());
    });
}

} // namespace

void add_resource_routes(const Route& route,
                         const std::string& self_base,
                         Standing& quality,
                         Standing& background) {
    add_resource<sbi_gen::UnicastSubscription, sbi_gen::UnicastSubscriptionPatch>(
        route,
        self_base,
        kUnicast,
        "quality",
        quality,
        "application/json",
        UserQuality::patched); // as its YAML says
    add_resource<sbi_gen::BdtPolConfig, sbi_gen::BdtPolConfigPatch>(
        route,
        self_base,
        kBackground,
        "background_data",
        background,
        kMergePatch,
        [](json content, const json& patch) {
            content.merge_patch(patch);
            return content;
        });
}

} // namespace seal
