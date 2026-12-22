#pragma once

// MO SMS over NAS at the SMSF (TS 23.502 clause 4.13.3.3, ADR-0486). Pure: no I/O, so the TS
// 24.011 / TS 23.040 behaviour is unit-tested on its own; main.cpp sends what this returns.
//
// What the SMSF does with an uplink SMS payload (the binary part of Nsmsf_SMService_UplinkSMS,
// i.e. this API's `sendsms` resource):
//   CP-DATA                  -> CP-ACK to the UE (step 2c) and an RP reply (steps 6a-6b)
//     RP-DATA [SMS-SUBMIT / SMS-COMMAND]
//                            -> RP-ERROR carrying an SMS-SUBMIT-REPORT (clause 9.2.2.2a(i))
//     RP-SMMA                -> RP-ERROR, no TPDU
//     RP-ACK / RP-ERROR      -> nothing more (MT-direction acknowledgements; MT is a later
//     increment)
//   CP-ACK / CP-ERROR        -> nothing (step 6c-6d closes the CM transaction)
//
// Why RP-ERROR, never RP-ACK, when no SMS-IWMSC takes the message -- disclosed, not a shortcut:
// steps 3-5 hand the SMS-SUBMIT to an SMS-IWMSC, and an RP-ACK would tell the UE its message
// reached a Service Centre, which would be false. The RP-Cause and TP-FCS are configuration
// (config/smsf.json `mo_sms`), defaulting to #38 "Network out of order" (TS 24.011 table 8.4
// part 1) and 0xC2 "SC system failure" (TS 23.040 clause 9.2.3.22).
//
// ADR-0843: with `forward_to_iwmsc`, an RP-DATA [SMS-SUBMIT / SMS-COMMAND] is handed to the
// SMS-IWMSC over Niwmsc_SMService_MoForwardSm (TS 23.540 5.2.2, iwmsc_forwarder.hpp): the outcome
// carries `forward`, the downlink holds only the CP-ACK, and `rp_reply` is the reply to fall back
// on when no SMS-IWMSC is found (5.2.2 step 2b: "fallback to legacy"; there is no MAP/Diameter
// path, so the fallback is the RP-ERROR above). The SC's answer becomes the RP reply through
// rp_reply_from_iwmsc / rp_cause_for_iwmsc_error.

#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tl/expected.hpp>
#include <vector>

#include "sms_core/sms.hpp"

namespace smsf {

struct MoSmsPolicy {
    std::uint8_t no_iwmsc_rp_cause = 38;
    std::uint8_t no_iwmsc_tp_failure_cause = 0xC2;
    bool forward_to_iwmsc = false; // ADR-0843
    // ADR-0845: the user may not send SMS (SMS management subscription data, TS 23.502 4.13.3.3
    // steps 3-5): an RP-DATA is answered RP-ERROR with this cause and goes nowhere.
    std::optional<std::uint8_t> refuse_mo_rp_cause;
};

struct UplinkOutcome {
    sms_core::CpMessage cp;
    std::optional<sms_core::RpMessage> rp;       // CP-DATA only
    std::optional<sms_core::MoTpdu> tpdu;        // RP-DATA only
    std::vector<sms_core::Bytes> downlink;       // SMS payloads for the UE, in send order
    std::optional<sms_core::RpMessage> rp_reply; // the RP message inside the last downlink CP-DATA
    std::optional<std::string> rp_error;         // CP-DATA acknowledged but its RPDU did not decode
    // ADR-0843: an SMS-SUBMIT / SMS-COMMAND for the SMS-IWMSC; rp_reply is then the fallback
    // reply and is not in `downlink`.
    bool forward = false;
};

// Errors only when the CP layer itself does not decode (then nothing can be acknowledged).

tl::expected<UplinkOutcome, std::string>
process_uplink_sms(std::span<const std::uint8_t> payload,
                   const MoSmsPolicy& policy,
                   std::chrono::system_clock::time_point now);

// ADR-0843, TS 23.540 table 5.3.2-2: the RP-Cause for a failed Niwmsc_SMService_MoForwardSm.
// `http_status` 0 is no answer (the timeout row); `cause` is the ProblemDetails cause, if any.
std::uint8_t rp_cause_for_iwmsc_error(long http_status, std::string_view cause);

// ADR-0843, TS 29.579 5.2.2.2.2 step 2a: the MO SMS Delivery Report in a 200, the binary part of
// SmsDeliveryData -- CP-DATA carrying the SC's RP-ACK or RP-ERROR (network -> MS), the reply
// direction of the CP-DATA sent (as for MtForwardSm, mt_sms.hpp). Returned as the RP reply for the
// UE's RP-DATA with RP-Message Reference `message_reference`. An error when it is not that.
tl::expected<sms_core::RpMessage, std::string>
rp_reply_from_iwmsc(std::span<const std::uint8_t> payload, std::uint8_t message_reference);

// The downlink CP-DATA carrying `reply` in answer to the UE's CP-DATA `received`.
sms_core::Bytes rp_reply_payload(const sms_core::CpMessage& received,
                                 const sms_core::RpMessage& reply);

} // namespace smsf
