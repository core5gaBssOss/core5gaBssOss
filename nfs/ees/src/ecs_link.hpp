#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>

namespace ees {

// How this EES tells the Edge Configuration Server of itself (ADR-1032).
struct EcsSettings {
    bool enabled = false;
    std::string base_url;
    std::chrono::seconds lifetime{0}; // of the registration; it is renewed after half of it
    nlohmann::json profile;           // EESProfile without endPt and easIds
};
// Refuses names it does not know, so that a typing error is seen.
tl::expected<EcsSettings, std::string> parse_ecs(const nlohmann::json& setting);

// Registers this EES at the ECS and keeps that right: TS 23.558 8.4.4, TS 29.558 6.2.2
// (TS29558_Eecs_EESRegistration.yaml). On its own thread; an ECS that does not answer is asked
// again.
class EcsLink {
public:
    // `servers`: the easIds that are registered here now, in order.
    EcsLink(EcsSettings settings,
            const std::string& self_base,
            const std::string& nrf_base,
            const std::string& instance_id,
            const sbi_core::http2::TlsConfig& tls,
            std::function<nlohmann::json()> servers);

private:
    void run(const std::stop_token& stop);
    bool say(const nlohmann::json& profile);
    std::optional<sbi_core::http2::ClientResponse>
    call(const char* method, const std::string& url, const std::string& body);

    const EcsSettings settings_;
    const std::string self_base_;
    const std::function<nlohmann::json()> servers_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
    std::string registration_; // its URI; empty: none
    std::jthread thread_;      // last: it uses all of the above
};

} // namespace ees
