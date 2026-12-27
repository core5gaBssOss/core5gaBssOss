#pragma once

// ADR-0927: charging of edge enabling services on N49, Nchf_ConvergedCharging towards the CHF, by
// TS 32.257 V19.0.0 5.2.4. The customer is the application service provider of the EAS (5.2.4.1.1:
// "directly provided by ECSP to ASP"). Two modes:
//
//   IEC  5.2.4.2.2.2, 5.2.4.2.3.2  the CHF is asked first; without its grant nothing happens.
//   PEC  5.2.4.2.2.3, 5.2.4.2.3.3  the request is answered and then reported.

#include "sbi_core/charging_events.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace ees {

// The `edge_charging` setting.
struct ChargingSettings {
    bool enabled = false;
    std::string chf_base_url;
    bool ask_first = false;                     // `mode`: "PEC", or "IEC" for true
    std::int64_t registration_rating_group = 0; // 0: recorded without a price
    std::int64_t discovery_rating_group = 0;
    sbi_core::ChargingEventSettings sending;
};
tl::expected<ChargingSettings, std::string> parse_charging(const nlohmann::json& setting);

struct Service {
    const char* api; // its name in TS 23.558 table 6.7.2-2
    std::int64_t ChargingSettings::*rating_group;
};
inline constexpr Service kRegistration{"Eees_EASRegistration",
                                       &ChargingSettings::registration_rating_group};
inline constexpr Service kDiscovery{"Eees_EASDiscovery", &ChargingSettings::discovery_rating_group};

struct ServiceEvent {
    Service service = kRegistration;
    std::string account; // who pays: provId of the EASProfile, else who registered it
    std::string eas_id;
    std::string provider; // provId, may be empty
    std::string ue;       // Gpsi, may be empty
    std::chrono::system_clock::time_point at = std::chrono::system_clock::now();
};

// The Charging Data Request [Event] of table 6.3.1.1.2-1. `result` is the HTTP status of what is
// done (PEC), nothing before it (IEC).
nlohmann::json charging_request(const ServiceEvent& event,
                                const std::string& ees_instance_id,
                                std::int64_t rating_group,
                                std::optional<int> result);

class Charging {
public:
    enum class Answer { Granted, Refused, NoAnswer };

    Charging(ChargingSettings settings,
             std::string ees_instance_id,
             const std::string& nrf_base,
             sbi_core::http2::TlsConfig tls);

    // Before the service. In PEC, and when nothing is charged, always granted.
    Answer before(const ServiceEvent& event);
    // After it, with its HTTP status. In IEC it is paid already.
    void after(const ServiceEvent& event, int result);

private:
    sbi_core::ChargingEvent to_send(const ServiceEvent& event, std::optional<int> result) const;

    const ChargingSettings settings_;
    const std::string ees_instance_id_;
    sbi_core::ChargingEvents events_;
};

} // namespace ees
