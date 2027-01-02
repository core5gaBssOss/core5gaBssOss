#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "connections.hpp"
#include "services.hpp"
#include "ue_tracking/mailbox.hpp"

namespace sealdd {

// Requests to another server, each with a token for `scope`.
class Partner {
public:
    Partner(const std::string& nrf_base,
            const std::string& instance_id,
            const std::string& scope,
            const sbi_core::http2::TlsConfig& tls);
    // Nothing: no answer.
    std::optional<sbi_core::http2::ClientResponse>
    ask(const std::string& method, const std::string& url, const nlohmann::json& body);

private:
    const std::string scope_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

// What the SEAL network resource management server (TS 29.549 7.4.1) orders from the network for
// this one: a quality for a user, and the time for background data.
class Network {
public:
    struct Settings {
        std::string seal_base;
        std::string callback_base;     // notifications of it
        std::chrono::hours window{24}; // for background data without a time
    };
    Network(Settings settings, Partner& seal);

    Connections::Needs::Ordered order(const Connection& one, const std::string& quality);
    Connections::Needs::Ordered longer(const Connection& one);
    void end(const std::string& uri);

    // SDD_BDT, TS 29.548 6.6 (TS29548_SDD_BDT.yaml).
    struct Background {
        std::string uri;
        nlohmann::json window; // TimeWindow that the network gives
    };
    static std::optional<Refusal>
    check(const Services& services, const std::string& caller, const nlohmann::json& content);
    // `uri`: of one that is there already; empty: a new one.
    tl::expected<Background, Refusal>
    background(const nlohmann::json& content, const std::string& key, const std::string& uri = {});

private:
    const Settings settings_;
    Partner& seal_;
};

inline constexpr const char* kCallback = "/sealdd-callback/v1";

} // namespace sealdd
