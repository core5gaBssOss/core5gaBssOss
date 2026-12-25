#pragma once

// ADR-0895: registration charging on N41 and N42, Nchf_ConvergedCharging towards the CHF, by
// TS 32.256 clause 5.2.2.2. Post Event Charging (PEC): one Charging Data Request [Event] after
// REGISTRATION ACCEPT (5.2.2.2.2) and one after the UE has deregistered (5.2.2.2.8).
//
//   A UE of this network     N41  the CHF of this network.
//   A UE of another network  N42  the CHF of this network as V-CHF, "roamer in" (5.2.2.5.2);
//                            N41  the CHF of its own network as H-CHF, "roamer out", when one is
//                                 configured for that network.
//
// A worker sends, so no phone waits for a CHF. An event the CHF did not take is repeated with the
// same idempotency key. What still waits when the AMF stops is lost: it is kept in memory only.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

namespace amf {

// The `registration_charging` setting.
struct RegistrationChargingSettings {
    bool enabled = false;
    std::string chf_base_url; // of this network
    // Of partner networks, by PLMN as "<mcc>-<mnc>".
    std::map<std::string, std::string> home_chf_base_urls;
    // RegistrationMessageType values (TS 32.291) that are reported.
    std::set<std::string> charge{"INITIAL", "MOBILITY", "PERIODIC", "DEREGISTRATION"};
    std::chrono::milliseconds timeout{3000};
    std::chrono::milliseconds retry_interval{2000}; // doubled up to retry_interval_max
    std::chrono::milliseconds retry_interval_max{60000};
    std::size_t workers = 2;
    std::size_t max_queued = 10000;
};

tl::expected<RegistrationChargingSettings, std::string>
parse_registration_charging(const nlohmann::json& setting);

struct RegistrationEvent {
    std::string message_type; // RegistrationMessageType
    std::string supi;
    std::optional<std::string> pei;
    std::string rat_type;                   // empty: not known
    std::optional<nlohmann::json> location; // UserLocation
    nlohmann::json requested_nssai = nlohmann::json::array();
    nlohmann::json allowed_nssai = nlohmann::json::array();
    nlohmann::json ran_node_id; // GlobalRanNodeId; null: not known
    std::uint64_t amf_ue_ngap_id = 0;
    std::uint64_t ran_ue_ngap_id = 0;
    std::optional<bool> sms_allowed;
    std::chrono::system_clock::time_point at = std::chrono::system_clock::now();
};

struct AmfIdentity {
    std::string instance_id;
    std::string mcc;
    std::string mnc;
    std::uint8_t region_id = 0;
    std::uint16_t set_id = 0;
    std::uint8_t pointer = 0;
};

// Whether the SUPI is an IMSI of the network `mcc`, `mnc`.
bool imsi_is_of(std::string_view supi, std::string_view mcc, std::string_view mnc);

// TS 29.571 GlobalRanNodeId of a gNB: `bits` holds the gNB ID, left-aligned as on N2.
nlohmann::json gnb_node_id(std::string_view mcc,
                           std::string_view mnc,
                           const std::vector<std::uint8_t>& bits,
                           std::size_t bit_length);

enum class Roamer { No, In, Out };

// The Charging Data Request [Event] of TS 32.256 table 6.1.1.2.1.
nlohmann::json
charging_request(const RegistrationEvent& event, const AmfIdentity& amf, Roamer roamer);

struct ChargingTarget {
    std::string chf_base_url;
    Roamer roamer = Roamer::No;
};

std::vector<ChargingTarget> charging_targets(const RegistrationChargingSettings& settings,
                                             const AmfIdentity& amf,
                                             std::string_view supi);

class RegistrationCharging {
public:
    RegistrationCharging(RegistrationChargingSettings settings,
                         AmfIdentity amf,
                         const std::string& nrf_base,
                         sbi_core::http2::TlsConfig tls);
    // Sends what is queued and was not tried yet, as long as the CHF answers, then stops.
    ~RegistrationCharging();
    RegistrationCharging(const RegistrationCharging&) = delete;
    RegistrationCharging& operator=(const RegistrationCharging&) = delete;

    void report(const RegistrationEvent& event); // never waits for the CHF

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        std::string url;
        std::string body;
        std::string idempotency_key;
        std::string supi;
        std::size_t attempts = 0;
    };
    bool send(Entry& entry); // true: nothing is left to do for it
    void run();

    const RegistrationChargingSettings settings_;
    const AmfIdentity amf_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> queue_;
    bool stopping_ = false;
    bool unanswered_ = false; // the last request
    std::vector<std::thread> workers_;
};

} // namespace amf
