#pragma once

// ADR-1105: the MF as the IMS AS uses it: Nmf_MRM, TS 29.176 V19.7.0 (TS29176_Nmf_MRM.yaml), found
// by the NRF unless the configuration names one.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <optional>
#include <string>

#include "sessions.hpp"

namespace imsas {

class MfClient {
public:
    struct Settings {
        std::string nrf_base;
        std::string mf_base; // empty: from the NRF
    };
    MfClient(sbi_core::http2::TlsConfig tls, Settings settings);
    // `where`: "/contexts", or the address that the MF gave for one. Nothing: no answer.
    std::optional<Sessions::Answer>
    send(const std::string& method, const std::string& where, const nlohmann::json& body);
    // The API root of the first one in an answer of the NRF.
    static std::optional<std::string> read(const nlohmann::json& search_result);

private:
    std::optional<std::string> root();

    sbi_core::http2::Client client_;
    Settings settings_;
};

} // namespace imsas
