#pragma once

// ADR-0904, N45: the IMS-GWF charges a call over Nchf_ConvergedCharging instead of Diameter Ro
// (TS 32.260 V19.3.0 4.4 and 5.4, SCUR; TS 32.291, TS32291_Nchf_ConvergedCharging.yaml). The
// gateway asks and is answered as over Ro: a result here is a Diameter Result-Code.
//
// DISCLOSED, not built: the CHF is a setting (5.4.2 also allows the NRF and SIP signalling); no
// `notifyUri`, so the CHF cannot ask for a report or end a call by itself; one CHF, no failover.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>

#include "ro_client.hpp"

namespace imsgwf {

nlohmann::json charging_data_request(const ChargingRequest& request,
                                     const std::string& nf_instance_id,
                                     const std::string& timestamp);
// Of a 200 or 201; nullopt if `body` is no ChargingDataResponse.
std::optional<ChargingAnswer> read_charging_data_response(const std::string& body,
                                                          std::uint32_t rating_group);

class NchfClient : public Ro {
public:
    struct Config {
        std::string chf_base_url;
        std::string nf_instance_id;
        std::chrono::milliseconds answer_within{2000};
    };
    NchfClient(sbi_core::http2::TlsConfig tls, Config config);

    // Safe to call from several threads.
    std::optional<ChargingAnswer> charge(const ChargingRequest& request) override;

private:
    Config config_;
    sbi_core::http2::Client client_;
};

} // namespace imsgwf
