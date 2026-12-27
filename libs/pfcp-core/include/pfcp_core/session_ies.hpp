#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "pfcp_core/ie.hpp"

// Encode/decode helpers for the Information Elements Phase 3 Stage 3 (real N4 Session
// Establishment, docs/DECISIONS.md ADR-0042) needs: F-SEID, PDR ID, Precedence, FAR ID, Apply
// Action, Source/Destination Interface, F-TEID. Byte layouts read directly from the real 3GPP
// TS 29.244 V14.3.0 spec PDF (specs/PFCP/29244-e30.pdf) -- see header.hpp's own comment for the
// version-gap disclosure this project already carries for every PFCP byte layout.

namespace pfcp_core {

// TS 29.244 §8.2.2/§8.2.24 -- Source Interface and Destination Interface share this value
// table (confirmed against both real spec figures independently, not assumed identical), but for
// "5G VN Internal".
enum class InterfaceValue : std::uint8_t {
    Access = 0,
    Core = 1,
    SgiLan = 2,
    CpFunction = 3, // Source Interface only
    // ADR-0929, "5G VN Internal": the two tables differ here (Tables 8.2.2-1 and 8.2.24-1).
    VnInternalSource = 4,
    VnInternalDestination = 5,
};

// The values of the 3GPP Interface Type (8.2.118) that the SMF sends.
inline constexpr std::uint8_t kInterfaceTypeN3For3gppAccess = 11;
inline constexpr std::uint8_t kInterfaceTypeN6 = 17;

std::vector<std::uint8_t> encode_source_interface(InterfaceValue v);
std::vector<std::uint8_t> encode_destination_interface(InterfaceValue v);
std::optional<InterfaceValue> decode_interface_value(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.36: PDR ID -- a 2-octet Rule ID (this build's own IDs, small integers, always
// dynamically-allocated-by-CP scope -- no predefined-in-UPF rules exist in this project).
std::vector<std::uint8_t> encode_pdr_id(std::uint16_t id);
std::optional<std::uint16_t> decode_pdr_id(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.11: Precedence -- Unsigned32, LOWER value = HIGHER precedence (spec's own
// wording, not the intuitive direction -- confirmed from the real spec text, not assumed).
std::vector<std::uint8_t> encode_precedence(std::uint32_t value);
std::optional<std::uint32_t> decode_precedence(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.74: FAR ID -- Unsigned32, bit 8 of the first (most significant) octet = 0 for
// dynamically-CP-allocated (this project's only case; naturally 0 for the small integers used
// here, never set explicitly).
std::vector<std::uint8_t> encode_far_id(std::uint32_t id);
std::optional<std::uint32_t> decode_far_id(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.26: Apply Action -- this project only ever sends/expects FORW (bit 2), the only
// action Stage 3's minimal uplink-forwarding PDR/FAR needs.
std::vector<std::uint8_t> encode_apply_action_forward();
bool decode_apply_action_has_forward(const std::vector<std::uint8_t>& value);
// ADR-0660, TS 29.244 V19.6.0 8.2.26: BUFF (bit 3) with NOCP (bit 4) -- buffer downlink packets
// and notify the CP function of the first one ("The NOCP flag and BDPN flag may only be set if the
// BUFF flag is set"); and DROP (bit 1) alone. One octet each: octet 6 (EDRT/BDPN/DDPN/...) is not
// sent, none of its features being used.
std::vector<std::uint8_t> encode_apply_action_buffer_notify_cp();
std::vector<std::uint8_t> encode_apply_action_drop();
// ADR-0863, TS 29.244 8.2.26: the flags of the first octet this project uses. nullopt when empty.
struct ApplyAction {
    bool drop = false;
    bool forw = false;
    bool buff = false;
    bool nocp = false;
};
std::optional<ApplyAction> decode_apply_action(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.3: F-TEID. Two shapes this project uses:
//  - "CH request" (CP -> UP, inside a PDI): CH bit set, V4 bit set, no further octets -- asks the
//    UP function to allocate its own local F-TEID for this PDR (an IPv4 one, this project's only
//    address family throughout).
//  - "allocated" (UP -> CP, inside a Created PDR): V4 bit set, real TEID (4 octets) + real IPv4
//    address (4 octets), no CH/CHID bits.
std::vector<std::uint8_t> encode_f_teid_choose_ipv4();
// ADR-0745: the CH request with CHID (bit 4) and the Choose ID octet (TS 29.244 V19.6.0 8.2.3: "the
// UP function shall assign the same F-TEID to the PDRs requested to be created in a PFCP Session
// Establishment Request ... with the same CHOOSE ID value"; CHID "may only be set to "1" if the CH
// bit it set to "1""). With CH set, the TEID and address fields are absent, so the Choose ID is
// octet 6.
std::vector<std::uint8_t> encode_f_teid_choose_ipv4(std::uint8_t choose_id);
// The Choose ID of a CH request with CHID set; std::nullopt when CH or CHID is unset or the octet
// is missing.
std::optional<std::uint8_t> decode_f_teid_choose_id(const std::vector<std::uint8_t>& value);
// ADR-0525: TS 29.244 8.2.62 UE IP Address with an IPv4 address (V4 set). `destination` is the
// S/D flag of a PDI: false = the address is the packets' source (uplink), true = destination.
std::vector<std::uint8_t> encode_ue_ip_address_ipv4(std::array<std::uint8_t, 4> ipv4,
                                                    bool destination);
// TS 29.244 V19.6.0 8.2.62, Figure 8.2.62-1: the IPv4 address of a UE IP Address IE with V4 set.
// std::nullopt when V4 is unset (an IPv6-only or CHV4 "choose" IE) or the value is shorter than
// the flags octet plus four address octets. The IPv6 fields that may follow are not read.
struct UeIpAddressIpv4 {
    std::array<std::uint8_t, 4> ipv4;
    bool destination; // S/D (bit 3): true = destination address (downlink PDI)
};
std::optional<UeIpAddressIpv4> decode_ue_ip_address_ipv4(const std::vector<std::uint8_t>& value);

// ADR-0657: TS 29.244 V19.6.0 8.2.62 UE IP Address in full, for IPv6 and IPv4v6 PDU sessions (TS
// 23.501 5.8.2.2). Octet 5 flags: V6 (bit 1), V4 (2), S/D (3), IPv6D (4), CHV4 (5), CHV6 (6),
// IP6PL (7); then the IPv4 address (if V4), the IPv6 address (if V6), the IPv6 Prefix Delegation
// Bits octet (if IPv6D) and the IPv6 Prefix Length octet (if IP6PL), in that order.
struct UeIpAddress {
    std::optional<std::array<std::uint8_t, 4>> ipv4;  // V4
    std::optional<std::array<std::uint8_t, 16>> ipv6; // V6: the address; the prefix part matches
    bool destination = false;                         // S/D: true = destination (downlink PDI)
    bool choose_ipv4 = false;                         // CHV4: the UP function assigns one
    bool choose_ipv6 = false;                         // CHV6
    // IPv6D: bits delegated relative to the default /64 (e.g. 4 for a /60); 0 = UP decides.
    std::optional<std::uint8_t> ipv6_prefix_delegation_bits;
    // IP6PL: a prefix length other than /64 (128 = a single address); 0 = UP decides.
    std::optional<std::uint8_t> ipv6_prefix_length;
};
// Encodes the flags and fields that are set. Without IPv6D and IP6PL the UP function "shall
// consider IPv6 prefix is default /64" (bit 4), which is what an SMF allocating /64s sends. Empty
// when the value breaks a rule of 8.2.62: V4 with CHV4, V6 with CHV6, or IPv6D/IP6PL without V6 or
// CHV6, or IP6PL together with IPv6D.
std::vector<std::uint8_t> encode_ue_ip_address(const UeIpAddress& ue_ip);
// The inverse. std::nullopt when the value is shorter than its flags say, or breaks one of the
// rules above. Octets after the fields the flags announce are ignored (8.2.62: "present only if
// explicitly specified").
std::optional<UeIpAddress> decode_ue_ip_address(const std::vector<std::uint8_t>& value);
std::vector<std::uint8_t> encode_f_teid_allocated_ipv4(std::uint32_t teid,
                                                       std::array<std::uint8_t, 4> ipv4);
struct FTeidAllocated {
    std::uint32_t teid = 0;
    std::array<std::uint8_t, 4> ipv4{};
};
std::optional<FTeidAllocated> decode_f_teid_allocated_ipv4(const std::vector<std::uint8_t>& value);
// True if the CH (CHOOSE) bit is set -- this project's decoder for the request-side form; UPF
// uses this to recognize "allocate one for me" without needing the full allocated-value decoder.
bool decode_f_teid_is_choose_request(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.37: F-SEID -- a Session Endpoint Identifier (8-octet SEID) plus the sending
// entity's own IPv4 address (this project's only address family). Used both as CP F-SEID (in the
// Establishment Request, telling UP which SEID to use when addressing this session back) and UP
// F-SEID (in the Establishment Response, the symmetric value for the other direction).
struct FSeid {
    std::uint64_t seid = 0;
    std::array<std::uint8_t, 4> ipv4{};
};
std::vector<std::uint8_t> encode_f_seid_ipv4(const FSeid& f_seid);
std::optional<FSeid> decode_f_seid_ipv4(const std::vector<std::uint8_t>& value);

// The following (TS 29.244 §7.5.2.4 Create URR, §7.5.8.3 Usage Report) support Phase 4's real
// online-charging quota-consumption/re-authorization flow (docs/DECISIONS.md ADR-0049's
// commercialization mandate turn) -- byte layouts confirmed directly against the real spec PDF,
// same discipline as every other IE in this file. Only what Annex C.2.1.1's real "online charging
// with intermediate and final quotas" call flow needs is modeled: volume-based measurement with a
// Total Volume threshold/quota, not time-based or event-based measurement, and not the many other
// optional Create URR/Usage Report fields (Time Threshold, Quota Holding Time, Monitoring Time,
// Linked URR ID, Application Detection Information, ...) this project has no real use for yet.

// TS 29.244 §8.2.54: URR ID -- Unsigned32. Bit 8 of the first octet = 0 for dynamically-CP-
// allocated (this project's only case, naturally 0 for the small integers used here, never set
// explicitly -- same convention as encode_far_id).
std::vector<std::uint8_t> encode_urr_id(std::uint32_t id);
std::optional<std::uint32_t> decode_urr_id(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.71: UR-SEQN (Usage Report Sequence Number) -- Unsigned32.
std::vector<std::uint8_t> encode_ur_seqn(std::uint32_t seqn);
std::optional<std::uint32_t> decode_ur_seqn(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.40: Measurement Method -- this project only ever requests VOLUM (bit 2, volume-
// based measurement), the only measurement basis its online-charging quota flow needs.
std::vector<std::uint8_t> encode_measurement_method_volume();

// TS 29.244 §8.2.19: Reporting Triggers -- 2-octet bitmask. This project only ever requests VOLTH
// (bit 2 of octet 5, report on reaching the Volume Threshold) and VOLQU (bit 1 of octet 6, report
// on Volume Quota exhaustion) -- the two triggers Annex C.2.1.1's real call flow uses.
std::vector<std::uint8_t> encode_reporting_triggers_volume();

// TS 29.244 §8.2.13/§8.2.50/§8.2.44: Volume Threshold, Volume Quota, and Volume Measurement all
// share this exact wire structure (confirmed independently against all three real spec figures,
// not assumed identical from the IE type numbers alone): a 1-octet TOVOL/ULVOL/DLVOL flag octet
// followed by whichever Unsigned64 volume fields the flags select, in TOVOL/ULVOL/DLVOL order.
// This project only ever uses the Total Volume (TOVOL) field -- one shared codec for all three IE
// types, since the byte layout is identical.
std::vector<std::uint8_t> encode_volume_total(std::uint64_t total_octets);
// The Total Volume field of any of the three IEs. It is the first field whenever TOVOL is set, so
// an IE that also carries Uplink/Downlink Volume (or, for Volume Measurement, packet counts) after
// it decodes too; std::nullopt when TOVOL is unset or the field is truncated.
std::optional<std::uint64_t> decode_volume_total(const std::vector<std::uint8_t>& value);

// TS 29.244 V19.6.0 5.2.2.2: "For the volume-based measurement method, the UP function shall
// include all the counters (Total, Uplink and Downlink) of the URR in the Volume Measurement IE".
// Figure 8.2.44-1 with TOVOL, ULVOL and DLVOL set: the flag octet, then Total, Uplink and Downlink
// Volume as Unsigned64, in that order (25 octets). No packet counts (TONOP/ULNOP/DLNOP: the MNOP
// feature is not supported).
std::vector<std::uint8_t> encode_volume_measurement(std::uint64_t total_octets,
                                                    std::uint64_t uplink_octets,
                                                    std::uint64_t downlink_octets);

// ADR-0806: time-based measurement (TS 29.244 V19.6.0 5.2.2.2.1), for per-minute charging.
//
// 8.2.40 Measurement Method: octet 5 bit 1 DURAT, bit 2 VOLUM, bit 3 EVENT; "Several bits may be
// set to 1". The CP asks for duration and volume together, so the volume still reaches the CDR.
struct MeasurementMethod {
    bool durat = false;
    bool volum = false;
    bool event = false;
    bool operator==(const MeasurementMethod&) const = default;
};
std::vector<std::uint8_t> encode_measurement_method(const MeasurementMethod& method);
// std::nullopt for an empty value or one with no bit set ("At least one bit shall be set").
std::optional<MeasurementMethod> decode_measurement_method(const std::vector<std::uint8_t>& value);

// 8.2.19 Reporting Triggers: octet 5 bit 2 VOLTH, bit 3 TIMTH; octet 6 bit 1 VOLQU, bit 2 TIMQU.
struct ReportingTriggerFlags {
    bool volth = false;
    bool volqu = false;
    bool timth = false;
    bool timqu = false;
};
std::vector<std::uint8_t> encode_reporting_triggers(const ReportingTriggerFlags& flags);

// 8.2.14 Time Threshold, 8.2.18 Inactivity Detection Time, 8.2.45 Duration Measurement and
// 8.2.51 Time Quota are each an Unsigned32 number of seconds in octets 5 to 8 ("octet(s) 9 to
// (n+4) present only if explicitly specified", so a longer value decodes from its first four).
std::vector<std::uint8_t> encode_seconds(std::uint32_t seconds);
std::optional<std::uint32_t> decode_seconds(const std::vector<std::uint8_t>& value);

// 8.2.41 Usage Report Trigger, the bits this UPF raises: octet 5 bit 2 VOLTH, bit 3 TIMTH; octet 6
// bit 1 VOLQU, bit 2 TIMQU, bit 4 TERMR. "Several bits may be set to 1".
struct UsageReportTriggerFlags {
    bool volth = false;
    bool timth = false;
    bool volqu = false;
    bool timqu = false;
    bool termr = false;
    bool operator==(const UsageReportTriggerFlags&) const = default;
};
std::vector<std::uint8_t> encode_usage_report_triggers(const UsageReportTriggerFlags& flags);
UsageReportTriggerFlags decode_usage_report_triggers(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.21: Report Type -- this project only ever needs to recognize USAR (bit 2, Usage
// Report present).
bool decode_report_type_has_usage_report(const std::vector<std::uint8_t>& value);
// ADR-0050 Stage 2: UPF is the encoder of Report Type in the real UP->CP direction (a real,
// unsolicited Session Report Request) -- the mirror image of decode_report_type_has_usage_report
// above, which SMF (the CP side) uses to recognize one on receipt.
std::vector<std::uint8_t> encode_report_type_usage_report();
// ADR-0660, 8.2.21: DLDR (bit 1), Downlink Data Report. "Several bits may be set", so this only
// tests the one bit.
bool decode_report_type_has_downlink_data_report(const std::vector<std::uint8_t>& value);
std::vector<std::uint8_t> encode_report_type_downlink_data_report();
// ADR-0660, Table 7.5.8.2-1: the PDR IDs of a Downlink Data Report grouped IE's value ("More than
// one IE with this type may be included"). nullopt when the value does not decode as IEs or carries
// no well-formed PDR ID (the IE is M). Downlink Data Service Information and DL Data Packets Size
// are not read.
std::optional<std::vector<std::uint16_t>>
decode_downlink_data_report_pdr_ids(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.41: Usage Report Trigger -- 2-octet bitmask, same octet-pair convention as
// Reporting Triggers but a different bit assignment per the real spec (confirmed independently,
// not assumed identical). This project only distinguishes the two triggers its flow can produce.
enum class UsageReportTriggerValue : std::uint8_t {
    VolumeThreshold,
    VolumeQuotaExhausted,
    Other,
};
UsageReportTriggerValue decode_usage_report_trigger(const std::vector<std::uint8_t>& value);
// ADR-0050 Stage 2: UPF-side encoders for the two real triggers its own datapath can detect (see
// gtpu_decap.bpf.c's urr_state/usage_report_event) -- no encoder for Other, since UPF itself never
// produces that value (it exists only as decode_usage_report_trigger's fallback for bit patterns
// this project doesn't otherwise model).
std::vector<std::uint8_t> encode_usage_report_trigger_volth();
std::vector<std::uint8_t> encode_usage_report_trigger_volqu();
// ADR-0071: TERMR (Termination Report, octet 6 bit 4) -- real spec text explicitly names this the
// trigger for "a usage report being reported (in a Sx Session Deletion Response) for a URR due to
// the termination of the Sx session" (the exact case this project's Session Deletion handling
// uses it for), confirmed directly against the spec figure, not assumed from the bit's name alone.
std::vector<std::uint8_t> encode_usage_report_trigger_termr();

// The following (TS 29.244 Create/Update/Remove QER, Create/Update/Remove BAR) support ADR-0071's
// gap-closure Tier 1d: real per-session QoS enforcement (QER) and real BAR protocol-level
// bookkeeping. Byte layouts confirmed directly against the real spec PDF (specs/PFCP/29244-e30.pdf
// V14.3.0), same discipline as every other IE in this file -- see each function's own citation.

// TS 29.244 §8.2.75: QER ID -- Unsigned32, same real "bit 8 of octet 5 = 0 for dynamically-CP-
// allocated" convention as FAR ID/URR ID (confirmed identical spec text, not assumed identical
// from the IE type numbers alone) -- reuses that exact codec shape.
std::vector<std::uint8_t> encode_qer_id(std::uint32_t id);
std::optional<std::uint32_t> decode_qer_id(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.57: BAR ID -- real, confirmed DIFFERENT shape from QER/FAR/URR ID: a single
// octet (range 0-255), no CP-allocated-bit convention exists for it in the real spec text at all
// (checked, not assumed identical to the 4-octet IDs above).
std::vector<std::uint8_t> encode_bar_id(std::uint8_t id);
std::optional<std::uint8_t> decode_bar_id(const std::vector<std::uint8_t>& value);

// TS 29.244 V19.6.0 §8.2.89 QFI (first user: the SMF downlink QER, ADR-0642) -- one octet, spare
// bits 8-7, the QFI value in bits 6-1 (encoded as in TS 38.415 5.5.3.3). In a Create QER it asks
// the UPF to mark downlink packets of the associated PDRs with this QFI (§5.4.2, "the mapping of DL
// traffic to QoS flows is achieved by configuring QERs with QFI(s)"). decode_qfi ignores the spare
// bits.
std::vector<std::uint8_t> encode_qfi(std::uint8_t qfi);
std::optional<std::uint8_t> decode_qfi(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.7: Gate Status -- 1 octet, UL Gate in bits 4-3, DL Gate in bits 2-1 (real bit
// positions, confirmed from the real spec figure, not assumed). OPEN=0, CLOSED=1 both real Table
// 8.2.7-1/8.2.7-2 values; the real spec's own reserved values 2-3 are not encoded by this project
// and decode as CLOSED per the spec's own "shall be interpreted as the value '1'" fallback rule.
struct GateStatus {
    bool ul_closed = false;
    bool dl_closed = false;
};
std::vector<std::uint8_t> encode_gate_status(const GateStatus& v);
std::optional<GateStatus> decode_gate_status(const std::vector<std::uint8_t>& value);

// TS 29.244 §8.2.8: MBR (Maximum Bitrate) -- real fixed 10 octets: 5-octet UL MBR + 5-octet DL
// MBR, each a binary integer in real units of kbps (1000 bps -- confirmed from the real spec
// text, not assumed to be plain bps). 5 octets comfortably fits in std::uint64_t (max real value
// 2^40-1 kbps).
struct Mbr {
    std::uint64_t ul_kbps = 0;
    std::uint64_t dl_kbps = 0;
};
std::vector<std::uint8_t> encode_mbr(const Mbr& v);
std::optional<Mbr> decode_mbr(const std::vector<std::uint8_t>& value);
// TS 29.244 8.2.9 GBR: the layout and unit of the MBR.
std::vector<std::uint8_t> encode_gbr(const Mbr& v);
std::optional<Mbr> decode_gbr(const std::vector<std::uint8_t>& value);

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): real TS 29.244 §8.2.56 Outer
// Header Creation -- the IE a downlink FAR's own Forwarding Parameters uses to instruct UPF to
// GTP-U-encapsulate outgoing packets toward a real peer (a gNB, in this project's own N3 use).
// Real byte layout: 2-octet Outer Header Creation Description (bitmask; this project only ever
// sets bit 5/1, "GTP-U/UDP/IPv4"), then TEID (4 octets, present because the GTP-U bit is set),
// then IPv4 Address (4 octets, present because the IPv4 bit is implied by GTP-U/UDP/IPv4) -- no
// IPv6/Port Number octets, this project's only real address family and encapsulation choice.
std::vector<std::uint8_t> encode_outer_header_creation_gtpu_ipv4(std::uint32_t teid,
                                                                 std::array<std::uint8_t, 4> ipv4);

// TS 29.244 8.2.64: GTP-U/UDP/IPv4 (0). Extension headers such as the PDU Session Container are
// kept for the G-PDU that is sent on.
std::vector<std::uint8_t> encode_outer_header_removal_gtpu_ipv4();
struct OuterHeaderCreationGtpuIpv4 {
    std::uint32_t teid = 0;
    std::array<std::uint8_t, 4> ipv4{};
};
std::optional<OuterHeaderCreationGtpuIpv4>
decode_outer_header_creation_gtpu_ipv4(const std::vector<std::uint8_t>& value);

} // namespace pfcp_core
