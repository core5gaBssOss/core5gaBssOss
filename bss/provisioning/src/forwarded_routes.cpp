#include "forwarded_routes.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include "order_api_errors.hpp"

namespace provisioning {

void add_forwarded_routes(sbi_core::http2::Server& server,
                          std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
                              const sbi_core::http2::ClientRequest&)> send,
                          const std::string& balance_management) {
    struct Forwarded {
        const char* method;
        std::string path; // {name} stands for the one parameter
        std::string rest;
    };
    for (const auto& one : {Forwarded{"POST", "/companyLimit", ""},
                            Forwarded{"GET", "/companyLimit/", ""},
                            Forwarded{"POST", "/purse", ""},
                            Forwarded{"GET", "/purse/", ""},
                            Forwarded{"POST", "/purse/", "/close"},
                            Forwarded{"POST", "/purse/", "/confirm"},
                            Forwarded{"POST", "/purse/", "/members"}}) {
        const bool named = one.path.ends_with('/');
        server.add_route(
            one.method,
            "/provisioning/v1" + one.path + (named ? "{name}" : "") + one.rest,
            [send, one, named, root = balance_management + "/internal-balance/v1"](
                const sbi_core::http2::Request& req) {
                sbi_core::http2::ClientRequest next;
                next.method = one.method;
                next.url = root + one.path;
                if (named) {
                    next.url += sbi_core::uri::encode_path_segment(req.path_params.at("name"));
                }
                next.url += one.rest;
                next.headers.emplace("accept", "application/json");
                if (!req.body.empty()) {
                    next.headers.emplace("content-type", "application/json");
                    next.body = req.body;
                }
                const auto answer = send(next);
                if (!answer.has_value() || answer->status < 200 || answer->status >= 500) {
                    spdlog::warn("provisioning: no usable answer of the balance management: {}",
                                 answer.has_value() ? "status " + std::to_string(answer->status)
                                                    : answer.error());
                    return order_api::unavailable("the balance management does not answer now");
                }
                sbi_core::http2::Response out;
                out.status = static_cast<int>(answer->status);
                const auto type = answer->headers.find("content-type");
                out.headers.emplace("content-type",
                                    type == answer->headers.end() ? "application/json"
                                                                  : type->second);
                out.body = answer->body;
                return out;
            });
    }
}

} // namespace provisioning
