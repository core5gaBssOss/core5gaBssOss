#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace ue_tracking {

// Asks the NEF once where a UE is (TS 29.122 5.3, TS29122_MonitoringEvent.yaml), while somebody
// waits for the answer. Tracker follows a UE.
class Locator {
public:
    struct Settings {
        std::string nef_base; // empty: nobody is asked
        std::string nrf_base;
        std::string own_id;
        std::string callback_base; // of a report that comes in spite of all
        std::string log_name;
    };
    Locator(Settings settings, const sbi_core::http2::TlsConfig& tls);

    // The UserLocation of `gpsi` (TS29571_CommonData.yaml); empty: nobody says it.
    nlohmann::json locate(const std::string& gpsi);

private:
    const Settings settings_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace ue_tracking
