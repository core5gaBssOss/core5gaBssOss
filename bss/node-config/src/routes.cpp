#include "routes.hpp"

#include "sbi_core/json_body.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

namespace node_config {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

// The nwdaf certificate also stands for the node nwdaf-mtlf, which runs the same program.
bool is_node(const Request& req, const std::string& node) {
    const auto& cn = req.peer_cert_cn;
    return !cn.empty() && (node == cn || node.starts_with(cn + "-"));
}

} // namespace

void register_routes(sbi_core::http2::Server& server,
                     Nodes& nodes,
                     const std::vector<std::string>& operators) {
    // `work` gets the node's name and the body, null for a GET.
    using Work = std::function<Response(const std::string&, const json&)>;
    const auto route = [&server, &operators](const std::string& method,
                                             const std::string& path,
                                             bool for_operators,
                                             Work work) {
        server.add_route(
            method,
            "/node-config/v1/nodes" + path,
            [&operators, for_operators, work = std::move(work)](const Request& req) {
                const auto it = req.path_params.find("node");
                const auto node = it == req.path_params.end() ? std::string{} : it->second;
                const bool allowed =
                    for_operators
                        ? std::ranges::find(operators, req.peer_cert_cn) != operators.end()
                        : is_node(req, node);
                if (!allowed) {
                    spdlog::warn(
                        "node-config: {} may not {} {}", req.peer_cert_cn, req.method, req.path);
                    return sbi_core::http2::problem_response(
                        403, "Forbidden", "not for this certificate", std::nullopt);
                }
                json body;
                if (!req.body.empty()) {
                    body = json::parse(req.body, nullptr, false);
                    if (!body.is_object()) {
                        return sbi_core::http2::problem_response(
                            400, "Bad Request", "a JSON object is required", "INVALID_MSG_FORMAT");
                    }
                }
                try {
                    return work(node, body);
                } catch (const Refused& e) {
                    return sbi_core::http2::problem_response(
                        e.status, "Refused", e.what(), std::nullopt);
                } catch (const StoreUnavailable& e) {
                    spdlog::error("node-config: {}", e.what());
                    return sbi_core::http2::problem_response(503,
                                                             "Service Unavailable",
                                                             "the settings store does not answer",
                                                             std::nullopt);
                }
            });
    };
    const auto ok = [](const json& body) { return Response::json(200, body.dump()); };

    route("POST", "/{node}/start", false, [&nodes, ok](const auto& node, const auto& body) {
        auto out = nodes.start(node, body);
        spdlog::info("node-config: {} starts with version {}", node, out.at("version").dump());
        return ok(out);
    });
    route("POST", "/{node}/report", false, [&nodes, ok](const auto& node, const auto& body) {
        return ok(nodes.report(node, body));
    });
    route("POST", "/{node}/stop", false, [&nodes](const auto& node, const auto& body) {
        nodes.stopped(node, body);
        return Response{.status = 204};
    });
    route("GET", "", true, [&nodes, ok](const auto&, const auto&) { return ok(nodes.all()); });
    route("GET", "/{node}", true, [&nodes, ok](const auto& node, const auto&) {
        const auto found = nodes.one(node);
        return found ? ok(*found)
                     : sbi_core::http2::problem_response(
                           404, "Not Found", node + " has never started", std::nullopt);
    });
    route("GET", "/{node}/history", true, [&nodes, ok](const auto& node, const auto&) {
        return ok({{"history", nodes.history(node)}});
    });
    route("PUT", "/{node}", true, [&nodes, ok](const auto& node, const auto& body) {
        return ok(nodes.change(node, body));
    });
    route("POST", "/{node}/restart", true, [&nodes](const auto& node, const auto& body) {
        nodes.restart(node, body);
        return Response{.status = 204};
    });
}

void register_table_routes(sbi_core::http2::Server& server,
                           FunctionTables& tables,
                           const std::vector<std::string>& operators) {
    using Work = std::function<json(const Request&, const json&)>;
    const auto route = [&server,
                        &operators](const std::string& method, const std::string& path, Work work) {
        server.add_route(
            method,
            "/node-config/v1/nodes" + path,
            [&operators, work = std::move(work)](const Request& req) {
                if (std::ranges::find(operators, req.peer_cert_cn) == operators.end()) {
                    return sbi_core::http2::problem_response(
                        403, "Forbidden", "not for this certificate", std::nullopt);
                }
                json body;
                if (!req.body.empty()) {
                    body = json::parse(req.body, nullptr, false);
                    if (!body.is_object()) {
                        return sbi_core::http2::problem_response(
                            400, "Bad Request", "a JSON object is required", "INVALID_MSG_FORMAT");
                    }
                }
                try {
                    return Response::json(200, work(req, body).dump());
                } catch (const Refused& e) {
                    return sbi_core::http2::problem_response(
                        e.status, "Refused", e.what(), std::nullopt);
                } catch (const StoreUnavailable& e) {
                    spdlog::error("node-config: the business tables: {}", e.what());
                    return sbi_core::http2::problem_response(
                        503,
                        "Service Unavailable",
                        "the database of the business tables does not answer",
                        std::nullopt);
                }
            });
    };
    const auto of = [](const Request& req, const char* name) { return req.path_params.at(name); };

    route("GET", "/{node}/tables", [of](const auto& req, const auto&) {
        const auto node = of(req, "node");
        return FunctionTables::declared(node == "-" ? std::string() : node);
    });
    // A POST: what is searched for does not get into the address, and so into no log.
    route("POST", "/{node}/tables/{table}/rows", [&tables, of](const auto& req, const auto& body) {
        const auto find = body.value("find", json(""));
        if (!find.is_string()) {
            throw Refused(400, "find must be a text");
        }
        // The console says whether its user may see what concerns single persons (ADR-1114).
        if (FunctionTables::personal(of(req, "node"), of(req, "table")) &&
            body.value("personal", json(false)) != true) {
            throw Refused(403, "this table has personal data, which needs a right of its own");
        }
        return tables.rows(of(req, "node"),
                           of(req, "table"),
                           find.template get<std::string>(),
                           body.value("after", json()));
    });
    route("GET", "/{node}/tables/{table}/history", [&tables, of](const auto& req, const auto&) {
        return tables.history(of(req, "node"), of(req, "table"));
    });
    route("POST", "/{node}/tables/{table}", [&tables, of](const auto& req, const auto& body) {
        auto out = tables.change(of(req, "node"), of(req, "table"), body);
        spdlog::info("node-config: {} changed {} rows of {} {}",
                     body.at("by").dump(),
                     out.at("changed").dump(),
                     of(req, "node"),
                     of(req, "table"));
        return out;
    });
}

} // namespace node_config
