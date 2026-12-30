#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pfcp_core/sdf_filter.hpp"

// Minimal TS 24.501 5GSM (Session Management) NAS codec, SMF's side of the PDU Session
// Establishment procedure (TS 23.502 §4.3.2.2.1 steps 5-11). SMF is the only NF in this project
// that decodes/encodes real 5GSM content -- AMF deliberately stays opaque to it (see
// nfs/amf/src/nas_codec.hpp's decode_ul_nas_transport comment) and only routes the raw bytes
// between the UE and here, via SmContextCreateData.n1SmMsg (request direction) and
// Namf_Communication's N1N2MessageTransfer (response direction, TS29518_Namf_Communication.yaml).
//
// Byte layouts confirmed against UERANSIM's real, independent implementation -- the same
// arms-length reference-oracle methodology as every other NAS codec in this project (ADR-0016):
// simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp (PduSessionEstablishmentRequest::onBuild/
// PduSessionEstablishmentAccept::onBuild, EncodeSm's header field order), src/lib/nas/base.hpp
// (Type-1/3/4/6 IE encoding rules), src/lib/nas/enums.hpp (EPD/message type/PDU session type/SSC
// mode/session-AMBR unit values), src/lib/nas/ie6.cpp (confirms IEQoSRules is treated as an
// opaque octet string by UERANSIM -- its internal structure is never validated by the peer this
// project interops with, though this codec still encodes a genuinely spec-shaped rule, not
// arbitrary bytes, per CLAUDE.md's non-fabrication rule).
//
// See docs/DECISIONS.md ADR-0038.

