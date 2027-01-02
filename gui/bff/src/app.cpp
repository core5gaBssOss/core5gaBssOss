// oam-gui-bff route table (ADR-0422..0425). Every /api handler follows the same order:
//   resolve session -> CSRF (writes) -> authorize (permission + scope) -> AUDIT the decision ->
//   act -> audit the result.
// The decision is audited BEFORE anything is forwarded: if that audit write fails the action is
// refused (503), so no change can happen without a prior audit row. Bodies that may carry SIM
// keys are parsed (authorization needs the SUPI) but never logged; secrets are stripped by field
// policy before anything is stored or audited, and handler exceptions are logged generically
// because pqxx / json error texts can quote their input.

#include "sbi_core/json_body.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "bff.hpp"
#include "database_load.hpp"
#include "database_view.hpp"
#include "event_bus_view.hpp"
#include "nf_config/databases.hpp"
#include "nf_config/node_agent.hpp"
#include "products.hpp"
#include "redact.hpp"
#include "util.hpp"

namespace oam_gui_bff {

namespace {

using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

// ---- response helpers ------------------------------------------------------------------------

void harden(Response& r) {
    r.headers.emplace("cache-control", "no-store");
    r.headers.emplace("x-content-type-options", "nosniff");
    r.headers.emplace("referrer-policy", "no-referrer");
}

Response problem(int status, const std::string& title, const std::string& detail) {
    // The BFF is the operator GUI's backend, not a TS 29.500 producer: no Table 5.2.7.2-1 cause
    // applies (ADR-0502).
    return sbi_core::http2::problem_response(status, title, detail, std::nullopt);
}

Response json_resp(int status, const json& body) {
    return Response::json(status, body.dump());
}

Response html(int status, const std::string& body) {
    Response r;
    r.status = status;
    r.headers.emplace("content-type", "text/html; charset=utf-8");
    r.headers.emplace("content-security-policy", "default-src 'none'; frame-ancestors 'none'");
    r.body = body;
    return r;
}

std::string session_cookie(const std::string& value, bool clear = false) {
    return std::string(kSessionCookie) + "=" + (clear ? "" : value) +
           "; Path=/; Secure; HttpOnly; SameSite=Strict" + (clear ? "; Max-Age=0" : "");
}
std::string login_cookie(const std::string& value, bool clear = false) {
    // Lax: it must survive the top-level redirect back from the IdP.
    return std::string(kLoginCookie) + "=" + (clear ? "" : value) +
           "; Path=/; Secure; HttpOnly; SameSite=Lax; Max-Age=" + (clear ? "0" : "300");
}

void access_log(const Request& req,
                const std::string& user,
                const char* route,
                int status,
                std::chrono::steady_clock::time_point start) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    // Never a body, a header value, a query string or a cookie.
    spdlog::info("oam-gui-bff: terminal='{}' user='{}' {} {} -> {} ({} ms)",
                 req.peer_cert_cn,
                 user,
                 req.method,
                 route,
                 status,
                 ms);
}

bool csrf_ok(const Request& req) {
    return header(req, "x-requested-by") == "oam-gui" &&
           header(req, "content-type").rfind("application/json", 0) == 0;
}

// Empty when the member is missing or no string.
std::string string_member(const json& body, const char* name) {
    const auto it = body.find(name);
    return it != body.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::optional<json> parse_body(const Request& req) {
    try {
        auto j = json::parse(req.body);
        if (!j.is_object())
            return std::nullopt;
        return std::optional<json>(std::move(j));
    } catch (const std::exception&) {
        return std::nullopt; // e.what() may quote the input: never surfaced
    }
}

std::string digits(const std::string& s) {
    std::string d;
    for (const char c : s) {
        if (c >= '0' && c <= '9')
            d += c;
    }
    return d;
}

// ---- the request context every /api handler receives ----------------------------------------

struct Ctx {
    const Request& req;
    Principal who;
    Deps& d;

    void audit(const std::string& action,
               const std::string& outcome,
               int status,
               const std::string& reason = {},
               const std::string& resource = {},
               const std::string& customer = {},
               json before = nullptr,
               json after = nullptr,
               const std::string& approval = {}) {
        AuditEvent e;
        e.who = &who;
        e.action = action;
        e.outcome = outcome;
        e.http_status = status;
        e.reason = reason;
        e.resource_ref = resource;
        e.customer_ref = customer;
        if (!before.is_null())
            e.before = std::move(before);
        if (!after.is_null())
            e.after = std::move(after);
        e.approval_request_id = approval;
        d.iam.audit(e); // throws -> the wrapper answers 503 and nothing further happens
    }
    Response deny(const std::string& action,
                  int status,
                  const std::string& reason,
                  const std::string& resource = {},
                  const std::string& customer = {}) {
        audit(action, "DENIED", status, reason, resource, customer);
        if (status == 404)
            return problem(404, "Not Found", "no such resource");
        if (status == 400)
            return problem(400, "Bad Request", reason);
        if (status == 409)
            return problem(409, "Conflict", reason);
        return problem(status,
                       status == 401 ? "Unauthorized" : "Forbidden",
                       status == 401 ? "sign in required" : "not permitted");
    }
    bool can(const std::string& permission, const std::string& unit) {
        return d.iam.allowed(who.user_id, permission, unit);
    }

    // Forwards to a BSS service with the BFF's own identity. The body is sent as given.
    std::optional<sbi_core::http2::ClientResponse> upstream(const std::string& method,
                                                            const std::string& url,
                                                            const std::string& body = {},
                                                            const std::string& token = {}) {
        ClientRequest out;
        if (!token.empty())
            out.headers.emplace("authorization", "Bearer " + token);
        out.method = method;
        out.url = url;
        out.body = body;
        out.headers.emplace("accept", "application/json");
        if (!body.empty())
            out.headers.emplace("content-type", "application/json");
        auto r = d.services.send(out);
        if (!r.has_value()) {
            spdlog::warn("oam-gui-bff: upstream unreachable: {}", r.error());
            return std::nullopt;
        }
        return *r;
    }
};

using ApiHandler = std::function<Response(Ctx&)>;

// Wraps an /api handler: session, CSRF, exception boundary, hardening, access log.
auto api(Deps& d, const char* route, const char* action, ApiHandler h) {
    return [&d, route, action, h = std::move(h)](const Request& req) -> Response {
        const auto start = std::chrono::steady_clock::now();
        std::string user;
        Response r;
        try {
            std::string why = "no session cookie";
            std::optional<Principal> who;
            if (const auto c = cookie(req, kSessionCookie); c && !c->empty()) {
                why.clear();
                who = d.iam.resolve_session(*c, req.peer_cert_cn, req.peer_address, why);
            }
            if (!who) {
                AuditEvent e;
                e.terminal_cn = req.peer_cert_cn;
                e.client_ip = req.peer_address;
                e.action = action;
                e.outcome = "DENIED";
                e.http_status = 401;
                e.reason = why;
                d.iam.audit(e);
                r = problem(401, "Unauthorized", "sign in required");
            } else {
                user = who->username;
                Ctx ctx{req, *who, d};
                if (req.method != "GET" && !csrf_ok(req)) {
                    r = ctx.deny(action, 403, "CSRF: missing x-requested-by or non-JSON body");
                } else {
                    r = h(ctx);
                }
            }
        } catch (const std::exception&) {
            // Generic on purpose: the exception text may quote a body, a key or a DB value.
            spdlog::error(
                "oam-gui-bff: {} {} failed internally (details withheld)", req.method, route);
            r = problem(503,
                        "Service Unavailable",
                        "the request could not be completed and was not audited as done");
        }
        harden(r);
        access_log(req, user, route, r.status, start);
        return r;
    };
}

// ---- maker-checker execution -------------------------------------------------------------------

struct Collection {
    const char* path;      // /api/tmf620/productOffering
    const char* upstream;  // /productOffering
    const char* read_perm; // product_offering:read
    const char* create_perm;
};
const Collection kCatalog[] = {
    {"/api/tmf620/productOffering",
     "/productOffering",
     "product_offering:read",
     "product_offering:create"},
    {"/api/tmf620/productOfferingPrice",
     "/productOfferingPrice",
     "product_offering_price:read",
     "product_offering_price:create"},
};

// Lawful interception is not visible to the operators of the network (TS 33.127): its nodes have
// permissions of their own.
bool is_li(const std::string& node) {
    return node.starts_with("li-");
}
// What a function keeps its data in, and the event bus that it uses.
std::vector<nf_config::Database> stores_of(const json& settings) {
    auto all = nf_config::databases_of(settings);
    std::ranges::move(event_buses_of(settings), std::back_inserter(all));
    return all;
}
// ADR-1110: the tables with the settings of `node`, which node-config keeps for every function
// (ADR-1053). A function never opens them itself, so they are not in its settings.
constexpr const char* kSettingsStore = "settings";
std::optional<nf_config::Database> settings_store(Deps& d, const std::string& node) {
    const auto own = nf_config::database_of_url("iam_database_url", d.config.own_database_url);
    if (!own || d.config.settings_database.empty() || d.configs.central() == nullptr ||
        !d.configs.schema(node)) {
        return std::nullopt;
    }
    auto out = *own;
    out.setting = kSettingsStore;
    out.name = d.config.settings_database;
    out.user = "node_config";
    return out;
}
// Of node-config itself: the tables that are for all. The schema of a function has its name.
bool is_settings_of(const std::string& schema, const std::string& node) {
    auto name = node == "node-config" ? std::string("common") : node;
    std::ranges::replace(name, '-', '_');
    return schema == name;
}
json shown(const nf_config::Database& db) {
    return {{"setting", db.setting},
            {"kind", db.kind},
            {"host", db.host},
            {"port", db.port},
            {"name", db.name},
            {"user", db.user}};
}
const char* read_permission(const std::string& node) {
    return is_li(node) ? "li_config:read" : "nf_config:read";
}
const char* change_permission(const std::string& node) {
    return is_li(node) ? "li_config:change" : "nf_config:change";
}
const char* restart_permission(const std::string& node) {
    return is_li(node) ? "li_restart:request" : "nf_restart:request";
}
void described(json& node, const std::optional<json>& schema) {
    node["title"] = schema ? schema->value("description", "") : "";
    node["group"] = schema ? schema->value("x-group", "Other") : "Other";
}
bool is_config_change(const std::string& permission) {
    return permission == "nf_config:change" || permission == "li_config:change";
}

// ADR-1043: the prices, then the offering that names them. When one is refused, those before it are
// taken back, so that no half product stays.
std::pair<bool, json> create_product(Ctx& c, const json& product) {
    const auto root = c.d.config.product_catalog_base_url + kTmf620Root;
    std::vector<std::string> made;
    const auto post = [&](const std::string& path, const json& body) -> std::pair<int, json> {
        const auto r = c.upstream("POST", root + path, body.dump());
        const auto answer = r ? json::parse(r->body, nullptr, false) : json();
        return {r ? static_cast<int>(r->status) : 0, answer.is_discarded() ? json() : answer};
    };
    const auto refused = [&](const std::string& what, int status, const json& answer) {
        json left = json::array();
        for (const auto& id : made) {
            const auto r = c.upstream("DELETE", root + "/productOfferingPrice/" + id);
            if (!r || r->status != 204)
                left.push_back(id);
        }
        json result{{"error", what + " was refused"}, {"httpStatus", status}, {"response", answer}};
        if (!left.empty())
            result["pricesLeft"] = left;
        return std::pair{false, result};
    };
    for (const auto& price : product_prices(product)) {
        const auto [status, answer] = post("/productOfferingPrice", price);
        if (status != 201 || !answer.is_object() || !answer.contains("id"))
            return refused(price.at("name").get<std::string>(), status, answer);
        made.push_back(answer.at("id").get<std::string>());
    }
    const auto [status, answer] = post("/productOffering", product_offering(product, made));
    if (status != 201 || !answer.is_object() || !answer.contains("id"))
        return refused("the product", status, answer);
    return {true, json{{"productOfferingId", answer.at("id")}, {"prices", made}}};
}

// Out of sale, or into it again. Customers who have the product keep it.
std::pair<bool, json> sell_product(Ctx& c, const json& payload) {
    const auto id = payload.at("productOfferingId").get<std::string>();
    const auto r =
        c.upstream("PATCH",
                   c.d.config.product_catalog_base_url + kTmf620Root + "/productOffering/" + id,
                   json{{"isSellable", payload.at("sellable")}}.dump());
    return {r && r->status == 200,
            json{{"productOfferingId", id}, {"httpStatus", r ? static_cast<int>(r->status) : 0}}};
}

// Executes an APPROVED request. Returns (ok, result for the record).
std::pair<bool, json> execute(Ctx& c, const ApprovalRequest& a) {
    if (a.permission_id == "product_offering:create" && a.payload.contains("product")) {
        const auto& product = a.payload.at("product");
        if (const auto errors = check_product(product); !errors.empty())
            return {false, json{{"validationErrors", errors}}};
        return create_product(c, product);
    }
    if (a.permission_id == "product_offering:create" && a.payload.contains("sellable"))
        return sell_product(c, a.payload);
    for (const auto& col : kCatalog) {
        if (a.permission_id == col.create_perm) {
            const auto r =
                c.upstream("POST",
                           c.d.config.product_catalog_base_url + kTmf620Root + col.upstream,
                           a.payload.dump());
            if (!r)
                return {false, json{{"error", "catalog service unreachable"}}};
            json body;
            try {
                body = json::parse(r->body);
            } catch (const std::exception&) {
                body = nullptr;
            }
            return {r->status == 201, json{{"httpStatus", r->status}, {"response", body}}};
        }
    }
    if (a.permission_id == "nf_restart:request" || a.permission_id == "li_restart:request") {
        const auto node = a.payload.at("node").get<std::string>();
        auto* const central = c.d.configs.central();
        if (central == nullptr)
            return {false, json{{"error", "no node-config service"}}};
        const auto answer =
            central->ask("POST", "/" + node + "/restart", {{"by", a.requested_by_name}});
        if (answer.status == 204)
            return {true, json{{"node", node}, {"restart", "asked for"}}};
        return {false,
                json{{"error",
                      answer.body.is_object() ? answer.body.value("detail", "refused")
                                              : "the node-config service does not answer"}}};
    }
    if (is_config_change(a.permission_id)) {
        const std::string nf = a.payload.at("nf").get<std::string>();
        const json& content = a.payload.at("content");
        const auto schema = c.d.configs.schema(nf);
        if (!c.d.configs.editable(nf) || !schema)
            return {false, json{{"error", "not editable"}}};
        const auto errs = NfConfigManager::validate(*schema, content);
        if (!errs.empty())
            return {false, json{{"validationErrors", errs}}};
        try {
            // Compared with the settings as they are now: they can have changed since the request.
            const auto now = c.d.configs.current(nf);
            if (!now)
                return {false, json{{"error", "configuration not readable"}}};
            if (now->version && a.payload.contains("version") &&
                a.payload.at("version") != *now->version) {
                return {false,
                        json{{"error", "the settings were changed since this request: ask again"}}};
            }
            const auto locked = NfConfigManager::locked_changes(*schema, content, now->content);
            if (!locked.empty())
                return {false, json{{"validationErrors", locked}}};
            c.d.configs.apply(nf, content, now->version, a.requested_by_name);
        } catch (const std::exception& e) {
            return {false, json{{"error", e.what()}}};
        }
        // The history needs no passwords: going back to a version keeps those of today.
        const int v = c.d.iam.add_config_version(
            nf,
            c.d.configs.central() ? NfConfigManager::mask(*schema, content) : content,
            a.requested_by,
            a.id,
            a.payload.value("comment", ""));
        c.d.iam.mark_config_applied(nf, v);
        return {true, json{{"nf", nf}, {"version", v}, {"restartRequired", true}}};
    }
    return {false, json{{"error", "no executor for " + a.permission_id}}};
}

json approval_json(Deps& d, const ApprovalRequest& a) {
    json payload = a.payload;
    if (is_config_change(a.permission_id) && payload.contains("nf")) {
        if (const auto s = d.configs.schema(payload["nf"].get<std::string>())) {
            payload["content"] = NfConfigManager::mask(*s, payload["content"]);
        }
    }
    json out{{"id", a.id},
             {"permission", a.permission_id},
             {"orgUnit", a.org_unit_id},
             {"target", a.target_ref},
             {"requestedBy", a.requested_by_name},
             {"requestedAt", a.requested_at},
             {"expiresAt", a.expires_at},
             {"reason", a.reason},
             {"status", a.status},
             {"payload", payload}};
    if (!a.decision_reason.empty())
        out["decisionReason"] = a.decision_reason;
    if (a.execution_result)
        out["executionResult"] = *a.execution_result;
    return out;
}

} // namespace

void register_routes(sbi_core::http2::Server& server, Deps& d, StaticFiles static_files) {
    // ============================== authentication ==============================================

    server.add_route("GET", "/auth/login", [&d](const Request& req) {
        const auto start = std::chrono::steady_clock::now();
        Response r;
        try {
            const std::string binding = random_token(32);
            r.status = 302;
            r.headers.emplace("location", d.auth.begin(binding, req.peer_cert_cn));
            r.headers.emplace("set-cookie", login_cookie(binding));
        } catch (const std::exception&) {
            spdlog::error("oam-gui-bff: login start failed (details withheld)");
            r = problem(503, "Service Unavailable", "sign-in is unavailable");
        }
        harden(r);
        access_log(req, "", "/auth/login", r.status, start);
        return r;
    });

    // ADR-1075: before the sign-in too. Only a terminal with an operator certificate gets here.
    server.add_route("GET", "/api/version", [&d](const Request& req) {
        const auto start = std::chrono::steady_clock::now();
        Response r;
        try {
            const auto installed = d.iam.product_version();
            r = installed ? json_resp(200, *installed)
                          : problem(404, "Not Found", "no installation has recorded its version");
        } catch (const std::exception&) {
            spdlog::error("oam-gui-bff: the installed version cannot be read (details withheld)");
            r = problem(503, "Service Unavailable", "the version cannot be read");
        }
        harden(r);
        access_log(req, "", "/api/version", r.status, start);
        return r;
    });

    server.add_route("GET", "/auth/callback", [&d](const Request& req) {
        const auto start = std::chrono::steady_clock::now();
        Response r;
        std::string user;
        try {
            AuditEvent e;
            e.terminal_cn = req.peer_cert_cn;
            e.client_ip = req.peer_address;
            e.action = "auth.login";
            LoginOutcome out;
            const auto code = query(req, "code");
            const auto state = query(req, "state");
            const auto binding = cookie(req, kLoginCookie);
            if (query(req, "error")) {
                out.reason = "IdP returned error: " + query(req, "error").value_or("");
            } else if (!code || !state || !binding) {
                out.reason = "callback without code/state or without the login cookie";
            } else {
                out = d.auth.complete(*code, *state, *binding);
            }
            if (!out.ok) {
                Principal p;
                if (out.user) {
                    p.user_id = out.user->id;
                    p.username = out.user->username;
                }
                p.terminal_cn = req.peer_cert_cn;
                p.client_ip = req.peer_address;
                if (out.user)
                    e.who = &p;
                e.outcome = "DENIED";
                e.http_status = 403;
                e.reason = out.reason;
                if (!out.user && !out.subject.empty())
                    e.resource_ref = "idp-subject/" + out.subject;
                d.iam.audit(e);
                r = html(403,
                         "<!doctype html><title>Sign-in refused</title><p>Sign-in was "
                         "refused. Contact your security administrator if this persists."
                         "</p><p><a href=\"/auth/login\">Try again</a></p>");
            } else {
                const std::string token = d.iam.create_session(*out.user,
                                                               "oidc",
                                                               out.idp_session_id,
                                                               out.acr,
                                                               out.amr,
                                                               req.peer_cert_cn,
                                                               req.peer_address,
                                                               header(req, "user-agent"));
                user = out.user->username;
                Principal p{out.user->id,
                            out.user->username,
                            out.user->display_name,
                            sha256_hex(token),
                            out.user->home_unit,
                            req.peer_cert_cn,
                            req.peer_address};
                e.who = &p;
                e.outcome = "ALLOWED";
                e.http_status = 200;
                e.after = json{{"acr", out.acr}, {"amr", out.amr}};
                d.iam.audit(e);
                // 200 + meta refresh, not 302: a SameSite=Strict cookie set on a redirect chain
                // that began at the IdP would not be sent on the redirect's own navigation.
                r = html(200,
                         "<!doctype html><meta http-equiv=\"refresh\" content=\"0;url=/\">"
                         "<title>Signed in</title><p><a href=\"/\">Continue</a></p>");
                r.headers.emplace("set-cookie", session_cookie(token));
            }
            r.headers.emplace("set-cookie", login_cookie("", true));
        } catch (const std::exception&) {
            spdlog::error("oam-gui-bff: login completion failed (details withheld)");
            r = problem(503, "Service Unavailable", "sign-in could not be completed");
        }
        harden(r);
        access_log(req, user, "/auth/callback", r.status, start);
        return r;
    });

    server.add_route("POST", "/auth/logout", api(d, "/auth/logout", "auth.logout", [](Ctx& c) {
                         c.d.iam.end_session(c.who.session_id, "LOGOUT");
                         c.audit("auth.logout", "ALLOWED", 200);
                         auto r = json_resp(200, json{{"logoutUrl", c.d.auth.logout_url()}});
                         r.headers.emplace("set-cookie", session_cookie("", true));
                         return r;
                     }));

    server.add_route("GET", "/api/me", api(d, "/api/me", "auth.whoami", [](Ctx& c) {
                         c.audit("auth.whoami", "ALLOWED", 200);
                         return json_resp(
                             200,
                             json{{"userId", c.who.user_id},
                                  {"username", c.who.username},
                                  {"displayName", c.who.display_name},
                                  {"orgUnit", c.who.active_unit},
                                  {"terminal", c.who.terminal_cn},
                                  {"permissions", c.d.iam.permissions(c.who.user_id)}});
                     }));

    // ============================== TMF620 catalog ==============================================

    for (const auto& col : kCatalog) {
        server.add_route("GET", col.path, api(d, col.path, col.read_perm, [col](Ctx& c) {
                             if (!c.can(col.read_perm, c.who.active_unit)) {
                                 return c.deny(col.read_perm, 403, "missing permission");
                             }
                             c.audit(col.read_perm, "ALLOWED", 200, {}, col.upstream);
                             const auto r = c.upstream("GET",
                                                       c.d.config.product_catalog_base_url +
                                                           kTmf620Root + col.upstream);
                             if (!r)
                                 return problem(502, "Bad Gateway", "catalog unreachable");
                             return Response::json(static_cast<int>(r->status), r->body);
                         }));
        server.add_route(
            "GET", std::string(col.path) + "/{id}", api(d, col.path, col.read_perm, [col](Ctx& c) {
                const auto& id = c.req.path_params.at("id");
                if (!is_safe_id(id))
                    return c.deny(col.read_perm, 400, "invalid resource id");
                if (!c.can(col.read_perm, c.who.active_unit)) {
                    return c.deny(col.read_perm, 403, "missing permission");
                }
                c.audit(col.read_perm, "ALLOWED", 200, {}, std::string(col.upstream) + "/" + id);
                const auto r = c.upstream("GET",
                                          c.d.config.product_catalog_base_url + kTmf620Root +
                                              col.upstream + "/" + id);
                if (!r)
                    return problem(502, "Bad Gateway", "catalog unreachable");
                return Response::json(static_cast<int>(r->status), r->body);
            }));
        // Create = a maker-checker REQUEST. Nothing reaches the catalog until someone else
        // approves it.
        server.add_route(
            "POST", col.path, api(d, col.path, col.create_perm, [col](Ctx& c) {
                if (!c.can(col.create_perm, c.who.active_unit)) {
                    return c.deny(col.create_perm, 403, "missing permission");
                }
                const auto body = parse_body(c.req);
                if (!body)
                    return c.deny(col.create_perm, 400, "body is not a JSON object");
                // Percent-encoded by the GUI: HTTP header values are Latin-1 only, reasons are not.
                const std::string reason = url_decode(header(c.req, "x-oam-reason"));
                if (reason.empty()) {
                    return c.deny(
                        col.create_perm, 400, "a change reason (x-oam-reason) is required");
                }
                if (!c.d.iam.approver_permission(col.create_perm)) {
                    return c.deny(col.create_perm, 403, "no approval policy for this action");
                }
                const auto id = c.d.iam.create_approval(col.create_perm,
                                                        c.who.active_unit,
                                                        body->value("name", ""),
                                                        *body,
                                                        reason,
                                                        c.who.user_id);
                c.audit(col.create_perm,
                        "PENDING_APPROVAL",
                        202,
                        reason,
                        col.upstream,
                        {},
                        nullptr,
                        *body,
                        id);
                return json_resp(202, json{{"approvalRequestId", id}, {"status", "PENDING"}});
            }));
    }

    // ADR-1043: whole products, with every rule of their prices.
    server.add_route(
        "GET", "/api/products", api(d, "/api/products", "product_offering:read", [](Ctx& c) {
            constexpr const char* kPerm = "product_offering:read";
            if (!c.can(kPerm, c.who.active_unit) ||
                !c.can("product_offering_price:read", c.who.active_unit)) {
                return c.deny(kPerm, 403, "missing permission");
            }
            c.audit(kPerm, "ALLOWED", 200, {}, "products");
            const auto list = [&c](const char* path) {
                const auto r =
                    c.upstream("GET", c.d.config.product_catalog_base_url + kTmf620Root + path);
                return r && r->status == 200 ? json::parse(r->body, nullptr, false) : json();
            };
            const auto offerings = list("/productOffering");
            const auto prices = list("/productOfferingPrice");
            if (!offerings.is_array() || !prices.is_array())
                return problem(502, "Bad Gateway", "catalog unreachable");
            json out = json::array();
            for (const auto& one : offerings) {
                out.push_back({{"id", one.value("id", "")}, {"product", product_of(one, prices)}});
            }
            return json_resp(200, out);
        }));
    const auto propose_product = [](Ctx& c, const std::string& target, const json& payload) {
        constexpr const char* kPerm = "product_offering:create";
        const std::string reason = url_decode(header(c.req, "x-oam-reason"));
        if (reason.empty())
            return c.deny(kPerm, 400, "a change reason (x-oam-reason) is required");
        if (!c.d.iam.approver_permission(kPerm))
            return c.deny(kPerm, 403, "no approval policy for this action");
        const auto id = c.d.iam.create_approval(
            kPerm, c.who.active_unit, target, payload, reason, c.who.user_id);
        c.audit(kPerm, "PENDING_APPROVAL", 202, reason, "products", {}, nullptr, payload, id);
        return json_resp(202, json{{"approvalRequestId", id}, {"status", "PENDING"}});
    };
    const auto may_propose = [](Ctx& c) {
        return c.can("product_offering:create", c.who.active_unit) &&
               c.can("product_offering_price:create", c.who.active_unit);
    };
    server.add_route(
        "POST",
        "/api/products",
        api(d, "/api/products", "product_offering:create", [propose_product, may_propose](Ctx& c) {
            constexpr const char* kPerm = "product_offering:create";
            if (!may_propose(c))
                return c.deny(kPerm, 403, "missing permission");
            const auto body = parse_body(c.req);
            if (!body)
                return c.deny(kPerm, 400, "body is not a JSON object");
            if (const auto errors = check_product(*body); !errors.empty()) {
                c.audit(kPerm, "DENIED", 400, "not a product", "products");
                return json_resp(400,
                                 json{{"status", 400},
                                      {"title", "Bad Request"},
                                      {"detail", errors.front()},
                                      {"validationErrors", errors}});
            }
            return propose_product(
                c, body->at("name").get<std::string>(), json{{"product", *body}});
        }));
    server.add_route(
        "POST",
        "/api/products/{id}/sale",
        api(d,
            "/api/products/{id}/sale",
            "product_offering:create",
            [propose_product, may_propose](Ctx& c) {
                constexpr const char* kPerm = "product_offering:create";
                if (!may_propose(c))
                    return c.deny(kPerm, 403, "missing permission");
                const auto& id = c.req.path_params.at("id");
                const auto body = parse_body(c.req);
                if (!is_safe_id(id) || !body || body->size() != 1 || !body->contains("sellable") ||
                    !body->at("sellable").is_boolean()) {
                    return c.deny(kPerm, 400, "sellable: yes or no, and nothing else");
                }
                return propose_product(
                    c, id, json{{"productOfferingId", id}, {"sellable", body->at("sellable")}});
            }));

    // ============================== maker-checker ===============================================

    server.add_route("GET", "/api/approvals", api(d, "/api/approvals", "approval.list", [](Ctx& c) {
                         const std::string status = query(c.req, "status").value_or("");
                         json out = json::array();
                         for (const auto& a : c.d.iam.approvals(status, 200)) {
                             const auto approver = c.d.iam.approver_permission(a.permission_id);
                             const bool mine = a.requested_by == c.who.user_id;
                             const bool can_decide =
                                 approver && c.can(*approver, a.org_unit_id) && !mine;
                             if (!mine && !can_decide)
                                 continue;
                             auto j = approval_json(c.d, a);
                             j["canDecide"] = can_decide && a.status == "PENDING";
                             out.push_back(std::move(j));
                         }
                         c.audit("approval.list", "ALLOWED", 200);
                         return json_resp(200, out);
                     }));

    server.add_route(
        "POST",
        "/api/approvals/{id}/decision",
        api(d, "/api/approvals/{id}/decision", "approval.decide", [](Ctx& c) {
            const auto& id = c.req.path_params.at("id");
            const auto body = parse_body(c.req);
            if (!is_safe_id(id) || !body)
                return c.deny("approval.decide", 400, "bad request");
            const std::string decision = body->value("decision", "");
            const std::string reason = body->value("reason", "");
            if ((decision != "approve" && decision != "reject") || reason.empty()) {
                return c.deny(
                    "approval.decide", 400, "decision (approve|reject) and reason required");
            }
            const auto a = c.d.iam.approval(id);
            if (!a)
                return c.deny("approval.decide", 404, "no such request", "approval/" + id);
            const auto approver = c.d.iam.approver_permission(a->permission_id);
            if (!approver || !c.can(*approver, a->org_unit_id)) {
                return c.deny(approver.value_or("approval.decide"),
                              403,
                              "missing approver permission",
                              "approval/" + id);
            }
            if (a->requested_by == c.who.user_id) {
                return c.deny(*approver,
                              403,
                              "four-eyes: the maker cannot decide their own request",
                              "approval/" + id);
            }
            if (!c.d.iam.decide(id, c.who.user_id, decision == "approve", reason)) {
                return c.deny(
                    *approver, 409, "request is not pending (or expired)", "approval/" + id);
            }
            c.audit(*approver,
                    decision == "approve" ? "APPROVED" : "REJECTED",
                    200,
                    reason,
                    "approval/" + id,
                    {},
                    nullptr,
                    nullptr,
                    id);
            if (decision == "reject")
                return json_resp(200, json{{"status", "REJECTED"}});
            // Execute under the approver's session; the result lands on the request and in the
            // audit trail.
            const auto [ok, result] = execute(c, *a);
            c.d.iam.mark_executed(id, ok, result);
            c.audit(a->permission_id,
                    ok ? "ALLOWED" : "ERROR",
                    ok ? 200 : 502,
                    "executed after approval",
                    a->target_ref,
                    {},
                    nullptr,
                    result,
                    id);
            return json_resp(ok ? 200 : 502,
                             json{{"status", ok ? "EXECUTED" : "FAILED"}, {"result", result}});
        }));

    // ============================== customer onboarding =========================================

    server.add_route(
        "POST",
        "/api/provisioning/customerOrder",
        api(d, "/api/provisioning/customerOrder", "customer_order:create", [](Ctx& c) {
            constexpr const char* kPerm = "customer_order:create";
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            auto body = parse_body(c.req);
            if (!body)
                return c.deny(kPerm, 400, "body is not a JSON object");
            const std::string supi = body->value("supi", "");
            if (!is_safe_id(supi))
                return c.deny(kPerm, 400, "supi missing or malformed");
            const std::string client_key = body->value("idempotencyKey", "");
            if (!client_key.empty() && !is_safe_id(client_key)) {
                return c.deny(kPerm, 400, "idempotencyKey malformed", {}, supi);
            }
            // Keys are namespaced per org unit, so a key typed in shop B can never resume (and so
            // read) shop A's order. The provisioning order id is "ord-<key>".
            (*body)["idempotencyKey"] =
                c.who.active_unit + "." + (client_key.empty() ? digits(supi) : client_key);
            const auto claim = c.d.iam.claim_customer(supi, c.who.active_unit, c.who.user_id);
            if (claim == IamStore::Claim::OtherUnit) {
                return c.deny(
                    kPerm, 409, "this subscriber is not available to your unit", {}, supi);
            }
            const auto rules = c.d.iam.field_rules("customer_order");
            auto secrets = secret_values(*body, rules);
            // Audited BEFORE forwarding: an unaudited onboarding cannot happen.
            c.audit(kPerm,
                    "ALLOWED",
                    0,
                    "decision",
                    "customerOrder",
                    supi,
                    nullptr,
                    strip_secrets(*body, rules));
            auto r =
                c.upstream("POST",
                           c.d.config.provisioning_base_url + kProvisioningRoot + "/customerOrder",
                           body->dump());
            body.reset(); // drop the only parsed copy of the keys now
            if (!r) {
                if (claim == IamStore::Claim::Claimed)
                    c.d.iam.release_customer(supi, c.who.active_unit);
                c.audit(kPerm, "ERROR", 502, "provisioning unreachable", "customerOrder", supi);
                return problem(502, "Bad Gateway", "provisioning unreachable");
            }
            json resp;
            try {
                resp = json::parse(r->body);
            } catch (const std::exception&) {
                resp = json::object();
            }
            const std::string order_id = resp.is_object() ? resp.value("orderId", "") : "";
            if (!order_id.empty()) {
                c.d.iam.record_order(order_id, supi, c.who.active_unit, c.who.user_id);
            } else if ((r->status == 400 || r->status == 409) &&
                       claim == IamStore::Claim::Claimed) {
                c.d.iam.release_customer(supi, c.who.active_unit); // rejected: nothing written
            }
            c.audit(kPerm,
                    r->status < 300 ? "ALLOWED" : "ERROR",
                    static_cast<int>(r->status),
                    "result",
                    order_id.empty() ? "customerOrder" : "customerOrder/" + order_id,
                    supi,
                    nullptr,
                    mask_pii(resp, {}, {}, secrets));
            const auto shown = mask_pii(resp,
                                        c.d.iam.field_rules("customer_order_response"),
                                        {supi, digits(supi)},
                                        secrets);
            secrets.clear();
            return json_resp(static_cast<int>(r->status), shown);
        }));

    // ADR-0876: change, suspend, resume or end the service of a customer of this unit.
    server.add_route(
        "POST",
        "/api/provisioning/customerChange",
        api(d, "/api/provisioning/customerChange", "customer_order:create", [](Ctx& c) {
            constexpr const char* kPerm = "customer_order:create";
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            auto body = parse_body(c.req);
            if (!body)
                return c.deny(kPerm, 400, "body is not a JSON object");
            const std::string supi = body->value("supi", "");
            if (!is_safe_id(supi))
                return c.deny(kPerm, 400, "supi missing or malformed");
            const std::string client_key = body->value("idempotencyKey", "");
            if (!is_safe_id(client_key)) {
                return c.deny(kPerm, 400, "idempotencyKey missing or malformed", {}, supi);
            }
            const auto owner = c.d.iam.customer_owner(supi);
            // Unknown and another unit's look identical, as for the orders below.
            if (!owner || *owner != c.who.active_unit) {
                return c.deny(kPerm, 404, "no such customer in the caller's unit", {}, supi);
            }
            // ADR-1006: the members of a shared product are customers of this unit too.
            if (const auto members = body->find("members"); members != body->end()) {
                if (!members->is_array() || members->size() > 1000) {
                    return c.deny(kPerm, 400, "members missing or malformed", {}, supi);
                }
                for (const auto& member : *members) {
                    if (!member.is_string() || !is_safe_id(member.get<std::string>())) {
                        return c.deny(kPerm, 400, "members missing or malformed", {}, supi);
                    }
                    const auto theirs = c.d.iam.customer_owner(member.get<std::string>());
                    if (!theirs || *theirs != c.who.active_unit) {
                        return c.deny(kPerm,
                                      404,
                                      "no such member in the caller's unit",
                                      {},
                                      member.get<std::string>());
                    }
                }
            }
            (*body)["idempotencyKey"] = c.who.active_unit + "." + client_key;
            c.audit(kPerm, "ALLOWED", 0, "decision", "customerChange", supi, nullptr, *body);
            const auto r =
                c.upstream("POST",
                           c.d.config.provisioning_base_url + kProvisioningRoot + "/customerChange",
                           body->dump());
            if (!r) {
                c.audit(kPerm, "ERROR", 502, "provisioning unreachable", "customerChange", supi);
                return problem(502, "Bad Gateway", "provisioning unreachable");
            }
            auto resp = json::parse(r->body, nullptr, false);
            if (!resp.is_object())
                resp = json::object();
            const std::string order_id = resp.value("orderId", "");
            if (!order_id.empty()) {
                c.d.iam.record_order(order_id, supi, c.who.active_unit, c.who.user_id);
            }
            c.audit(kPerm,
                    r->status < 300 ? "ALLOWED" : "ERROR",
                    static_cast<int>(r->status),
                    "result",
                    order_id.empty() ? "customerChange" : "customerOrder/" + order_id,
                    supi,
                    nullptr,
                    mask_pii(resp, {}, {}, {}));
            return json_resp(static_cast<int>(r->status),
                             mask_pii(resp,
                                      c.d.iam.field_rules("customer_order_response"),
                                      {supi, digits(supi)}));
        }));

    // ADR-1006: what is left of the amounts that a customer's products include.
    server.add_route(
        "GET",
        "/api/provisioning/included/{supi}",
        api(d, "/api/provisioning/included/{supi}", "customer_order:read", [](Ctx& c) {
            constexpr const char* kPerm = "customer_order:read";
            const auto& supi = c.req.path_params.at("supi");
            if (!is_safe_id(supi))
                return c.deny(kPerm, 400, "invalid supi");
            const auto owner = c.d.iam.customer_owner(supi);
            if (!owner || !c.can(kPerm, *owner)) {
                return c.deny(kPerm, 404, "no such customer in the caller's scope", {}, supi);
            }
            c.audit(kPerm, "ALLOWED", 0, "decision", "included", supi);
            const auto r = c.upstream(
                "GET", c.d.config.provisioning_base_url + kProvisioningRoot + "/included/" + supi);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            const auto resp = json::parse(r->body, nullptr, false);
            return json_resp(static_cast<int>(r->status),
                             resp.is_discarded() ? json::array() : resp);
        }));

    // ADR-0987: the limits of a company's departments and employees. An employee's number stays
    // readable: the operator sets the limit for that number, and every call is in the trail.
    server.add_route(
        "POST",
        "/api/provisioning/companyLimit",
        api(d, "/api/provisioning/companyLimit", "company_limit:manage", [](Ctx& c) {
            constexpr const char* kPerm = "company_limit:manage";
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            const auto body = parse_body(c.req);
            if (!body)
                return c.deny(kPerm, 400, "body is not a JSON object");
            const std::string company = string_member(*body, "company");
            const std::string party = string_member(*body, "party");
            if (!is_safe_id(company) || !is_safe_id(party)) {
                return c.deny(kPerm, 400, "company or party missing or malformed");
            }
            c.audit(
                kPerm, "ALLOWED", 0, "decision", "companyLimit/" + company, party, nullptr, *body);
            const auto r =
                c.upstream("POST",
                           c.d.config.provisioning_base_url + kProvisioningRoot + "/companyLimit",
                           body->dump());
            c.audit(kPerm,
                    r && r->status < 300 ? "ALLOWED" : "ERROR",
                    r ? static_cast<int>(r->status) : 502,
                    "result",
                    "companyLimit/" + company,
                    party);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            const auto resp = json::parse(r->body, nullptr, false);
            return json_resp(static_cast<int>(r->status),
                             resp.is_discarded() ? json::object() : resp);
        }));

    server.add_route(
        "GET",
        "/api/provisioning/companyLimit/{company}",
        api(d, "/api/provisioning/companyLimit/{company}", "company_limit:manage", [](Ctx& c) {
            constexpr const char* kPerm = "company_limit:manage";
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            const auto& company = c.req.path_params.at("company");
            if (!is_safe_id(company))
                return c.deny(kPerm, 400, "invalid company");
            c.audit(kPerm, "ALLOWED", 0, "decision", "companyLimit/" + company);
            const auto r = c.upstream("GET",
                                      c.d.config.provisioning_base_url + kProvisioningRoot +
                                          "/companyLimit/" + company);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            const auto resp = json::parse(r->body, nullptr, false);
            return json_resp(static_cast<int>(r->status),
                             resp.is_discarded() ? json::object() : resp);
        }));

    // ADR-1043: what the network knows about a customer, a slice or itself (ADR-1003), and how a
    // charge came about (ADR-0867). Both are the CHF's own.
    const auto charging = [](Ctx& c,
                             const char* perm,
                             const char* method,
                             const std::string& path,
                             const json& body) {
        const auto ref = "chf" + path;
        const auto reason = url_decode(header(c.req, "x-oam-reason"));
        if (c.d.chf_token == nullptr)
            return problem(503, "Service Unavailable", "chf_base_url is not set");
        const auto token = c.d.chf_token->get_bearer_token();
        if (!token.has_value()) {
            spdlog::warn("oam-gui-bff: no token for the CHF: {}", token.error());
            return problem(502, "Bad Gateway", "no token for the CHF");
        }
        c.audit(perm, "ALLOWED", 0, reason.empty() ? "decision" : reason, ref, {}, nullptr, body);
        const auto r = c.upstream(method,
                                  c.d.config.chf_base_url + "/chf-admin/v1" + path,
                                  body.is_null() ? std::string() : body.dump(),
                                  *token);
        c.audit(perm,
                r && r->status < 300 ? "ALLOWED" : "ERROR",
                r ? static_cast<int>(r->status) : 502,
                "result",
                ref);
        if (!r)
            return problem(502, "Bad Gateway", "the CHF does not answer");
        const auto resp = json::parse(r->body, nullptr, false);
        return json_resp(r->status == 204 ? 200 : static_cast<int>(r->status),
                         resp.is_discarded() ? json::object() : resp);
    };
    server.add_route(
        "GET",
        "/api/charging/facts/{subject}",
        api(d, "/api/charging/facts/{subject}", "charging_fact:read", [charging](Ctx& c) {
            constexpr const char* kPerm = "charging_fact:read";
            const auto& subject = c.req.path_params.at("subject");
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            if (!is_safe_id(subject))
                return c.deny(kPerm, 400, "invalid subject");
            return charging(c, kPerm, "GET", "/facts/" + subject, nullptr);
        }));
    server.add_route(
        "POST",
        "/api/charging/facts/{subject}/{fact}",
        api(d, "/api/charging/facts/{subject}/{fact}", "charging_fact:set", [charging](Ctx& c) {
            constexpr const char* kPerm = "charging_fact:set";
            const auto& subject = c.req.path_params.at("subject");
            const auto& fact = c.req.path_params.at("fact");
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            const auto body = parse_body(c.req);
            if (!is_safe_id(subject) || !is_safe_id(fact) || !body || !body->contains("value"))
                return c.deny(kPerm, 400, "invalid subject, fact or value");
            if (header(c.req, "x-oam-reason").empty()) // it changes what somebody pays
                return c.deny(kPerm, 400, "a reason (x-oam-reason) is required");
            return charging(c, kPerm, "PUT", "/facts/" + subject + "/" + fact, *body);
        }));
    server.add_route("GET",
                     "/api/charging/charges/{ref}",
                     api(d, "/api/charging/charges/{ref}", "charge:read", [charging](Ctx& c) {
                         constexpr const char* kPerm = "charge:read";
                         const auto& ref = c.req.path_params.at("ref");
                         if (!c.can(kPerm, c.who.active_unit))
                             return c.deny(kPerm, 403, "missing permission");
                         if (!is_safe_id(ref))
                             return c.deny(kPerm, 400, "invalid reference");
                         return charging(c, kPerm, "GET", "/charges/" + ref, nullptr);
                     }));

    // ADR-1065: what a customer agrees to. What was recorded, by whom and when is in the trail.
    const auto consent_call = [](Ctx& c, const std::string& supi, const json& body) {
        constexpr const char* kPerm = "customer_consent:manage";
        if (!c.can(kPerm, c.who.active_unit))
            return c.deny(kPerm, 403, "missing permission");
        if (!is_safe_id(supi))
            return c.deny(kPerm, 400, "supi missing or malformed");
        c.audit(kPerm, "ALLOWED", 0, "decision", "consent/" + supi, supi, nullptr, body);
        const bool read = body.is_null();
        const auto r = c.upstream(read ? "GET" : "POST",
                                  c.d.config.provisioning_base_url + kProvisioningRoot +
                                      "/consent" + (read ? "/" + supi : std::string()),
                                  read ? std::string() : body.dump());
        c.audit(kPerm,
                r && r->status < 300 ? "ALLOWED" : "ERROR",
                r ? static_cast<int>(r->status) : 502,
                "result",
                "consent/" + supi,
                supi);
        if (!r)
            return problem(502, "Bad Gateway", "provisioning unreachable");
        const auto resp = json::parse(r->body, nullptr, false);
        return json_resp(static_cast<int>(r->status), resp.is_discarded() ? json::object() : resp);
    };
    server.add_route(
        "POST",
        "/api/provisioning/consent",
        api(d, "/api/provisioning/consent", "customer_consent:manage", [consent_call](Ctx& c) {
            const auto body = parse_body(c.req);
            if (!body)
                return c.deny("customer_consent:manage", 400, "body is not a JSON object");
            return consent_call(c, string_member(*body, "supi"), *body);
        }));
    server.add_route("GET",
                     "/api/provisioning/consent/{supi}",
                     api(d,
                         "/api/provisioning/consent/{supi}",
                         "customer_consent:manage",
                         [consent_call](Ctx& c) {
                             return consent_call(c, c.req.path_params.at("supi"), nullptr);
                         }));

    // ADR-1110: what one subscriber has in the UDR.
    server.add_route(
        "GET",
        "/api/provisioning/subscriber/{supi}",
        api(d, "/api/provisioning/subscriber/{supi}", "subscriber_data:read", [](Ctx& c) {
            constexpr const char* kPerm = "subscriber_data:read";
            const auto& supi = c.req.path_params.at("supi");
            if (!c.can(kPerm, c.who.active_unit))
                return c.deny(kPerm, 403, "missing permission");
            if (!is_safe_id(supi))
                return c.deny(kPerm, 400, "supi missing or malformed");
            const auto r = c.upstream("GET",
                                      c.d.config.provisioning_base_url + kProvisioningRoot +
                                          "/subscriber/" + supi,
                                      {});
            const auto status = r ? static_cast<int>(r->status) : 502;
            c.audit(
                kPerm, status < 300 ? "ALLOWED" : "ERROR", status, {}, "subscriber/" + supi, supi);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            const auto resp = json::parse(r->body, nullptr, false);
            return json_resp(status, resp.is_discarded() ? json::object() : resp);
        }));

    // ADR-1112: the business tables of the functions (the devices of the EIR, for example), which
    // node-config keeps. Who changed which row is there too, with what was in it before.
    const auto table_call = [](Ctx& c,
                               const char* perm,
                               const std::string& method,
                               const std::string& path,
                               const json& body,
                               const std::string& reason = {}) {
        if (!c.can(perm, c.who.active_unit))
            return c.deny(perm, 403, "missing permission", "tables" + path);
        auto* const central = c.d.configs.central();
        if (central == nullptr)
            return problem(503, "Service Unavailable", "there is no node-config service");
        const auto got = central->ask(method, path, body);
        const auto status = got.status == 0 ? 502 : static_cast<int>(got.status);
        c.audit(perm, status < 300 ? "ALLOWED" : "ERROR", status, reason, "tables" + path);
        if (status == 502)
            return problem(502, "Bad Gateway", "node-config does not answer");
        return json_resp(status, got.body.is_discarded() ? json::object() : got.body);
    };
    const auto table_path = [](Ctx& c) -> std::optional<std::string> {
        const auto& node = c.req.path_params.at("node");
        const auto& table = c.req.path_params.at("table");
        if (!is_safe_id(node) || !is_safe_id(table) || is_li(node))
            return std::nullopt;
        return "/" + node + "/tables/" + table;
    };
    server.add_route(
        "GET", "/api/tables", api(d, "/api/tables", "function_table:read", [table_call](Ctx& c) {
            return table_call(c, "function_table:read", "GET", "/-/tables", nullptr);
        }));
    server.add_route("POST",
                     "/api/tables/{node}/{table}/rows",
                     api(d,
                         "/api/tables/{node}/{table}/rows",
                         "function_table:read",
                         [table_call, table_path](Ctx& c) {
                             const auto path = table_path(c);
                             auto body = parse_body(c.req);
                             if (!path || !body)
                                 return c.deny("function_table:read", 400, "invalid table or body");
                             // Never what the browser says (ADR-1114).
                             (*body)["personal"] = c.can("personal_data:read", c.who.active_unit);
                             return table_call(
                                 c, "function_table:read", "POST", *path + "/rows", *body);
                         }));
    server.add_route("GET",
                     "/api/tables/{node}/{table}/history",
                     api(d,
                         "/api/tables/{node}/{table}/history",
                         "function_table:read",
                         [table_call, table_path](Ctx& c) {
                             const auto path = table_path(c);
                             if (!path)
                                 return c.deny("function_table:read", 400, "invalid table");
                             return table_call(
                                 c, "function_table:read", "GET", *path + "/history", nullptr);
                         }));
    server.add_route("POST",
                     "/api/tables/{node}/{table}",
                     api(d,
                         "/api/tables/{node}/{table}",
                         "function_table:change",
                         [table_call, table_path](Ctx& c) {
                             constexpr const char* kPerm = "function_table:change";
                             const auto path = table_path(c);
                             auto body = parse_body(c.req);
                             const auto reason = url_decode(header(c.req, "x-oam-reason"));
                             if (!path || !body)
                                 return c.deny(kPerm, 400, "invalid table or body");
                             if (reason.empty())
                                 return c.deny(kPerm, 400, "a reason (x-oam-reason) is required");
                             (*body)["by"] = c.who.username; // never what the browser says
                             (*body)["reason"] = reason;
                             return table_call(c, kPerm, "POST", *path, *body, reason);
                         }));

    // ADR-1043: purses (ADR-1002). Who takes part is in the trail, as with the limits of a company.
    const auto purse_call =
        [](Ctx& c, const char* method, const std::string& path, const json& body) {
            constexpr const char* kPerm = "purse:manage";
            c.audit(kPerm, "ALLOWED", 0, "decision", "purse" + path, {}, nullptr, body);
            const auto r =
                c.upstream(method,
                           c.d.config.provisioning_base_url + kProvisioningRoot + "/purse" + path,
                           body.is_null() ? std::string() : body.dump());
            c.audit(kPerm,
                    r && r->status < 300 ? "ALLOWED" : "ERROR",
                    r ? static_cast<int>(r->status) : 502,
                    "result",
                    "purse" + path);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            const auto resp = json::parse(r->body, nullptr, false);
            return json_resp(static_cast<int>(r->status),
                             resp.is_discarded() ? json::object() : resp);
        };
    server.add_route("POST",
                     "/api/provisioning/purse",
                     api(d, "/api/provisioning/purse", "purse:manage", [purse_call](Ctx& c) {
                         if (!c.can("purse:manage", c.who.active_unit))
                             return c.deny("purse:manage", 403, "missing permission");
                         const auto body = parse_body(c.req);
                         if (!body || !is_safe_id(string_member(*body, "purse")))
                             return c.deny("purse:manage", 400, "purse missing or malformed");
                         return purse_call(c, "POST", "", *body);
                     }));
    server.add_route(
        "GET",
        "/api/provisioning/purse/{purse}",
        api(d, "/api/provisioning/purse/{purse}", "purse:manage", [purse_call](Ctx& c) {
            const auto& purse = c.req.path_params.at("purse");
            if (!c.can("purse:manage", c.who.active_unit))
                return c.deny("purse:manage", 403, "missing permission");
            if (!is_safe_id(purse))
                return c.deny("purse:manage", 400, "invalid purse");
            return purse_call(c, "GET", "/" + purse, nullptr);
        }));
    for (const auto* route : {"/api/provisioning/purse/{purse}/close",
                              "/api/provisioning/purse/{purse}/confirm",
                              "/api/provisioning/purse/{purse}/members"}) {
        const std::string what = std::string(route).substr(std::string(route).rfind('/'));
        server.add_route("POST", route, api(d, route, "purse:manage", [purse_call, what](Ctx& c) {
                             const auto& purse = c.req.path_params.at("purse");
                             if (!c.can("purse:manage", c.who.active_unit))
                                 return c.deny("purse:manage", 403, "missing permission");
                             const auto body = parse_body(c.req);
                             if (!is_safe_id(purse) || !body)
                                 return c.deny("purse:manage", 400, "invalid purse or body");
                             return purse_call(c, "POST", "/" + purse + what, *body);
                         }));
    }

    server.add_route(
        "GET",
        "/api/provisioning/customerOrder/{id}",
        api(d, "/api/provisioning/customerOrder/{id}", "customer_order:read", [](Ctx& c) {
            constexpr const char* kPerm = "customer_order:read";
            const auto& id = c.req.path_params.at("id");
            if (!is_safe_id(id))
                return c.deny(kPerm, 400, "invalid order id");
            const auto owner = c.d.iam.order_owner(id);
            // Unknown and out-of-scope look identical (404): no existence oracle across shops.
            if (!owner || !c.can(kPerm, owner->first)) {
                return c.deny(kPerm,
                              404,
                              owner ? "order outside the caller's scope"
                                    : "order not created through the GUI",
                              "customerOrder/" + id,
                              owner ? owner->second : std::string());
            }
            const std::string unmask_reason = url_decode(header(c.req, "x-oam-unmask-reason"));
            if (!unmask_reason.empty() && !c.can("pii:unmask", owner->first)) {
                return c.deny(
                    "pii:unmask", 403, "missing permission", "customerOrder/" + id, owner->second);
            }
            c.audit(kPerm, "ALLOWED", 0, "decision", "customerOrder/" + id, owner->second);
            if (!unmask_reason.empty()) {
                c.audit("pii:unmask",
                        "ALLOWED",
                        0,
                        unmask_reason,
                        "customerOrder/" + id,
                        owner->second);
            }
            const auto r = c.upstream("GET",
                                      c.d.config.provisioning_base_url + kProvisioningRoot +
                                          "/customerOrder/" + id);
            if (!r)
                return problem(502, "Bad Gateway", "provisioning unreachable");
            json resp;
            try {
                resp = json::parse(r->body);
            } catch (const std::exception&) {
                resp = json::object();
            }
            if (unmask_reason.empty()) {
                resp = mask_pii(resp,
                                c.d.iam.field_rules("customer_order_response"),
                                {owner->second, digits(owner->second)});
            }
            return json_resp(static_cast<int>(r->status), resp);
        }));

    // ============================== NF configuration ============================================

    server.add_route("GET", "/api/config", api(d, "/api/config", "nf_config:read", [](Ctx& c) {
                         if (!c.d.iam.allowed_anywhere(c.who.user_id, "nf_config:read")) {
                             return c.deny("nf_config:read", 403, "missing permission");
                         }
                         c.audit("nf_config:read", "ALLOWED", 200, {}, "config");
                         json out = json::array();
                         for (const auto& nf : c.d.configs.components()) {
                             if (c.d.configs.editable(nf) && !is_li(nf))
                                 out.push_back(nf);
                         }
                         return json_resp(200, json{{"editable", out}});
                     }));

    server.add_route(
        "GET", "/api/config/{nf}", api(d, "/api/config/{nf}", "nf_config:read", [](Ctx& c) {
            const auto& nf = c.req.path_params.at("nf");
            const auto* const perm = read_permission(nf);
            if (!c.d.iam.allowed_anywhere(c.who.user_id, perm)) {
                return c.deny(perm, 403, "missing permission", "config/" + nf);
            }
            const auto schema = c.d.configs.schema(nf);
            const auto now = c.d.configs.current(nf);
            if (!schema || !now)
                return c.deny(perm, 404, "unknown component");
            const bool central = c.d.configs.central() != nullptr;
            const auto shown = NfConfigManager::mask(*schema, now->content);
            auto versions = c.d.iam.config_versions(nf);
            if (versions.empty() && (!central || now->version)) {
                // Baseline: what the node started with becomes version 1 (created_by NULL).
                const int v = c.d.iam.add_config_version(
                    nf, central ? shown : now->content, "", "", "initial settings");
                c.d.iam.mark_config_applied(nf, v);
                versions = c.d.iam.config_versions(nf);
            }
            c.audit(perm, "ALLOWED", 200, {}, "config/" + nf);
            json vs = json::array();
            for (const auto& v : versions) {
                vs.push_back({{"version", v.version},
                              {"createdBy", v.created_by},
                              {"createdAt", v.created_at},
                              {"appliedAt", v.applied_at},
                              {"comment", v.comment},
                              {"sha256", v.content_sha256},
                              {"restartRequired", v.restart_required}});
            }
            const bool started = !central || now->version.has_value();
            return json_resp(200,
                             json{{"nf", nf},
                                  {"editable", started && c.d.configs.editable(nf)},
                                  {"started", started},
                                  {"apply", schema->value("x-apply", "restart")},
                                  {"content", shown},
                                  {"versions", vs}});
        }));

    // Change or rollback: both become a maker-checker request carrying the full new content.
    const auto propose = [](Ctx& c,
                            const std::string& nf,
                            const std::function<json(const json&)>& edit,
                            const std::string& reason,
                            const std::string& comment) -> Response {
        const char* const kPerm = change_permission(nf);
        if (!c.d.iam.allowed_anywhere(c.who.user_id, kPerm)) {
            return c.deny(kPerm, 403, "missing permission", "config/" + nf);
        }
        if (!c.d.configs.editable(nf)) {
            return c.deny(
                kPerm, 403, "component not enabled for GUI configuration", "config/" + nf);
        }
        const auto schema = c.d.configs.schema(nf);
        const auto now = c.d.configs.current(nf);
        if (!schema || !now)
            return c.deny(kPerm, 404, "unknown component", "config/" + nf);
        if (c.d.configs.central() != nullptr && !now->version)
            return c.deny(kPerm, 409, "this node has never started", "config/" + nf);
        if (reason.empty())
            return c.deny(kPerm, 400, "a change reason is required", "config/" + nf);
        json proposed;
        try {
            proposed = NfConfigManager::unmask_unchanged(*schema, edit(now->content), now->content);
        } catch (const std::invalid_argument& e) {
            return c.deny(kPerm, 400, e.what(), "config/" + nf);
        }
        if (c.d.configs.central() != nullptr) {
            for (const auto& [key, value] : now->content.items()) {
                if (nf_config::is_local(key) && proposed.value(key, json()) != value) {
                    return c.deny(kPerm,
                                  409,
                                  key + " is an address of the node itself: change it in its file",
                                  "config/" + nf);
                }
            }
        }
        if (const auto locked = NfConfigManager::locked_changes(*schema, proposed, now->content);
            !locked.empty()) {
            return c.deny(kPerm, 403, "locked setting: " + locked.front(), "config/" + nf);
        }
        const auto errs = NfConfigManager::validate(*schema, proposed);
        if (!errs.empty()) {
            c.audit(kPerm, "DENIED", 400, "schema validation failed", "config/" + nf);
            return json_resp(
                400, json{{"title", "Bad Request"}, {"status", 400}, {"validationErrors", errs}});
        }
        if (proposed == now->content)
            return c.deny(kPerm, 409, "no change", "config/" + nf);
        json payload{{"nf", nf}, {"content", proposed}, {"comment", comment}};
        if (now->version)
            payload["version"] = *now->version;
        const auto id =
            c.d.iam.create_approval(kPerm, c.who.active_unit, nf, payload, reason, c.who.user_id);
        c.audit(kPerm,
                "PENDING_APPROVAL",
                202,
                reason,
                "config/" + nf,
                {},
                NfConfigManager::mask(*schema, now->content),
                NfConfigManager::mask(*schema, proposed),
                id);
        return json_resp(202, json{{"approvalRequestId", id}, {"status", "PENDING"}});
    };

    server.add_route("POST",
                     "/api/config/{nf}",
                     api(d, "/api/config/{nf}", "nf_config:change", [propose](Ctx& c) {
                         const auto body = parse_body(c.req);
                         if (!body || !body->contains("content") ||
                             !(*body)["content"].is_object()) {
                             return c.deny("nf_config:change", 400, "content object required");
                         }
                         return propose(
                             c,
                             c.req.path_params.at("nf"),
                             [&](const json&) { return body->at("content"); },
                             body->value("reason", ""),
                             body->value("comment", ""));
                     }));

    server.add_route("POST",
                     "/api/config/{nf}/rollback",
                     api(d, "/api/config/{nf}/rollback", "nf_config:change", [propose](Ctx& c) {
                         const auto& nf = c.req.path_params.at("nf");
                         const auto body = parse_body(c.req);
                         if (!body || !body->contains("version") ||
                             !body->at("version").is_number_integer()) {
                             return c.deny("nf_config:change", 400, "version required");
                         }
                         const int v = body->at("version").get<int>();
                         const auto content = c.d.iam.config_version(nf, v);
                         if (!content)
                             return c.deny("nf_config:change", 404, "no such version");
                         return propose(
                             c,
                             nf,
                             [&](const json&) { return *content; },
                             body->value("reason", ""),
                             "rollback to version " + std::to_string(v));
                     }));

    // ============================== nodes (ADR-1022) ============================================

    // Every node: what runs, since when, with which settings, and whether its databases answer it.
    server.add_route("GET", "/api/nodes", api(d, "/api/nodes", "node_status:read", [](Ctx& c) {
                         constexpr const char* kPerm = "node_status:read";
                         if (!c.d.iam.allowed_anywhere(c.who.user_id, kPerm))
                             return c.deny(kPerm, 403, "missing permission", "nodes");
                         const bool li = c.d.iam.allowed_anywhere(c.who.user_id, "li_config:read");
                         json nodes = json::array();
                         bool answers = false;
                         if (auto* const central = c.d.configs.central()) {
                             auto got = central->ask("GET", "");
                             answers = got.status == 200 && got.body.is_array();
                             if (answers)
                                 nodes = std::move(got.body);
                         }
                         std::set<std::string> known;
                         json out = json::array();
                         for (auto& node : nodes) {
                             const auto name = node.at("node").get<std::string>();
                             known.insert(name);
                             if (is_li(name) && !li)
                                 continue;
                             const auto schema = c.d.configs.schema(name);
                             described(node, schema);
                             out.push_back(std::move(node));
                         }
                         for (const auto& name : c.d.configs.components()) {
                             if (known.contains(name) || (is_li(name) && !li))
                                 continue;
                             json node{{"node", name},
                                       {"component", name},
                                       {"version", nullptr},
                                       {"instances", json::array()}};
                             described(node, c.d.configs.schema(name));
                             out.push_back(std::move(node));
                         }
                         // Not in the audit trail, only in the access log: every open screen asks
                         // each ten seconds, and no customer and no setting is in it.
                         return json_resp(200,
                                          json{{"central", c.d.configs.central() != nullptr},
                                               {"answers", answers},
                                               {"nodes", out}});
                     }));

    server.add_route("GET",
                     "/api/nodes/{node}/databases",
                     api(d, "/api/nodes/{node}/databases", "nf_config:read", [](Ctx& c) {
                         const auto& node = c.req.path_params.at("node");
                         const auto* const perm = read_permission(node);
                         if (!c.d.iam.allowed_anywhere(c.who.user_id, perm))
                             return c.deny(perm, 403, "missing permission", "databases/" + node);
                         const auto now = c.d.configs.current(node);
                         if (!now)
                             return c.deny(perm, 404, "unknown component");
                         json out = json::array();
                         for (const auto& db : stores_of(now->content))
                             out.push_back(shown(db));
                         if (const auto kept = settings_store(c.d, node))
                             out.push_back(shown(*kept));
                         c.audit(perm, "ALLOWED", 200, {}, "databases/" + node);
                         return json_resp(
                             200,
                             json{{"node", node},
                                  {"editable",
                                   c.d.configs.editable(node) &&
                                       (c.d.configs.central() == nullptr || now->version)},
                                  {"databases", out}});
                     }));

    // Who changed which setting (ADR-1053). node-config names a secret without its value.
    server.add_route("GET",
                     "/api/nodes/{node}/history",
                     api(d, "/api/nodes/{node}/history", "nf_config:read", [](Ctx& c) {
                         const auto& node = c.req.path_params.at("node");
                         const auto* const perm = read_permission(node);
                         if (!c.d.iam.allowed_anywhere(c.who.user_id, perm))
                             return c.deny(perm, 403, "missing permission", "history/" + node);
                         auto* const central = c.d.configs.central();
                         if (central == nullptr || !c.d.configs.schema(node))
                             return c.deny(perm, 404, "no history of this node");
                         auto got = central->ask("GET", "/" + node + "/history");
                         if (got.status == 404)
                             return c.deny(perm, 404, "no history of this node");
                         if (got.status != 200 || !got.body.is_object())
                             return c.deny(perm, 502, "node-config does not answer");
                         c.audit(perm, "ALLOWED", 200, {}, "history/" + node);
                         return json_resp(200, got.body);
                     }));

    // ADR-1069: each database and event bus once, with the functions that use it.
    server.add_route(
        "GET", "/api/databases", api(d, "/api/databases", "nf_config:read", [](Ctx& c) {
            constexpr const char* kPerm = "nf_config:read";
            if (!c.d.iam.allowed_anywhere(c.who.user_id, kPerm))
                return c.deny(kPerm, 403, "missing permission", "databases");
            const bool li = c.d.iam.allowed_anywhere(c.who.user_id, "li_config:read");
            std::map<std::string, json> found;
            for (const auto& node : c.d.configs.components()) {
                if (is_li(node) && !li)
                    continue;
                const auto now = c.d.configs.current(node);
                if (!now)
                    continue;
                for (const auto& db : stores_of(now->content)) {
                    auto& one = found[db.kind + " " + db.host + " " + std::to_string(db.port) +
                                      " " + (db.kind == "Kafka" ? "" : db.name)];
                    if (one.is_null()) {
                        one = shown(db);
                        one["node"] = node;
                        one["usedBy"] = json::array();
                    }
                    if (one["usedBy"].empty() || one["usedBy"].back() != node)
                        one["usedBy"].push_back(node);
                }
            }
            json out = json::array();
            if (const auto kept = settings_store(c.d, "node-config")) {
                auto one = shown(*kept);
                one["node"] = "node-config";
                one["usedBy"] = json::array();
                for (const auto& node : c.d.configs.components()) {
                    if (!is_li(node) || li)
                        one["usedBy"].push_back(node);
                }
                out.push_back(std::move(one));
            }
            for (auto& [_, one] : found)
                out.push_back(std::move(one));
            c.audit(kPerm, "ALLOWED", 200, {}, "databases");
            return json_resp(200, json{{"databases", std::move(out)}});
        }));

    // ADR-1068: a database as its administrator sees it, and ADR-1069: how hard it works. Read
    // only, and never a row of a table nor a message.
    const auto look = [](Ctx& c, const std::string& part, const std::string& table) {
        const auto& node = c.req.path_params.at("node");
        const auto& setting = c.req.path_params.at("setting");
        const auto what = "database/" + node + "/" + setting + (part.empty() ? "" : "/" + part) +
                          (table.empty() ? "" : "/" + table);
        const auto* const perm = read_permission(node);
        if (!c.d.iam.allowed_anywhere(c.who.user_id, perm))
            return c.deny(perm, 403, "missing permission", what);
        const auto now = c.d.configs.current(node);
        auto all = now ? stores_of(now->content) : std::vector<nf_config::Database>{};
        const bool of_settings = setting == kSettingsStore;
        if (const auto kept = of_settings ? settings_store(c.d, node) : std::nullopt)
            all.push_back(*kept);
        const auto it = std::ranges::find(all, setting, &nf_config::Database::setting);
        if (it == all.end())
            return c.deny(perm, 404, "no such database", what);
        const auto& own = c.d.config.own_database_url;
        try {
            json out;
            if (it->kind == "Kafka") {
                if (part != "tables")
                    out = event_bus_overview(*it);
            } else if (part == "pulse") {
                out = database_pulse(*it, now->content, own);
            } else if (part == "load") {
                out = database_load(*it, now->content, own);
            } else if (of_settings && part == "tables" &&
                       !is_settings_of(table.substr(0, table.find('.')), node)) {
                out = nullptr;
            } else if (part == "tables") {
                out = database_table(*it, now->content, own, table);
            } else {
                out = database_overview(*it, now->content, own);
                if (of_settings) { // those of the other functions are on their own pages
                    json tables = json::array();
                    for (auto& one : out["tables"]) {
                        if (is_settings_of(one.at("schema").get<std::string>(), node))
                            tables.push_back(std::move(one));
                    }
                    out["tables"] = std::move(tables);
                }
            }
            if (out.is_null())
                return c.deny(perm, 404, "no such table", what);
            // An open chart asks every few seconds; that is in the access log only.
            if (part != "pulse")
                c.audit(perm, "ALLOWED", 200, {}, what);
            return json_resp(200, out);
        } catch (const DatabaseUnavailable& e) {
            c.audit(perm, "ERROR", 502, e.what(), what);
            return problem(502, "Bad Gateway", e.what());
        }
    };
    const auto add_look = [&](const char* path, const char* part) {
        server.add_route(
            "GET", path, api(d, path, "nf_config:read", [look, part = std::string(part)](Ctx& c) {
                return look(c, part, part == "tables" ? c.req.path_params.at("table") : "");
            }));
    };
    add_look("/api/nodes/{node}/databases/{setting}", "");
    add_look("/api/nodes/{node}/databases/{setting}/pulse", "pulse");
    add_look("/api/nodes/{node}/databases/{setting}/load", "load");
    add_look("/api/nodes/{node}/databases/{setting}/tables/{table}", "tables");

    // Another address, database, user or password of one database of a node.
    server.add_route("POST",
                     "/api/nodes/{node}/databases",
                     api(d, "/api/nodes/{node}/databases", "nf_config:change", [propose](Ctx& c) {
                         const auto body = parse_body(c.req);
                         if (!body || !body->contains("setting") ||
                             !body->at("setting").is_string() || !body->contains("change") ||
                             !body->at("change").is_object()) {
                             return c.deny("nf_config:change", 400, "setting and change required");
                         }
                         const auto setting = body->at("setting").get<std::string>();
                         return propose(
                             c,
                             c.req.path_params.at("node"),
                             [&](const json& now) {
                                 return nf_config::with_database(now, setting, body->at("change"));
                             },
                             body->value("reason", ""),
                             "database " + setting);
                     }));

    server.add_route(
        "POST",
        "/api/nodes/{node}/restart",
        api(d, "/api/nodes/{node}/restart", "nf_restart:request", [](Ctx& c) {
            const auto& node = c.req.path_params.at("node");
            const auto* const perm = restart_permission(node);
            const auto body = parse_body(c.req);
            if (!c.d.iam.allowed_anywhere(c.who.user_id, perm))
                return c.deny(perm, 403, "missing permission", "node/" + node);
            if (!c.d.configs.schema(node))
                return c.deny(perm, 404, "unknown component");
            if (c.d.configs.central() == nullptr)
                return c.deny(perm, 409, "no node-config service: restart the node by hand");
            const auto reason = body ? body->value("reason", "") : "";
            if (reason.empty())
                return c.deny(perm, 400, "a reason is required", "node/" + node);
            const auto id = c.d.iam.create_approval(
                perm, c.who.active_unit, node, json{{"node", node}}, reason, c.who.user_id);
            c.audit(
                perm, "PENDING_APPROVAL", 202, reason, "node/" + node, {}, nullptr, nullptr, id);
            return json_resp(202, json{{"approvalRequestId", id}, {"status", "PENDING"}});
        }));

    // ============================== static web app ==============================================

    auto files = std::make_shared<const StaticFiles>(std::move(static_files));
    const auto serve = [files](const std::string& key, const Request& req) {
        const auto start = std::chrono::steady_clock::now();
        Response r;
        const auto it = files->find(key);
        if (it == files->end()) {
            r = problem(404, "Not Found", "no such file");
        } else {
            r.status = 200;
            r.headers.emplace("content-type", it->second.content_type);
            r.body = it->second.body;
            if (key == "index.html") {
                r.headers.emplace("content-security-policy",
                                  "default-src 'self'; script-src 'self'; style-src 'self'; "
                                  "img-src 'self' data:; connect-src 'self'; object-src 'none'; "
                                  "base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
                r.headers.emplace("x-frame-options", "DENY");
            }
        }
        harden(r);
        access_log(req, "", "static", r.status, start);
        return r;
    };
    server.add_route("GET", "/", [serve](const Request& req) { return serve("index.html", req); });
    server.add_route(
        "GET", "/index.html", [serve](const Request& req) { return serve("index.html", req); });
    server.add_route("GET", "/assets/{file}", [serve](const Request& req) {
        const auto& f = req.path_params.at("file");
        return serve(is_safe_id(f) ? "assets/" + f : std::string(), req);
    });
}

} // namespace oam_gui_bff
