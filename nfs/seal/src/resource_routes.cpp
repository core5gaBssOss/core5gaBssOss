#include "resource_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <functional>
#include <optional>
#include <utility>

#include "TS29548_SDD_PolicyConfiguration_grp.hpp" // the group with TS29549_SS_NetworkResourceAdaptation
#include "TS29549_SS_NetworkResourceMonitoring.hpp"
#include "answers.hpp"
#include "quality.hpp"

namespace seal {

using nlohmann::json;
using namespace nlohmann::literals;
using sbi_core::http2::parse_json_body;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

using Patched = std::function<json(json content, const json& patch)>;

// An answer without a new resource, and what the answer about a new one has besides its content.
using Instead = std::function<std::optional<Response>(const std::string& caller, const json&)>;
using More = std::function<void(const std::string& caller, json& content)>;

template <typename Content>
void add_creation(const Route& route,
                  const std::string& self_base,
                  const std::string& path,
                  const std::string& name,
                  Standing& standing,
                  const Instead& instead,
                  const More& more) {
    route("POST",
          path,
          "order_" + name,
          [&standing, uri = self_base + path, instead, more](const Request& req) {
              Response no;
              const auto body = parse_json_body<Content>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              if (instead) {
                  if (auto other = instead(req.token_sub, json(*body))) {
                      return *std::move(other);
                  }
              }
              const auto made = standing.create(req.token_sub, json(*body));
              if (!made.has_value()) {
                  return refuse(made.error());
              }
              auto content = made->content;
              if (more) {
                  more(req.token_sub, content);
              }
              auto resp = Response::json(201, content.dump());
              resp.headers.emplace("location", uri + "/" + made->id);
              return resp;
          });
}

template <typename Content, typename Patch>
void add_resource(const Route& route,
                  const std::string& path,
                  const std::string& name,
                  Standing& standing,
                  const std::string& patch_type,
                  const Patched& patched) {
    const auto shown = [](const tl::expected<json, Refusal>& content) {
        return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
    };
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
                         NetworkResources& resources) {
    const auto merged = [](json content, const json& patch) {
        content.merge_patch(patch);
        return content;
    };
    auto& quality = resources.quality();
    add_creation<sbi_gen::UnicastSubscription>(
        route, self_base, kUnicast, "quality", quality, nullptr, nullptr);
    // Its YAML has this PATCH as application/json, unlike the others.
    add_resource<sbi_gen::UnicastSubscription, sbi_gen::UnicastSubscriptionPatch>(
        route, kUnicast, "quality", quality, "application/json", UserQuality::patched);

    auto& background = resources.background();
    add_creation<sbi_gen::BdtPolConfig>(
        route, self_base, kBackground, "background_data", background, nullptr, nullptr);
    add_resource<sbi_gen::BdtPolConfig, sbi_gen::BdtPolConfigPatch>(
        route, kBackground, "background_data", background, kMergePatch, merged);

    auto& monitoring = resources.monitoring();
    auto& monitor = resources.monitor();
    add_creation<sbi_gen::MonitoringSubscription>(
        route,
        self_base,
        kMonitoring,
        "monitoring",
        monitoring,
        [&monitor](const std::string& caller, const json& content) -> std::optional<Response> {
            if (content.value("/reportReqs/reportingMode"_json_pointer, std::string{}) !=
                "ONE_TIME") {
                return std::nullopt;
            }
            const auto report = monitor.once(caller, content);
            return report.has_value() ? Response::json(200, report->dump())
                                      : refuse(report.error());
        },
        [&monitor](const std::string& caller, json& content) {
            if (content.at("reportReqs").value("immRep", false)) {
                if (auto report = monitor.report(caller, content); !report.is_null()) {
                    content["monRep"] = std::move(report);
                }
            }
        });
    add_resource<sbi_gen::MonitoringSubscription, sbi_gen::MonitoringSubscriptionPatch>(
        route, kMonitoring, "monitoring", monitoring, kMergePatch, merged);
}

} // namespace seal
