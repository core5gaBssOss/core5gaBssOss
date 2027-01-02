#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <string>

#include "groups.hpp"

namespace seal {

// TS29522_5GLANParameterProvision.yaml at the NEF, N33.
class NefLan : public LanGroups {
public:
    struct Settings {
        std::string nef_base, af_id, nrf_base, instance_id;
    };
    NefLan(Settings settings, const sbi_core::http2::TlsConfig& tls);
    tl::expected<std::string, Refusal> create(const nlohmann::json& params) override;
    tl::expected<std::string, Refusal> change(const std::string& uri,
                                              const nlohmann::json& params) override;
    tl::expected<void, Refusal> remove(const std::string& uri,
                                       const nlohmann::json& params) override;

private:
    tl::expected<sbi_core::http2::ClientResponse, Refusal>
    send(const std::string& method, const std::string& url, const nlohmann::json& body);

    const Settings settings_;
    const std::string subscriptions_;
    sbi_core::http2::Client client_; // Groups makes one change at a time
    sbi_core::OAuth2Client token_;
};

} // namespace seal
