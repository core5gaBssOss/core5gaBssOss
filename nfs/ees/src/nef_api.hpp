#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <string>
#include <tl/expected.hpp>

namespace ees {

// Why the core does not do what an application server asks the EES for.
struct Refusal {
    int status = 500; // 403: the core does not give it, 503: it does not answer
    std::string cause;
};

// One northbound API of the NEF, with the EES as the application function.
class NefApi {
public:
    // `api`: its name in the path and the scope of its token.
    NefApi(std::string nef_base,
           const std::string& nrf_base,
           const std::string& instance_id,
           std::string api,
           const sbi_core::http2::TlsConfig& tls);

    bool there() const { return !nef_base_.empty(); }
    // A new subscription; its URI.
    tl::expected<std::string, Refusal> subscribe(const std::string& body);
    tl::expected<sbi_core::http2::ClientResponse, Refusal>
    ask(const std::string& method, const std::string& url, const std::string& body);

private:
    const std::string nef_base_;
    const std::string api_;
    const std::string subscriptions_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace ees
