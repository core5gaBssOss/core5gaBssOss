#include "balance_request.hpp"

#include <spdlog/spdlog.h>

namespace chf {

tl::expected<sbi_core::http2::ClientResponse, std::string>
ask_balance(sbi_core::http2::Client& client, const sbi_core::http2::ClientRequest& request) {
    auto response = client.send(request);
    if (!response && !sbi_core::http2::Client::timed_out(response.error())) {
        spdlog::warn(
            "chf: {} {} is sent once more: {}", request.method, request.url, response.error());
        response = client.send(request);
    }
    if (!response) {
        spdlog::warn("chf: {} {}: {}", request.method, request.url, response.error());
    } else if (response->status >= 500) {
        spdlog::warn("chf: {} {}: HTTP {} {}",
                     request.method,
                     request.url,
                     response->status,
                     response->body.substr(0, 300));
    }
    return response;
}

} // namespace chf
