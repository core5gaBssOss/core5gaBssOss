#pragma once

// ADR-0745 phase 2: the messages of the network-requested PDU session modification that adds a
// QoS flow for one call (TS 23.502 V19.9.0 4.3.3.2, steps 3b-3c and 4-8; TS 24.501 6.3.2).
//
// N1, TS 24.501 8.3.9 PDU SESSION MODIFICATION COMMAND (message type 0xCB, Table 9.7.1): the EPD,
// PSI, PTI and message type, then Authorized QoS rules (IEI 7A, TLV-E, 9.11.4.13) and Authorized
// QoS flow descriptions (IEI 79, TLV-E, 9.11.4.12). The rules and descriptions use the "create new"
// operation codes (001), as in the Establishment Accept (nas_5gsm_codec). PTI: a modification the
// network starts itself carries "No procedure transaction identity assigned" (6.3.2.2), value 0
// (TS 24.007 V19.5.0 11.2.3.1a). Session-AMBR (2A) is not sent: this procedure does not change it.
// For a new GBR flow the flow description is mandatory (6.3.2.2 a).
//
// N2, TS 38.413 V19.4.0 9.3.4.3 PDU Session Resource Modify Request Transfer: only the QoS Flow
// Add or Modify Request List (id 135, criticality reject), one item per new flow with its QoS Flow
// Identifier and QoS Flow Level QoS Parameters (5QI, ARP, GBR QoS Flow Information).
//
// The UE answers with PDU SESSION MODIFICATION COMPLETE (0xCC, 8.3.10) or PDU SESSION
// MODIFICATION COMMAND REJECT (0xCD, 8.3.11, 5GSM cause mandatory, octet 5).

#include <cstdint>
#include <optional>
#include <vector>

#include "n2_sm_info.hpp"
#include "nas_5gsm_codec.hpp"

namespace smf::modification {

inline constexpr std::uint8_t kNoPtiAssigned = 0;
inline constexpr std::uint8_t kMessageTypeCommand = 0xCB;
inline constexpr std::uint8_t kMessageTypeComplete = 0xCC;
inline constexpr std::uint8_t kMessageTypeCommandReject = 0xCD;

// std::nullopt when a rule or description cannot be encoded, or there is nothing to send.
std::optional<std::vector<std::uint8_t>>
encode_command(std::uint8_t pdu_session_id,
               std::uint8_t pti,
               const std::vector<smf::nas5gsm::QosRule>& rules,
               const std::vector<smf::nas5gsm::QosFlowDescription>& descriptions);

// The PDU Session Resource Modify Request Transfer adding `flows`; empty on an encoding failure.
std::vector<std::uint8_t>
encode_modify_request_transfer(const std::vector<smf::n2::QosFlowSetup>& flows);

struct UeAnswer {
    std::uint8_t pdu_session_id = 0;
    std::uint8_t pti = 0;
    bool complete = false;             // 0xCC
    std::optional<std::uint8_t> cause; // 0xCD's 5GSM cause
};
// std::nullopt when the bytes are not a 5GSM Modification Complete or Command Reject.
std::optional<UeAnswer> decode_ue_answer(const std::vector<std::uint8_t>& bytes);

} // namespace smf::modification
