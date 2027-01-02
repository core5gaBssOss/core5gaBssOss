#include "place_routes.hpp"

#include "sbi_core/json_body.hpp"

#include <charconv>
#include <cmath>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "TS29549_SS_LocationHistoryInfoEvent.hpp"
#include "TS29549_SS_LocationReporting.hpp"
#include "TS29549_SS_VALServiceAreaConfiguration.hpp"
#include "answers.hpp"

namespace seal {

using nlohmann::json;
using sbi_core::http2::parse_json_body;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

Response shown(const tl::expected<json, Refusal>& content) {
    return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
}
Response ended(const tl::expected<void, Refusal>& result) {
    return result.has_value() ? no_content() : refuse(result.error());
}
Response created(const std::string& at, const json& content) {
    auto resp = Response::json(201, content.dump());
    resp.headers.emplace("location", at);
    return resp;
}
// A query parameter that is JSON of type T. Throws json::exception.
template <typename T> json json_query(const Request& req, const char* name) {
    return json(json::parse(query(req, name)).get<T>());
}

void add_service_areas(const Route& route, const PlaceParts& parts) {
    auto& areas = parts.areas;
    const std::string all = std::string(kServiceAreas) + "/areas";
    route("GET", all, "service_areas", [parts](const Request& req) {
        const auto ids = query_all(req, "val-svc-area-ids");
        const auto found = parts.areas.list(parts.caller(req.token_sub), ids);
        if (!found.has_value()) {
            return refuse(found.error());
        }
        json out = json::object();
        if (!found->empty()) {
            out["valSvcAreas"] = *found;
        }
        if (req.query_params.contains("supp-feats")) {
            out["suppFeat"] = "0"; // table 7.1.3.6-1 has none
        }
        return Response::json(200, out.dump());
    });
    using Change =
        tl::expected<json, Refusal> (ServiceAreas::*)(const ServiceAreas::Caller&, const json&);
    for (const auto& [name, change] :
         {std::pair<const char*, Change>{"configure", &ServiceAreas::configure},
          {"update", &ServiceAreas::update},
          {"delete", &ServiceAreas::remove}}) {
        route(
            "POST", all + "/" + name, "change_service_areas", [parts, change](const Request& req) {
                Response no;
                const auto body = parse_json_body<sbi_gen::ValServiceAreaReq>(req, no);
                if (!body.has_value()) {
                    return no;
                }
                const json asked(*body);
                const auto done =
                    (parts.areas.*change)(parts.caller(req.token_sub), asked.at("valSvcAreas"));
                if (!done.has_value()) {
                    return refuse(done.error());
                }
                json out{{"valSvcAreaIds", *done}};
                if (asked.contains("suppFeat")) {
                    out["suppFeat"] = "0";
                }
                return Response::json(200, out.dump());
            });
    }

    const std::string subscriptions = std::string(kServiceAreas) + "/subscriptions";
    route("POST", subscriptions, "subscribe_service_areas", [=, &areas](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::ValServiceAreaSubsc>(req, no);
        if (!body.has_value()) {
            return no;
        }
        json content(*body);
        const auto id = areas.subscribe(parts.caller(req.token_sub), content);
        return id.has_value() ? created(parts.self_base + subscriptions + "/" + *id, content)
                              : refuse(id.error());
    });
    const auto one = subscriptions + "/{id}";
    route("GET", one, "service_area_subscription", [=, &areas](const Request& req) {
        return shown(areas.subscription(parts.caller(req.token_sub), req.path_params.at("id")));
    });
    route("PUT", one, "update_service_area_subscription", [=, &areas](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::ValServiceAreaSubsc>(req, no);
        return body.has_value()
                   ? shown(areas.replace(
                         parts.caller(req.token_sub), req.path_params.at("id"), json(*body)))
                   : no;
    });
    route("PATCH", one, "update_service_area_subscription", [=, &areas](const Request& req) {
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
        }
        Response no;
        const auto body = parse_json_body<sbi_gen::ValServiceAreaSubscPatch>(req, no);
        return body.has_value()
                   ? shown(areas.change(
                         parts.caller(req.token_sub), req.path_params.at("id"), json(*body)))
                   : no;
    });
    route("DELETE", one, "unsubscribe_service_areas", [=, &areas](const Request& req) {
        return ended(areas.unsubscribe(parts.caller(req.token_sub), req.path_params.at("id")));
    });
}

