#include "n2_notification.hpp"

#include "sbi_core/multipart.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>

namespace amf {

using nlohmann::json;

void post_n2(sbi_core::http2::Client& client,
             const std::string& uri,
             const json& data,
             const std::vector<std::uint8_t>& ngap) {
    const auto body =
        ngap.empty()
            ? sbi_core::multipart::Encoded{"application/json", data.dump()}
            : sbi_core::multipart::encode(
                  {{"application/json", std::nullopt, data.dump()},
                   {"application/vnd.3gpp.ngap", "n2", std::string(ngap.begin(), ngap.end())}});
    constexpr int kAttempts = 3;
    for (int attempt = 1; attempt <= kAttempts; ++attempt) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", body.content_type_header);
        req.body = body.body;
        const auto resp = client.send(req);
        if (resp.has_value() && resp->status < 500) {
            if (resp->status >= 300) {
                spdlog::warn("amf: {} refuses a notification: HTTP {}", uri, resp->status);
            }
            return;
        }
        spdlog::warn("amf: a notification to {}, attempt {}: {}",
                     uri,
                     attempt,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        std::this_thread::sleep_for(std::chrono::milliseconds(200 * attempt));
    }
}

std::string lower_case(const json& value) {
    auto text = value.dump();
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

} // namespace amf
