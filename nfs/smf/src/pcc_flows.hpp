#pragma once

// ADR-0745 phase 1: the SMF side of a PCC rule with a service data flow -- here the IMS voice
// media rule the PCF sends for DNN "ims" (config/pcf.json `dnn_policy_decisions`).
//
// From the PCF's SmPolicyDecision (TS 29.512 5.6.2.4: pccRules, qosDecs and chgDecs, each a map
// keyed by its id) each PCC rule with flowInfos becomes one SdfFlow: its own QoS flow (QFI, 5QI,
// ARP, GBR/MBR from the referenced QosData), its rating group (the referenced ChargingData), and
// the PFCP rules that carry it on N4 (TS 23.502 4.3.2.2.1 step 10a; TS 29.244 5.2.1, 5.4.2):
//   - an uplink PDR, SourceInterface Access, the session's N3 F-TEID (CH with the same CHOOSE ID
//     as the session's default PDR, 8.2.3), the UE address as source, one SDF Filter IE per flow
//     description (8.2.5) and the QFI, forwarding with the session's uplink FAR;
//   - a downlink PDR, SourceInterface Core, the UE address as destination and the SDF filters,
//     forwarding with the session's downlink FAR (created when the gNB's F-TEID is known);
//   - a QER with the flow's QFI and MBR (8.2.8);
//   - a URR for the flow's rating group when CHF granted it units (online charging).
// The PCC rule's precedence becomes both PDRs' precedence and the NAS QoS rule's precedence
// (TS 24.501 9.11.4.13); lower wins, so the voice PDR is matched before the session's default PDR
// (precedence 100).
//
// Refused, not guessed: a PCC rule without flowInfos (application detection is not supported), a
// flow description outside pfcp_core::parse_ip_filter_rule's subset, a QosData without 5QI, a
// bit rate outside TS 29.571's BitRate pattern, a precedence above 255, and more than eight SDF
// flows per session.

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "n2_sm_info.hpp"
#include "nas_5gsm_codec.hpp"
#include "pfcp_core/sdf_filter.hpp"