void add_reports(const Route& route, const PlaceParts& parts) {
    auto& reports = parts.reports;
    auto* follower = parts.follower;
    route("POST", kTriggers, "create_place_trigger", [=, &reports](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::LocationReportConfiguration>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = reports.create(*parts.services(), req.token_sub, json(*body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        follower->look_soon();
        return created(parts.self_base + kTriggers + "/" + made->id, made->content);
    });
    const auto one = std::string(kTriggers) + "/{id}";
    route("GET", one, "place_trigger", [&reports](const Request& req) {
        return shown(reports.read(req.token_sub, req.path_params.at("id")));
    });
    route("PUT", one, "update_place_trigger", [=, &reports](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::LocationReportConfiguration>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto content = reports.replace(
            *parts.services(), req.token_sub, req.path_params.at("id"), json(*body));
        follower->look_soon();
        return shown(content);
    });
    route("PATCH", one, "update_place_trigger", [=, &reports](const Request& req) {
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
        }
        Response no;
        const auto body = parse_json_body<sbi_gen::LocationReportConfigurationPatch>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto content =
            reports.change(*parts.services(), req.token_sub, req.path_params.at("id"), json(*body));
        follower->look_soon();
        return shown(content);
    });
    route("DELETE", one, "delete_place_trigger", [=, &reports](const Request& req) {
        const auto result = reports.end(req.token_sub, req.path_params.at("id"));
        follower->look_soon();
        return ended(result);
    });
}

void add_near(const Route& route, const PlaceParts& parts) {
    route("GET", kNear, "who_is_near", [parts](const Request& req) {
        const auto text = query(req, "range");
        double range = -1;
        const auto [end, wrong] = std::from_chars(text.data(), text.data() + text.size(), range);
        if (wrong != std::errc() || end != text.data() + text.size() || !std::isfinite(range) ||
            range < 0) {
            return wrong_query("range is a number of metres", "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        json areas;
        if (const auto id = query(req, "val-svc-area-id"); !id.empty()) { // it is used instead
            const auto known = parts.areas.find(req.token_sub, id);
            if (!known.has_value()) {
                return refuse({.status = 404, .why = "no such service area", .where = ""});
            }
            areas = *known;
        } else {
            try {
                const auto around =
                    json_query<sbi_gen::LocationInfo_MonitoringEvent>(req, "location-info");
                auto shape = around.value("geographicArea", json::object());
                if (unusable_shape(shape).has_value()) {
                    const auto at = parts.follower->coordinates(around);
                    if (!at.has_value()) {
                        return wrong_query("location-info has no place that is known",
                                           "MANDATORY_QUERY_PARAM_INCORRECT");
                    }
                    shape = {{"point", {{"lat", at->latitude}, {"lon", at->longitude}}},
                             {"uncertainty", 0}};
                }
                areas = area_of(std::move(shape));
            } catch (const json::exception& e) {
                return wrong_query(e.what(), "MANDATORY_QUERY_PARAM_INCORRECT");
            }
        }
        return shown(parts.follower->near(req.token_sub, areas, range));
    });
}

void add_history(const Route& route, const PlaceParts& parts) {
    auto& history = parts.history;
    auto* follower = parts.follower;
    route("POST", kTracing, "create_tracing", [=, &history](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::LocTracingConfig>(req, no);
        if (!body.has_value()) {
            return no;
        }
        json content(*body);
        const auto id = history.create(*parts.services(), req.token_sub, content);
        if (!id.has_value()) {
            return refuse(id.error());
        }
        follower->look_soon();
        return created(parts.self_base + kTracing + "/" + *id, content);
    });
    const auto one = std::string(kTracing) + "/{id}";
    route("GET", one, "tracing", [&history](const Request& req) {
        return shown(history.read(req.token_sub, req.path_params.at("id")));
    });
    route("PUT", one, "update_tracing", [=, &history](const Request& req) {
        Response no;
        const auto body = parse_json_body<sbi_gen::LocTracingConfig>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto content = history.replace(
            *parts.services(), req.token_sub, req.path_params.at("id"), json(*body));
        follower->look_soon();
        return shown(content);
    });
    route("PATCH", one, "update_tracing", [=, &history](const Request& req) {
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
        }
        Response no;
        const auto body = parse_json_body<sbi_gen::LocTracingConfigPatch>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto content =
            history.change(*parts.services(), req.token_sub, req.path_params.at("id"), json(*body));
        follower->look_soon();
        return shown(content);
    });
    route("DELETE", one, "delete_tracing", [=, &history](const Request& req) {
        const auto result = history.end(req.token_sub, req.path_params.at("id"));
        follower->look_soon();
        return ended(result);
    });
    route("GET", kHistory, "place_history", [=, &history](const Request& req) {
        json target;
        json filter;
        try {
            target = json_query<sbi_gen::ValTargetUe>(req, "target-id");
            if (target.contains("valUserId") == target.contains("valUeId")) {
                return wrong_query("target-id is a user or a UE",
                                   "MANDATORY_QUERY_PARAM_INCORRECT");
            }
        } catch (const json::exception& e) {
            return wrong_query(e.what(), "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        try {
            if (req.query_params.contains("req-loc-history")) {
                filter = json_query<sbi_gen::ReqLocHistory>(req, "req-loc-history");
            }
        } catch (const json::exception& e) {
            return wrong_query(e.what(), "OPTIONAL_QUERY_PARAM_INCORRECT");
        }
        const auto found = history.reports(
            *parts.services(), req.token_sub, target, query(req, "val-service-id"), filter);
        if (!found.has_value()) {
            return found.error().status == 400
                       ? wrong_query(found.error().why, "OPTIONAL_QUERY_PARAM_INCORRECT")
                       : refuse(found.error());
        }
        json out{{"reports", *found}};
        if (req.query_params.contains("supp-feat")) {
            out["suppFeat"] = "0"; // 7.1.4.8 has none
        }
        return Response::json(200, out.dump());
    });
}

} // namespace

void add_place_routes(const Route& route, const PlaceParts& parts) {
    add_service_areas(route, parts);
    if (parts.follower == nullptr) {
        return;
    }
    add_reports(route, parts);
    add_near(route, parts);
    add_history(route, parts);
}

} // namespace seal
