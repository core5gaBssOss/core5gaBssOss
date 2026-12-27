#pragma once

// ADR-0848: SMS charging on N46, Nchf_ConvergedCharging towards the CHF (TS 32.274 clause 5.4).
//
//   ECUR  Charging Data Request [Initial] before the SMS is accepted, [Termination] with the
//         outcome (5.4.2.4, 5.4.2.4a): an SMS that was not delivered costs nothing.
//   IEC   Charging Data Request [Event] before the SMS is accepted (5.4.2.2, 5.4.2.3): charged
//         whatever becomes of it, there is no refund in clause 5.4.
//   PEC   Charging Data Request [Event] with the outcome (5.4.2.5, 5.4.2.6): never refused.
//
// What happens when the CHF or the SMSF fails: event_charging.hpp (ADR-0862). An SMS whose outcome
// is not known is ended as not delivered.
//
// Simplification, disclosed: the outcome is sent by a worker, so the UE's report does not wait for
// the CHF as figures 5.4.2.4.1 and 5.4.2.4a.1 draw it.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tl/expected.hpp>

#include "event_charging/event_charging.hpp"
#include "sms_core/sms.hpp"

namespace smsf {

struct ChargingPolicy {
    event_charging::Mode mode = event_charging::Mode::Ecur;
    event_charging::Policy client;
    bool charge_mo = true;
    bool charge_mt = true;
    // RP-ERROR causes for the sender (TS 24.011 table 8.4). No 3GPP text assigns them to a
    // charging outcome, so they are configuration.
    std::uint8_t refused_rp_cause = 50;     // Requested facility not subscribed
    std::uint8_t chf_failure_rp_cause = 38; // Network out of order
};

struct ChargedSms {
    bool mobile_originated = true;
    std::string supi;
    std::optional<std::string> gpsi;
    std::optional<std::string> pei;
    sms_core::Bytes service_centre; // RP-DA / RP-OA contents: TON/NPI octet + BCD digits
    std::optional<sms_core::TpAddress> other_party; // TP-DA (MO) or TP-OA (MT)
    std::optional<std::uint8_t> data_coding_scheme;
    std::optional<std::uint8_t> message_reference; // TP-MR (MO)
    std::optional<nlohmann::json> user_location;
    std::optional<std::string> ue_time_zone;
    std::optional<std::string> rat_type;
};

// TP-DCS: the octet after the address and TP-PID, in an SMS-SUBMIT and an SMS-DELIVER.
std::optional<std::uint8_t> data_coding_scheme_of(std::span<const std::uint8_t> tpdu, bool submit);

// TS 32.291 SMSChargingInformation. `failure`: the RP cause when the SMS was not delivered.
nlohmann::json sms_charging_information(const ChargedSms& sms, std::optional<std::uint8_t> failure);

using ChargingRefusal = event_charging::Refusal;

// What the outcome report of an accepted SMS needs. Empty (nothing to report) by default.
struct ChargingTicket {
    std::optional<ChargedSms> sms;
    event_charging::Ticket ticket;
};

class SmsCharging {
public:
    SmsCharging(ChargingPolicy policy,
                std::string smsf_instance_id,
                nlohmann::json plmn_id,
                sbi_core::http2::TlsConfig tls);

    // Before the SMS is accepted. Blocks for at most the policy's timeout.
    tl::expected<ChargingTicket, ChargingRefusal> authorize(const ChargedSms& sms);
    // Once the outcome is known; never blocks on the CHF.
    void report(const ChargingTicket& ticket, std::optional<std::uint8_t> failure);

    const ChargingPolicy& policy() const { return policy_; }

private:
    ChargingPolicy policy_;
    event_charging::Client client_;
};

} // namespace smsf