namespace smf::pcc {

// PFCP ids of the session's own default rules (main.cpp, downlink_rule.hpp) and the ranges the SDF
// flows take, so the two never collide.
inline constexpr std::uint8_t kChooseId = 1; // shared N3 F-TEID (8.2.3 CHID)
// ADR-0883: the Traffic Endpoint (TS 29.244 5.2.1A.2) of an uplink classifier's N3 F-TEID.
inline constexpr std::uint8_t kN3EndpointId = 1;
inline constexpr std::uint16_t kFirstUplinkPdrId = 10; // + index
inline constexpr std::uint16_t kFirstDownlinkPdrId = 20;
inline constexpr std::uint32_t kFirstQerId = 10;
inline constexpr std::uint32_t kFirstUrrId = 10;
inline constexpr std::uint32_t kUplinkFarId = 1;   // the session's uplink FAR (main.cpp)
inline constexpr std::uint32_t kDownlinkFarId = 2; // downlink_rule.hpp kDlFarId
inline constexpr std::uint32_t kLocalFarId = 3;    // to N6 at an uplink classifier (ADR-0878)
inline constexpr std::uint32_t kSessionQerId = 1;  // the session's QER (main.cpp kQerId)
inline constexpr std::size_t kMaxFlows = 8;

struct SdfFlow {
    std::string pcc_rule_id;
    std::string qos_id; // of the rule's QosData (refQosData)
    std::uint8_t precedence = 0;
    std::vector<std::string> flow_descriptions; // as received, for the SDF Filter IEs
    std::uint8_t direction = 3;                 // TS 24.501: 1 DL, 2 UL, 3 bidirectional
    smf::n2::QosFlowSetup qos;                  // QFI, 5QI, ARP, GBR
    std::optional<std::uint64_t> mbr_ul_bps;
    std::optional<std::uint64_t> mbr_dl_bps;
    std::optional<std::int64_t> rating_group; // ChargingData.ratingGroup
    bool online = false;
    std::uint16_t uplink_pdr_id = 0; // 0: none (added later at a UPF without PDIU, ADR-0750)
    std::uint16_t downlink_pdr_id = 0;
    std::uint32_t qer_id = 0;
    std::uint32_t urr_id = 0;
    // ADR-0878: the DNAIs of the rule's TrafficControlData.routeToLocs (TS 29.512 5.6.2.10), and
    // whether the flow leaves at the session's uplink classifier and not at its anchor UPF.
    std::vector<std::string> dnais;
    bool local = false;
};

// TS 29.571 BitRate ("^\d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps)$") in bits per second.
std::optional<std::uint64_t> bit_rate_bps(const std::string& rate);

// The SDF flows of a decision, in PCC rule id order. `default_qfi` is the session's default QoS
// flow (main.cpp's default_qos_flow_from); each flow gets QFI = 5QI & 0x3F unless that is taken,
// then the lowest free one.
tl::expected<std::vector<SdfFlow>, std::string>
sdf_flows_from(const sbi_gen::SmPolicyDecision& decision, std::uint8_t default_qfi);

// ADR-0837: the PCC rules a decision update removes: a null value in the pccRules map (TS 29.512
// 4.2.6.1 -- a rule that is absent from an update is unchanged).
std::set<std::string> removed_rule_ids(const sbi_gen::SmPolicyDecision& decision);

// The position an SDF flow holds in its session, 0 to kMaxFlows - 1. Its PDR, QER, URR and QoS rule
// ids all follow from it, so it stays the same while other flows come and go.
std::size_t flow_index(const SdfFlow& flow);
std::uint8_t nas_qos_rule_id(std::size_t index);

// True when two flows of one PCC rule id authorise the same thing. The ids and the QFI the SMF
// chose do not count.
bool same_authorization(const SdfFlow& a, const SdfFlow& b);

// ADR-0879: true when `b` differs from `a` in the values of its bit rates only. Such a flow stays
// as it is, and its rules get the new rates.
bool only_rates_differ(const SdfFlow& a, const SdfFlow& b);
// `installed` with the bit rates of `authorized`.
SdfFlow with_rates_of(SdfFlow installed, const SdfFlow& authorized);
// The flows whose QosData the decision changes without naming their PCC rules (TS 29.512 4.2.6.1:
// what an update does not have is unchanged), as it now authorises them. One whose QosData cannot
// be used is left out.
std::vector<SdfFlow> flows_with_new_qos(const std::vector<SdfFlow>& flows,
                                        const sbi_gen::SmPolicyDecision& decision);
// The Maximum and Guaranteed Bitrate (TS 29.244 8.2.8, 8.2.9) of a flow's QER, those it has.
void append_bit_rates(std::vector<std::uint8_t>& qer, const SdfFlow& flow);
// An Update QER with the bit rates for each flow (Table 7.5.4.5-1).
std::vector<std::uint8_t> rate_update_ies(const std::vector<SdfFlow>& flows);

// TS 24.501 9.11.4.13 QoS rule (rule id 2 + index; rule 1 is the default rule) and 9.11.4.12 QoS
// flow description of a flow, for the PDU Session Establishment Accept.
smf::nas5gsm::QosRule nas_qos_rule(const SdfFlow& flow, std::size_t index);
smf::nas5gsm::QosFlowDescription nas_qos_flow_description(const SdfFlow& flow);

// ADR-0806: the time grants (GrantedUnit.time, seconds, TS 32.291) per rating group, and the
// Inactivity Detection Time the SMF puts in a URR that measures duration (config/smf.json
// usage_inactivity_detection_time_s; 0: none, the time is measured continuously).
struct TimeGrants {
    std::map<std::int64_t, std::uint32_t> seconds;
    std::uint32_t inactivity_detection_s = 0;
};

// Whether the flow is charged online and its rating group holds a volume or (ADR-0806) a time
// grant, so the flow gets a URR.
bool granted(const SdfFlow& flow,
             const std::map<std::int64_t, std::uint64_t>& granted_octets,
             const TimeGrants& time_grants = {});

// ADR-0806: the body of a Create URR (Table 7.5.2.4-1) for a grant of `octets` and/or `seconds`:
// URR ID; Measurement Method VOLUM, plus DURAT with a time grant (8.2.40); Reporting Triggers
// VOLTH/VOLQU for a volume grant and TIMTH/TIMQU for a time grant (8.2.19); Volume Threshold at
// quota_threshold_percent of the grant and Volume Quota at the grant, the same for time; and the
// Inactivity Detection Time when not 0 (8.2.14, 8.2.51, 8.2.18). With a volume grant only it is
// byte for byte the URR this SMF sent before ADR-0806.
std::vector<std::uint8_t> urr_body(std::uint32_t urr_id,
                                   std::optional<std::uint64_t> octets,
                                   std::optional<std::uint32_t> seconds,
                                   std::uint32_t inactivity_detection_s);

// For the N4 Session Establishment Request (Table 7.5.2.1-1): per flow Create PDR (uplink),
// Create QER, and Create URR when `granted_octets` (or, ADR-0806, `time_grants`) has the flow's
// rating group. `ue` is the session's address when it has one. The PDRs of non-GBR flows also
// name the session QER, so that the Session-AMBR is for them too (TS 23.501 5.7.2.6);
// `session_qer` false: the session does not have one yet.
void append_establishment_ies(std::vector<std::uint8_t>& ies,
                              const std::vector<SdfFlow>& flows,
                              const pfcp_core::UeAddresses& ue,
                              const std::map<std::int64_t, std::uint64_t>& granted_octets,
                              const TimeGrants& time_grants = {},
                              bool session_qer = true,
                              // ADR-0883: the uplink PDRs name kN3EndpointId.
                              bool traffic_endpoint = false,
                              // ADR-0893: they say that their interface is N3 (3GPP access).
                              bool say_n3 = false);

// The Create Traffic Endpoint IE's value for kN3EndpointId (Table 7.5.2.7-1): an F-TEID that the
// UPF chooses, and the UE's address when the session has one.
std::vector<std::uint8_t> n3_endpoint(const pfcp_core::UeAddresses& ue);

// ADR-0883: the uplink PDR of a flow that comes later, for a session that is there already and has
// the Traffic Endpoint kN3EndpointId.
std::vector<std::uint8_t> uplink_pdr_at_endpoint(const SdfFlow& flow, bool with_urr);
// For the Session Modification Request that installs the downlink FAR: per flow Create PDR
// (downlink) to FAR kDownlinkFarId with the flow's QER and URR.
void append_downlink_ies(std::vector<std::uint8_t>& ies,
                         const std::vector<SdfFlow>& flows,
                         const pfcp_core::UeAddresses& ue,
                         const std::map<std::int64_t, std::uint64_t>& granted_octets,
                         const TimeGrants& time_grants = {});

// The volume threshold a URR gets for a grant (quota_threshold_percent, as the session URR).
std::uint64_t volume_threshold(std::uint64_t granted_octets);
// ADR-0806: the same for a time grant, in whole seconds.
std::uint32_t time_threshold(std::uint32_t granted_seconds);

// The SM context keeps the flows (and the granted volume per rating group) between establishment
// and the downlink install.
// ADR-0878: the flows whose rules are at the uplink classifier (`local`), or at the anchor UPF.
std::vector<SdfFlow> flows_at(const std::vector<SdfFlow>& flows, bool local);

nlohmann::json to_json(const std::vector<SdfFlow>& flows);
std::vector<SdfFlow> flows_from_json(const nlohmann::json& stored);

} // namespace smf::pcc
