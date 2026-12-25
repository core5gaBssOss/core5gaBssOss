#pragma once

// ADR-0745 phase 2: the messages of the network-requested PDU session modification that adds a
// QoS flow for one call (TS 23.502 V19.9.0 4.3.3.2, steps 3b-3c and 4-8; TS 24.501 6.3.2), and
// ADR-0837: the same procedure taking the flow away when the call ends.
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
// A flow that ends (ADR-0837): "delete existing QoS rule" and "delete existing QoS flow
// description" (operation codes 010) in N1, the QoS Flow to Release List (id 137, criticality
// reject) in N2 with cause NAS "normal release", and Remove PDR, Remove QER and Remove URR in N4.
//
// The UE answers with PDU SESSION MODIFICATION COMPLETE (0xCC, 8.3.10) or PDU SESSION
// MODIFICATION COMMAND REJECT (0xCD, 8.3.11, 5GSM cause mandatory, octet 5).

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "n2_sm_info.hpp"
#include "nas_5gsm_codec.hpp"
#include "pcc_flows.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "uplink_classifier.hpp"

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
               const std::vector<smf::nas5gsm::QosFlowDescription>& descriptions,
               const std::vector<std::uint8_t>& deleted_rule_ids = {},
               const std::vector<std::uint8_t>& deleted_qfis = {});

// ADR-0883, TS 38.413 9.3.4.3 UL NG-U UP TNL Modify List: the session's uplink packets go to
// `uplink` from now on. The gNB's own tunnel says which of its bearers is meant (8.2.3.2).
struct TunnelChange {
    smf::ulcl::Tunnel uplink;
    smf::ulcl::Tunnel gnb;
};

// The PDU Session Resource Modify Request Transfer adding `flows` and releasing `released_qfis`;
// empty when there is neither, and on an encoding failure.
std::vector<std::uint8_t>
encode_modify_request_transfer(const std::vector<smf::n2::QosFlowSetup>& flows,
                               const std::vector<std::uint8_t>& released_qfis = {},
                               const std::optional<TunnelChange>& tunnel = std::nullopt);

struct UeAnswer {
    std::uint8_t pdu_session_id = 0;
    std::uint8_t pti = 0;
    bool complete = false;             // 0xCC
    std::optional<std::uint8_t> cause; // 0xCD's 5GSM cause
};
// std::nullopt when the bytes are not a 5GSM Modification Complete or Command Reject.
std::optional<UeAnswer> decode_ue_answer(const std::vector<std::uint8_t>& bytes);

// What one PCF UpdateNotify changes on a session. Added: the PCC rules not already installed, each
// at the lowest free position (pcc::flow_index) with a QFI that collides with neither the default
// flow's nor another flow's. Released: the flows whose PCC rules are gone.
struct Plan {
    std::vector<smf::pcc::SdfFlow> added;
    std::vector<smf::pcc::SdfFlow> released;
    std::vector<std::uint8_t> n1_command; // both empty: nothing for the UE and the AN
    std::vector<std::uint8_t> n2_transfer;
    // What n2_transfer was made from, to make it again with a TunnelChange.
    std::vector<smf::n2::QosFlowSetup> n2_flows;
    std::vector<std::uint8_t> n2_released;
    bool empty() const { return added.empty() && released.empty(); }
};
// `existing` are the flows that stay, `released` the ones that end; a released flow's ids and QFI
// are not given to an added flow in the same message. `candidates` is pcc::sdf_flows_from() over
// the notification's decision, numbered from zero. No messages when nothing changes; an error when
// the session would exceed pcc::kMaxFlows, runs out of QFIs, or a message cannot be encoded.
// ADR-0879: `new_rates` are flows of `existing` with other bit rates; for the GBR flows among them
// the messages modify the flow description (operation code 011) and the AN's QoS flow.
// ADR-0890: `anchor_endpoint`: the session has pcc::kN3EndpointId at the anchor UPF, so an added
// flow gets an uplink PDR there too.
tl::expected<Plan, std::string>
plan_modification(const std::vector<smf::pcc::SdfFlow>& existing,
                  std::vector<smf::pcc::SdfFlow> released,
                  std::vector<smf::pcc::SdfFlow> candidates,
                  std::uint8_t default_qfi,
                  std::uint8_t pdu_session_id,
                  const std::vector<smf::pcc::SdfFlow>& new_rates = {},
                  bool anchor_endpoint = false);

// ADR-0837: the N4 Session Modification IEs (TS 29.244 7.5.4.6, 7.5.4.8, 7.5.4.9) that take flows
// away: Remove PDR for each SDF PDR the flow has (`downlink_installed`: the flows from session
// establishment get theirs with the first downlink FAR), Remove URR when it has one (the rule of
// n4_modification_ies), Remove QER.
std::vector<std::uint8_t>
n4_removal_ies(const std::vector<smf::pcc::SdfFlow>& flows,
               bool downlink_installed,
               const std::map<std::int64_t, std::uint64_t>& granted_octets);

// TS 23.502 4.3.3.2 step 8's N4 Session Modification IEs (TS 29.244 7.5.4) for the flows the AN
// accepted. Per flow: a Create PDR downlink (Source Interface Core, UE address as destination, SDF
// Filters) onto the session's existing downlink FAR; a Create QER (gate open, MBR, QFI); a Create
// URR only for a flow whose rating group already holds a grant (`granted_octets`, the
// "grantedByRg" of establishment), the same rule as pcc_flows' establishment IEs.
// A flow with an uplink_pdr_id also gets its uplink PDR, which names the session's Traffic Endpoint
// (ADR-0883, ADR-0890). Without one there is none (ADR-0750): TS 29.244 V19.6.0 5.5.1 makes the UP
// function reject a CP-provided F-TEID, and a CHOOSE ID (5.5.3) only spans one request. At a UPF
// without PDIU the flow's uplink packets so stay on the session's default uplink PDR and are
// counted on the session's rating group (disclosed).
std::vector<std::uint8_t>
n4_modification_ies(const std::vector<smf::pcc::SdfFlow>& flows,
                    const pfcp_core::UeAddresses& ue,
                    const std::map<std::int64_t, std::uint64_t>& granted_octets,
                    // ADR-0806: a rating group with a time grant gets a URR too, measuring
                    // duration (smf::pcc::urr_body).
                    const smf::pcc::TimeGrants& time_grants = {});

} // namespace smf::modification
