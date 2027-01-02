#include "answers.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"

#include <optional>

namespace seal {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

Response refuse(const Refusal& refusal) {
    switch (refusal.status) {
        case 403:
            return problem_response(403, "Forbidden", refusal.why, std::nullopt);
        case 404:
            return problem_response(404, "Not Found", refusal.why, std::nullopt);
        case 500:
            return problem_response(
                500, "Internal Server Error", refusal.why, "INSUFFICIENT_RESOURCES");
        case 503:
            return problem_response(503, "Service Unavailable", refusal.why, std::nullopt);
        default:
            return problem_response(
                400,
                "Bad Request",
                refusal.why,
                "OPTIONAL_IE_INCORRECT",
                {sbi_core::invalid_body_ie(json::json_pointer(refusal.where), refusal.why)});
    }
}
Response wrong_query(const std::string& why, const char* cause) {
    return problem_response(400, "Bad Request", why, cause);
}
std::string query(const Request& req, const char* name) {
    const auto found = req.query_params.find(name);
    return found == req.query_params.end() ? "" : found->second;
}
std::set<std::string> query_all(const Request& req, const char* name) {
    std::set<std::string> out;
    const auto [first, last] = req.query_params.equal_range(name);
    for (auto one = first; one != last; ++one) {
        if (!one->second.empty()) {
            out.insert(one->second);
        }
    }
    return out;
}

bool is_merge_patch(const Request& req) {
    const auto type = req.headers.find("content-type");
    return type != req.headers.end() && type->second.starts_with(kMergePatch);
}
Response wrong_patch_type() {
    auto resp = problem_response(
        415, "Unsupported Media Type", std::string("PATCH needs ") + kMergePatch, std::nullopt);
    resp.headers.emplace("accept-patch", kMergePatch);
    return resp;
}

Response no_content() {
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace seal
