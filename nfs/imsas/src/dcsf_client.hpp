#pragma once

// ADR-0925: the DCSF as the IMS AS sees it: where its session event notifications go (TS 23.228
// V19.8.0 AC.7.1: local configuration, else the NRF), and the notification itself (TS 29.175
// V19.7.0 5.2.2.2, TS29175_Nimsas_SessionEventControl.yaml). A notification has no token (TS 33.501
// 13.4.1.0); mutual TLS authenticates both sides.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace imsas {

class DcsfClient {
public:
    struct Settings {
        std::string nrf_base;
        std::string instance;         // of this IMS AS
        std::string notification_uri; // empty: from the NRF
        std::chrono::milliseconds answer_time{3000};
    };
    DcsfClient(sbi_core::http2::TlsConfig tls, Settings settings);

    // True: the DCSF took it, after the instructions it had for us.
    bool notify(const std::string& user, const nlohmann::json& notification);

    struct Dcsf {
        std::string uri;
        std::vector<std::string> domains; // imsDomainNameList; empty: every domain
    };
    // From the answer of the NRF: those that take DC_SESSION_EVENT_NOTIFICATION.
    static std::vector<Dcsf> read(const nlohmann::json& search_result);
    // One that serves the user's domain by name, else one that names no domain.
    static std::optional<std::string> pick(const std::vector<Dcsf>& all, const std::string& user);

private:
    std::vector<Dcsf> known(bool again);

    sbi_core::http2::Client client_;
    Settings settings_;
    std::mutex mutex_;
    std::vector<Dcsf> cache_;
    std::chrono::steady_clock::time_point cached_until_{};
};

} // namespace imsas