namespace smf::nas5gsm {

// TS 24.501 V19.8.0 9.11.4.11 Table 9.11.4.11.1, PDU session type values (ADR-0655).
inline constexpr std::uint8_t kPduSessionTypeIpv4 = 0b001;
inline constexpr std::uint8_t kPduSessionTypeIpv6 = 0b010;
inline constexpr std::uint8_t kPduSessionTypeIpv4v6 = 0b011;

struct EstablishmentRequestInfo {
    std::uint8_t pdu_session_id = 0;
    std::uint8_t pti = 0; // Procedure Transaction Identity, TS 24.501 §9.6 -- must be echoed back
                          // in the Accept.
    // ADR-0655: the PDU session type IE (TS 24.501 8.3.1.1, IEI 9-, TV 1, optional), the UE's
    // requested type; std::nullopt when the UE did not include it.
    std::optional<std::uint8_t> pdu_session_type;
    // ADR-1019: the UE can protect the integrity of its uplink at full rate (9.11.4.7), not only at
    // 64 kbps.
    bool integrity_at_full_rate = false;
};

// ADR-0655: what the Accept's Selected PDU session type and PDU address IE (TS 24.501 9.11.4.10)
// carry. IPv4: `ipv4`; IPv6: `ipv6_interface_id`, the interface identifier for the UE's IPv6 link
// local address; IPv4v6: both. Neither set: no PDU address IE.
struct PduAddress {
    std::uint8_t pdu_session_type = kPduSessionTypeIpv4;
    std::optional<std::array<std::uint8_t, 4>> ipv4;
    std::optional<std::array<std::uint8_t, 8>> ipv6_interface_id;
};

// Decodes the 5GSM message header (EPD, PDU session ID, PTI, message type) of a PDU Session
// Establishment Request (TS 24.501 §8.3.1) and, ADR-0655, its PDU session type IE: the first
// optional IE of Table 8.3.1.1.1, right after the mandatory 2-octet Integrity protection maximum
// data rate. The rest of the IE list (sscMode/smCapability/...) is not decoded. Disclosed,
// deliberate scope: this build always responds with a fixed IPv4/ SSC-mode-1 Accept matching
// UERANSIM's own hardcoded request content (its sendEstablishmentRequest unconditionally rejects
// any config.type != IPV4 before even building the message -- see establishment.cpp), so nothing
// else in the request currently affects what SMF sends back. std::nullopt if the bytes aren't
// shaped like a PDU Session Establishment Request.
std::optional<EstablishmentRequestInfo>
decode_establishment_request(const std::vector<std::uint8_t>& p);

// Encodes a real TS 24.501 §8.3.5 PDU Session Establishment Accept: PDU session type IPv4, SSC
// mode 1 (this build's only supported combination, matching the request), one QoS rule, and
// session-AMBR.
//
// The QoS rule is minimal but genuinely spec-valid, not an arbitrary shortcut: TS 24.501
// §9.11.4.13 permits (and requires, for the default rule) zero packet filters when the rule is
// the QoS rule associated with the default QoS rule (DQR bit = 1) -- this is that rule, operation
// code "create new QoS rule", precedence 1, no packet filter list.
//
// session_ambr_uplink/downlink: TS 29.571 BitRate strings (e.g. "1 Gbps") as returned by PCF's
// real SmPolicyDecision.sessRules[...].authSessAmbr -- NOT fabricated here, parsed from what PCF
// actually decided. Only the units UERANSIM's own EUnitForSessionAmbr enum supports (bps through
// Gbps, powers of 4/1000 per TS 24.501 §9.11.4.14 Table 9.11.4.14.1) are parsed; an unparseable
// string falls back to 1 Mbps, disclosed via the returned bool (true = parsed for real).
// qfi: TS 24.501 §9.11.4.13's QoS Flow Identifier (6 bits, 0-63) -- this build derives it from
// PCF's real AuthorizedDefaultQos.n5qi (5QI), NOT a fabricated value, though a real network would
// allocate QFI via separate QoS flow binding rather than reusing the 5QI numerically -- disclosed
// simplification, no QoS flow binding subsystem exists in this project.
std::vector<std::uint8_t>
encode_establishment_accept(std::uint8_t pdu_session_id,
                            std::uint8_t pti,
                            const std::string& session_ambr_uplink,
                            const std::string& session_ambr_downlink,
                            std::uint8_t qfi,
                            // ADR-0525: TS 24.501 9.11.4.10 PDU address
                            // (IEI 0x29, TLV), PDU session type IPv4.
                            std::optional<std::array<std::uint8_t, 4>> pdu_address = std::nullopt);

// ADR-0655: the same Accept for any IP PDU session type. `address.pdu_session_type` is the
// Selected PDU session type (TS 24.501 6.4.1.3), the PDU address IE is built from `address`, and
// `sm_cause` (5GSM cause IE, IEI 0x59, TV 2) is #50 "PDU session type IPv4 only allowed" or #51
// "PDU session type IPv6 only allowed" when the SMF narrowed a requested IPv4v6.
std::vector<std::uint8_t> encode_establishment_accept(std::uint8_t pdu_session_id,
                                                      std::uint8_t pti,
                                                      const std::string& session_ambr_uplink,
                                                      const std::string& session_ambr_downlink,
                                                      std::uint8_t qfi,
                                                      const PduAddress& address,
                                                      std::optional<std::uint8_t> sm_cause);

// Encodes a real TS 24.501 §8.3.6 PDU Session Establishment Reject (ADR-0279) -- what a UE is
// owed when its session cannot be established, in place of the Accept.
//
// sm_cause: TS 24.501 §9.11.4.2 5GSM cause. The slice-admission case is 0x45
// (INSUFFICIENT_RESOURCES_FOR_SPECIFIC_SLICE), read from
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's ESmCause, the same real source this
// file's message types come from.
//
// back_off: the Back-off timer value IE (8.3.3.2, IEI 0x37), a GPRS timer 3 (ADR-0939).
//
// Unsecured by construction, like the Accept: a 5GSM message is carried inside a 5GMM
// DlNasTransport, and it is that OUTER message AMF protects with the NAS security context. This
// container is the payload, not a NAS message on the wire by itself.
std::vector<std::uint8_t>
encode_establishment_reject(std::uint8_t pdu_session_id,
                            std::uint8_t pti,
                            std::uint8_t sm_cause,
                            std::optional<std::uint8_t> back_off = std::nullopt);

// ADR-0523: the UE- and network-requested PDU session release messages (TS 24.501 6.3.3, 6.4.3).
// Message types from TS 24.501 table 9.7.2: RELEASE REQUEST 0xD1, RELEASE COMMAND 0xD3, RELEASE
// COMPLETE 0xD4.
enum class SmMessage : std::uint8_t {
    kReleaseRequest = 0xD1,
    kReleaseCommand = 0xD3,
    kReleaseComplete = 0xD4,
};

// The 5GSM header (EPD, PDU session ID, PTI, message type) of a received message, plus the
// optional 5GSM cause (IEI 0x59, TV) when present. std::nullopt if the bytes are not a 5GSM
// message. Only the header and the cause are read; Extended PCO is ignored.
struct SmHeader {
    std::uint8_t pdu_session_id = 0;
    std::uint8_t pti = 0;
    std::uint8_t message_type = 0;
    std::optional<std::uint8_t> sm_cause;
};
std::optional<SmHeader> decode_sm_header(const std::vector<std::uint8_t>& bytes);

// TS 24.501 8.3.14 PDU SESSION RELEASE COMMAND with its one mandatory IE, the 5GSM cause (V).
// `pti` is the RELEASE REQUEST's PTI when the release answers one, else 0 ("No procedure
// transaction identity assigned", TS 24.501 6.3.3.2). No optional IE is sent (no back-off timer,
// no Access type: single-access sessions only).
std::vector<std::uint8_t>
encode_release_command(std::uint8_t pdu_session_id, std::uint8_t pti, std::uint8_t sm_cause);

// ADR-0745 phase 1: a dedicated QoS rule and its QoS flow, for the voice PCC rule of an IMS PDU
// session, signalled to the UE in the PDU Session Establishment Accept next to the default rule.
//
// TS 24.501 V19.8.0 9.11.4.13 QoS rule: identifier, length, [operation code | DQR | number of
// packet filters], packet filters ([spare | direction | identifier], length, components),
// precedence, [spare | segregation | QFI]. Packet filter components (Table 9.11.4.13.1, read from
// the spec): 0x10 IPv4 remote address (address + mask), 0x30 protocol identifier, 0x40 single
// local port, 0x41 local port range, 0x50 single remote port, 0x51 remote port range. "Local" is
// the UE, "remote" the other end, so an IPFilterRule written as for downlink (source = remote,
// destination = the UE, ADR-0745) maps its source to the remote components and its destination
// ports to the local ones; "assigned" (the UE's own address) needs no component.
struct QosRule {
    std::uint8_t id = 0;
    std::uint8_t precedence = 0;
    std::uint8_t qfi = 0;
    bool default_rule = false; // DQR
    // Packet filter direction (9.11.4.13): 1 downlink only, 2 uplink only, 3 bidirectional.
    std::uint8_t direction = 3;
    std::vector<pfcp_core::IpFilterRule> filters; // at most 15 (4-bit count)
};

// TS 24.501 9.11.4.12 QoS flow description, "create new QoS flow description" with the parameter
// list (E bit 1): 5QI (01H) and, for a GBR flow, GFBR/MFBR uplink/downlink (02H-05H), each a unit
// octet (01H = multiples of 1 Kbps) and a two-octet value.
struct QosFlowDescription {
    std::uint8_t qfi = 0;
    std::uint8_t five_qi = 0;
    std::optional<std::uint32_t> gfbr_ul_kbps;
    std::optional<std::uint32_t> gfbr_dl_kbps;
    std::optional<std::uint32_t> mfbr_ul_kbps;
    std::optional<std::uint32_t> mfbr_dl_kbps;
    bool modify = false; // ADR-0879: "modify existing" and not "create new"
};

// The bytes of one QoS rule, or std::nullopt when it cannot be expressed: more than 15 filters, a
// filter with more than one port range on one side (one component of each type per filter), or
// a rate above 65535 times 64 Mbps.
std::optional<std::vector<std::uint8_t>> encode_qos_rule(const QosRule& rule);
std::optional<std::vector<std::uint8_t>> encode_qos_flow_description(const QosFlowDescription& d);

// ADR-0837: "delete existing QoS rule" (rule operation code 010, no packet filters; the precedence
// and QFI fields "shall not be included", 9.11.4.13) and "delete existing QoS flow description"
// (operation code 010, E bit 0, no parameters, 9.11.4.12).
std::vector<std::uint8_t> encode_qos_rule_deletion(std::uint8_t rule_id);
std::vector<std::uint8_t> encode_qos_flow_description_deletion(std::uint8_t qfi);

// The Accept above, plus `extra_rules` after the default rule in Authorized QoS rules and
// `flow_descriptions` as Authorized QoS flow descriptions (Table 8.3.2.1.1, IEI 0x79, TLV-E,
// after the PDU address). std::nullopt if an extra rule or description cannot be encoded.
std::optional<std::vector<std::uint8_t>>
encode_establishment_accept(std::uint8_t pdu_session_id,
                            std::uint8_t pti,
                            const std::string& session_ambr_uplink,
                            const std::string& session_ambr_downlink,
                            std::uint8_t qfi,
                            const PduAddress& address,
                            std::optional<std::uint8_t> sm_cause,
                            const std::vector<QosRule>& extra_rules,
                            const std::vector<QosFlowDescription>& flow_descriptions);

} // namespace smf::nas5gsm
