#include "mns_core/prov_mns.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <mutex>

#include "TS28623_ComDefs.hpp"
#include "mns_core/names.hpp"

namespace mns {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

constexpr const char* kFlat = "application/vnd.3gpp.object-tree-flat+json";

Problem bad_query(const char* reason, const std::string& name) {
    return {.status = 400, .reason = reason, .title = "query parameter " + name};
}

Problem not_found(const std::string& what) {
    return {.status = 404, .type = "IE_NOT_FOUND", .reason = "OBJECT_NOT_FOUND", .title = what};
}

std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Without its parameters.
std::string content_type(const Request& req) {
    const auto it = req.headers.find("content-type");
    return it == req.headers.end() ? "" : lower(it->second.substr(0, it->second.find(';')));
}

std::optional<std::string> query(const Request& req, const char* name) {
    const auto it = req.query_params.find(name);
    return it == req.query_params.end() ? std::nullopt : std::optional(it->second);
}

struct Scope {
    std::string type = "BASE_ONLY";
    int level = 0;

    bool has(int depth) const {
        return type == "BASE_ALL" || (type == "BASE_NTH_LEVEL" && depth == level) ||
               (type == "BASE_SUBTREE" && depth <= level) || depth == 0;
    }
};

Result<Scope> scope_of(const Request& req) {
    Scope scope;
    const auto text = query(req, "scope");
    if (!text.has_value()) {
        return scope;
    }
    const auto bad = tl::make_unexpected(bad_query("QUERY_PARAM_VALUES_INVALID", "scope"));
    const auto given = json::parse(*text, nullptr, false);
    if (!given.is_object()) {
        return bad;
    }
    static const std::set<std::string> kTypes{
        "BASE_ONLY", "BASE_NTH_LEVEL", "BASE_SUBTREE", "BASE_ALL"};
    try {
        scope.type = given.value("scopeType", scope.type);
        scope.level = given.value("scopeLevel", 0);
    } catch (const json::exception&) {
        return bad;
    }
    const bool levels = scope.type == "BASE_NTH_LEVEL" || scope.type == "BASE_SUBTREE";
    if (!kTypes.contains(scope.type) || scope.level < 0 ||
        (levels && !given.contains("scopeLevel"))) {
        return bad;
    }
    return scope;
}

// Puts `object`, `depth` levels below the base, where it belongs in the base's representation.
void nest(json& base, const std::string& base_dn, const std::string& dn, const json& object) {
    if (dn == base_dn) {
        base.update(object);
        return;
    }
    json* at = &base;
    std::vector<std::string> way;
    for (auto up = dn; up != base_dn; up = parent_of(up)) {
        way.push_back(up);
    }
    for (auto it = way.rbegin(); it != way.rend(); ++it) {
        auto& list = (*at)[class_of(*it)];
        if (list.is_null()) {
            list = json::array();
        }
        const auto id = id_of(*it);
        const auto here =
            std::ranges::find_if(list, [&](const json& o) { return o.at("id") == json(id); });
        if (here != list.end()) {
            at = &*here;
        } else {
            list.push_back({{"id", id}});
            at = &list.back();
        }
    }
    at->update(object);
}

Result<Response> read(Objects& objects, const std::string& dn, const Request& req) {
    for (const char* name : {"filter", "fields", "dataNodeSelector"}) {
        if (query(req, name).has_value()) {
            return tl::make_unexpected(Problem{.status = 500,
                                               .type = "SERVER_LIMITATION",
                                               .reason = "QUERY_PARAMS_TOO_COMPLEX",
                                               .title = std::string(name) + " is not supported"});
        }
    }
    const auto scope = scope_of(req);
    if (!scope.has_value()) {
        return tl::make_unexpected(scope.error());
    }
    if (!objects.attributes(dn).has_value()) {
        return tl::make_unexpected(not_found(dn));
    }
    const auto names = query(req, "attributes");
    const auto wanted =
        names.has_value() ? sbi_core::http2::split_form_array(*names) : std::vector<std::string>{};
    const auto accept = req.headers.find("accept");
    const bool flat =
        accept != req.headers.end() && accept->second.find(kFlat) != std::string::npos;

    auto list = objects.below(dn);
    list.insert(list.begin(), dn);
    json tree{{"id", id_of(dn)}};
    json all = json::array();
    for (const auto& each : list) {
        const auto depth = levels_below(each, dn).value_or(0);
        const bool only_as_base = scope->type == "BASE_NTH_LEVEL" && depth != scope->level;
        const auto attributes = objects.attributes(each);
        if (!scope->has(depth) || only_as_base || !attributes.has_value()) {
            continue;
        }
        auto shown = *attributes;
        if (names.has_value()) {
            shown = json::object();
            for (const auto& name : wanted) {
                if (attributes->contains(name)) {
                    shown[name] = attributes->at(name);
                }
            }
            if (shown.empty() && !wanted.empty()) {
                continue;
            }
        }
        const auto object = representation(each, shown);
        all.push_back(object);
        nest(tree, dn, each, object);
    }
    if (all.empty()) {
        return tl::make_unexpected(not_found("nothing has these attributes"));
    }
    auto resp = Response::json(200, flat ? all.dump() : tree.dump());
    if (flat) {
        resp.headers.erase("content-type");
        resp.headers.emplace("content-type", kFlat);
    }
    return resp;
}

// The generic parts of a Resource. `id`: the one in the URI.
Result<json> parse_resource(const Request& req, const std::optional<std::string>& id) {
    const auto body = json::parse(req.body, nullptr, false);
    const auto invalid = [](const std::string& why) {
        return tl::make_unexpected(
            Problem{.reason = "NEW_OBJECT_REPRESENTATION_INVALID", .title = why});
    };
    if (!body.is_object() || (body.contains("attributes") && !body["attributes"].is_object())) {
        return invalid("the body is no resource");
    }
    if (id.has_value() && body.value("id", json()) != json(*id)) {
        return invalid("id has to be that of the URI");
    }
    if (body.contains("objectClass") && !body["objectClass"].is_string()) {
        return invalid("objectClass has to be text");
    }
    return body;
}

// The attributes after the change, if only writable ones differ.
Result<json> checked_change(const std::set<std::string>& writable, const json& before, json after) {
    Problem problem{.status = 403,
                    .type = "MODIFICATION_NOT_ALLOWED",
                    .reason = "ATTRIBUTE_NOT_WRITABLE",
                    .title = "not writable"};
    const auto look = [&](const json& all) {
        for (const auto& [name, unused] : all.items()) {
            const auto path = "#/attributes/" + name;
            if (!writable.contains(name) &&
                before.value(name, json()) != after.value(name, json()) &&
                std::ranges::find(problem.bad_attributes, path) == problem.bad_attributes.end()) {
                problem.bad_attributes.push_back(path);
            }
        }
    };
    look(before);
    look(after);
    if (!problem.bad_attributes.empty()) {
        return tl::make_unexpected(std::move(problem));
    }
    return after;
}

Response created(Objects& objects, const std::string& dn, const std::string& self_base) {
    auto resp = Response::json(
        201, representation(dn, objects.attributes(dn).value_or(json::object())).dump());
    resp.headers.emplace("location", self_base + kProvRoot + "/" + path_of(dn));
    return resp;
}

Result<Response> post(Objects& objects,
                      const std::string& parent,
                      const Request& req,
                      const std::string& self_base) {
    const auto body = parse_resource(req, std::nullopt);
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    const auto object_class = body->value("objectClass", "");
    if (!objects.writable(object_class).has_value()) {
        return tl::make_unexpected(Problem{.reason = "NEW_OBJECT_CLASS_NAME_INVALID",
                                           .title = "objectClass " + object_class});
    }
    // An id that the consumer gives is not used (TS 32.158 5.1.1).
    const auto dn = objects.create(
        parent, object_class, std::nullopt, body->value("attributes", json::object()));
    if (!dn.has_value()) {
        return tl::make_unexpected(dn.error());
    }
    return created(objects, *dn, self_base);
}

Result<Response>
put(Objects& objects, const std::string& dn, const Request& req, const std::string& self_base) {
    const auto body = parse_resource(req, id_of(dn));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    const auto writable = objects.writable(class_of(dn));
    if (!writable.has_value() || body->value("objectClass", class_of(dn)) != class_of(dn)) {
        return tl::make_unexpected(
            Problem{.reason = "NEW_OBJECT_CLASS_NAME_INVALID", .title = class_of(dn)});
    }
    auto attributes = body->value("attributes", json::object());
    const auto before = objects.attributes(dn);
    if (!before.has_value()) {
        const auto made = objects.create(parent_of(dn), class_of(dn), id_of(dn), attributes);
        return made.has_value() ? Result<Response>(created(objects, dn, self_base))
                                : tl::make_unexpected(made.error());
    }
    for (const auto& [name, value] : before->items()) {
        if (!writable->contains(name) && !attributes.contains(name)) {
            attributes[name] = value; // the producer's own
        }
    }
    const auto after = checked_change(*writable, *before, std::move(attributes));
    if (!after.has_value()) {
        return tl::make_unexpected(after.error());
    }
    if (const auto done = objects.change(dn, *after); !done.has_value()) {
        return tl::make_unexpected(done.error());
    }
    return Response::json(
        200, representation(dn, objects.attributes(dn).value_or(json::object())).dump());
}

Result<Response> patch(Objects& objects, const std::string& dn, const Request& req) {
    const auto type = content_type(req);
    const bool merge = type == "application/merge-patch+json";
    if (!merge && type != "application/json-patch+json") {
        return tl::make_unexpected(Problem{
            .status = 415,
            .title = "PATCH needs application/merge-patch+json or application/json-patch+json"});
    }
    const auto before = objects.attributes(dn);
    const auto writable = objects.writable(class_of(dn));
    if (!before.has_value() || !writable.has_value()) {
        return tl::make_unexpected(not_found(dn));
    }
    const auto document = json::parse(req.body, nullptr, false);
    auto after = representation(dn, *before);
    if (merge) {
        // "The id of the resource shall be present in the patch document", TS 32.158 6.3.2.
        if (!document.is_object() || document.value("id", json()) != json(id_of(dn))) {
            return tl::make_unexpected(invalid_value("id", "it has to be that of the URI"));
        }
        after.merge_patch(document);
    } else {
        try {
            after = after.patch(document);
        } catch (const json::exception& e) {
            return tl::make_unexpected(Problem{
                .type = "IE_NOT_FOUND", .reason = "ATTRIBUTE_NOT_FOUND", .title = e.what()});
        }
    }
    auto attributes = after.value("attributes", json::object());
    if (!attributes.is_object() || representation(dn, attributes) != after) {
        return tl::make_unexpected(
            not_allowed("ATTRIBUTE_NOT_WRITABLE", "only attributes can change"));
    }
    const auto wanted = checked_change(*writable, *before, std::move(attributes));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    if (const auto done = objects.change(dn, *wanted); !done.has_value()) {
        return tl::make_unexpected(done.error());
    }
    return Response::json(
        200, representation(dn, objects.attributes(dn).value_or(json::object())).dump());
}

Result<Response> erase(Objects& objects, const std::string& dn) {
    if (!objects.attributes(dn).has_value()) {
        return tl::make_unexpected(not_found(dn));
    }
    if (!objects.below(dn).empty()) {
        return tl::make_unexpected(Problem{.status = 409, // TS 32.158 5.4
                                           .type = "REQUEST_OBJECTS_MISMATCH",
                                           .reason = "OBJECT_NOT_A_LEAF",
                                           .title = "it has objects below it"});
    }
    if (const auto done = objects.remove(dn); !done.has_value()) {
        return tl::make_unexpected(done.error());
    }
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace

Problem invalid_value(const std::string& attribute, const std::string& why) {
    return {.reason = "NEW_ATTRIBUTE_VALUE_INVALID",
            .title = attribute + ": " + why,
            .bad_attributes = {"#/attributes/" + attribute}};
}

Problem missing_value(const std::string& attribute) {
    return {.reason = "NEW_OBJECT_ATTRIBUTE_VALUE_MISSING",
            .title = attribute + " is needed",
            .bad_attributes = {"#/attributes/" + attribute}};
}

Problem not_allowed(const char* reason, const std::string& why) {
    return {.status = 403, .type = "MODIFICATION_NOT_ALLOWED", .reason = reason, .title = why};
}

Response problem_response(const Problem& problem) {
    sa5_gen::ErrorResponseDefault body;
    body.type = problem.type;
    if (!problem.reason.empty()) {
        body.reason = problem.reason;
    }
    if (!problem.title.empty()) {
        body.title = problem.title;
    }
    if (!problem.bad_attributes.empty()) {
        body.badAttributes = problem.bad_attributes;
    }
    return Response::json(problem.status == 0 ? 504 : problem.status, json(body).dump());
}

json representation(const std::string& dn, const json& attributes) {
    return {{"id", id_of(dn)},
            {"objectClass", class_of(dn)},
            {"objectInstance", dn},
            {"attributes", attributes}};
}

bool is_manager(const Request& request, const std::set<std::string>& managers) {
    return managers.contains(request.peer_cert_cn) ||
           std::ranges::any_of(request.peer_cert_dns_names,
                               [&](const auto& name) { return managers.contains(name); });
}

Response no_manager_response(const Request& request) {
    spdlog::warn("management: '{}' may not manage this: {} {}",
                 request.peer_cert_cn,
                 request.method,
                 request.path);
    return problem_response(
        {.status = 403,
         .type = request.method == "GET" ? "RETRIEVAL_NOT_ALLOWED" : "MODIFICATION_NOT_ALLOWED",
         .reason = "",
         .title = "this certificate is not a manager's"});
}

void add_prov_routes(sbi_core::http2::Server& server,
                     Objects& objects,
                     std::set<std::string> managers,
                     std::string self_base) {
    const auto writing = std::make_shared<std::mutex>();
    const auto handler = [&objects,
                          managers = std::move(managers),
                          self_base = std::move(self_base),
                          writing](const Request& req) {
        if (!is_manager(req, managers)) {
            return no_manager_response(req);
        }
        const auto path = std::string_view(req.path).substr(0, req.path.find('?'));
        const auto dn = dn_of_path(path.substr(std::string_view(kProvRoot).size() + 1));
        if (!dn.has_value()) {
            return problem_response(not_found("this is no name of a managed object"));
        }
        std::unique_lock lock(*writing, std::defer_lock);
        if (req.method != "GET") {
            lock.lock();
        }
        const auto resp = req.method == "GET"     ? read(objects, *dn, req)
                          : req.method == "POST"  ? post(objects, *dn, req, self_base)
                          : req.method == "PUT"   ? put(objects, *dn, req, self_base)
                          : req.method == "PATCH" ? patch(objects, *dn, req)
                                                  : erase(objects, *dn);
        return resp.has_value() ? *resp : problem_response(resp.error());
    };
    for (const char* method : {"GET", "POST", "PUT", "PATCH", "DELETE"}) {
        server.add_route(
            method, std::string(kProvRoot) + "/**", handler, sbi_core::http2::RouteAuth::None);
    }
}

Result<json> ProvClient::call(const char* method,
                              const std::string& dn,
                              const std::string& type,
                              const std::string& body) const {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = root_ + kProvRoot + "/" + path_of(dn);
    if (!body.empty()) {
        req.headers.emplace("content-type", type);
        req.body = body;
    }
    const auto resp = send_(req);
    if (!resp.has_value()) {
        return tl::make_unexpected(Problem{.status = 0, .type = "", .title = resp.error()});
    }
    auto answer = json::parse(resp->body, nullptr, false);
    if (resp->status < 200 || resp->status > 299) {
        const auto text = [&](const char* name) {
            return answer.is_object() && answer.contains(name) && answer[name].is_string()
                       ? answer[name].get<std::string>()
                       : std::string();
        };
        return tl::make_unexpected(Problem{.status = static_cast<int>(resp->status),
                                           .type = text("type"),
                                           .reason = text("reason"),
                                           .title = text("title")});
    }
    return answer.is_object() ? answer.value("attributes", json::object()) : json::object();
}

Result<json> ProvClient::get(const std::string& dn) const {
    return call("GET", dn, "", "");
}

Result<json> ProvClient::put(const std::string& dn, const json& attributes) const {
    return call("PUT", dn, "application/json", representation(dn, attributes).dump());
}

Result<void> ProvClient::patch(const std::string& dn, const json& attributes) const {
    const auto done = call("PATCH",
                           dn,
                           "application/merge-patch+json",
                           json{{"id", id_of(dn)}, {"attributes", attributes}}.dump());
    return done.has_value() ? Result<void>() : tl::make_unexpected(done.error());
}

Result<void> ProvClient::remove(const std::string& dn) const {
    const auto done = call("DELETE", dn, "", "");
    return done.has_value() || done.error().status == 404 ? Result<void>()
                                                          : tl::make_unexpected(done.error());
}

} // namespace mns
