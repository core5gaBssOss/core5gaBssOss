#pragma once

#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

// Answers that every CAPIF API of the CCF gives (ADR-0794, ADR-0993).
namespace capif {

namespace http2 = sbi_core::http2;
using json = nlohmann::json;

// A merge-patch body reduced to the members of its *Patch schema (APIProviderEnrolmentDetailsPatch,
// APIInvokerEnrolmentDetailsPatch, ServiceAPIDescriptionPatch): a member the schema does not
// define is not applied, so a PATCH cannot change what only a PUT may (ADR-0794 PR 2).
inline nlohmann::json patch_members(const nlohmann::json& body,
                                    std::initializer_list<const char*> members) {
    nlohmann::json out = nlohmann::json::object();
    if (!body.is_object()) {
        return out;
    }
    for (const char* m : members) {
        if (const auto it = body.find(m); it != body.end()) {
            out[m] = *it;
        }
    }
    return out;
}
inline constexpr const char* kJson = "application/json";
inline constexpr const char* kMergePatch = "application/merge-patch+json";

// The request's media type, lower-cased and without parameters.
inline std::string media_type(const http2::Request& req) {
    const auto it = req.headers.find("content-type");
    if (it == req.headers.end()) {
        return {};
    }
    std::string type = it->second.substr(0, it->second.find(';'));
    while (!type.empty() && (type.back() == ' ' || type.back() == '\t')) {
        type.pop_back();
    }
    std::ranges::transform(
        type, type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return type;
}

// 415 when the body is not of the media type the YAML declares for the operation (TS 29.500
// 5.2.7.2; Table 5.2.7.2-1 defines no 415 cause). A PATCH also names what it accepts.
inline std::optional<http2::Response> wrong_media_type(const http2::Request& req,
                                                       const char* want) {
    if (media_type(req) == want) {
        return std::nullopt;
    }
    auto r = http2::problem_response(
        415, "Unsupported Media Type", std::string("this operation takes ") + want, std::nullopt);
    if (std::string_view(want) == kMergePatch) {
        r.headers.emplace("accept-patch", kMergePatch);
    }
    return r;
}

inline http2::Response json_response(int status, const json& body) {
    return http2::Response::json(status, body.dump());
}

inline http2::Response no_content() {
    http2::Response r;
    r.status = 204;
    return r;
}

inline http2::Response invalid_ie(const std::string& pointer,
                                  const std::string& reason,
                                  const char* cause = "MANDATORY_IE_INCORRECT") {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        cause,
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

// 403 for a request whose client certificate does not identify the owner of the resource. TS 29.500
// Table 5.2.7.2-1 and TS 29.222 define no cause for it.
inline http2::Response not_owner(const std::string& what) {
    return http2::problem_response(
        403, "Forbidden", "the client certificate does not identify " + what, std::nullopt);
}

// TS 29.500 5.2.7.2: a target resource that does not exist is 404; Table 5.2.7.2-1 has no cause for
// it (RESOURCE_URI_STRUCTURE_NOT_FOUND is for a path that matches no resource structure).
inline http2::Response not_found(const std::string& what) {
    return http2::problem_response(404, "Not Found", what + " does not exist", std::nullopt);
}

// TS 29.500 Table 5.2.7.2-1 / ADR-0535: a create refused by a configured store limit.
inline http2::Response store_full(const std::string& what) {
    return http2::problem_response(500,
                                   "Internal Server Error",
                                   "the CCF holds its limit of " + what,
                                   "INSUFFICIENT_RESOURCES");
}

} // namespace capif
