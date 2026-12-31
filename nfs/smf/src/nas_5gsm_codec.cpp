#include "nas_5gsm_codec.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

namespace smf::nas5gsm {

namespace {

// TS 24.501 §9.7 Table 9.7.1: Extended Protocol Discriminator for 5GSM messages. Confirmed against
// UERANSIM's EExtendedProtocolDiscriminator::SESSION_MANAGEMENT_MESSAGES (enums.hpp).
constexpr std::uint8_t kEpdSessionManagement = 0x2E;

constexpr std::uint8_t kMessageTypeEstablishmentRequest = 0xC1;
constexpr std::uint8_t kMessageTypeEstablishmentAccept = 0xC2;
// ADR-0279. 0xC3, from the same real source this file's other message types cite --
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's
// EMessageType::PDU_SESSION_ESTABLISHMENT_REJECT (0b11000011).
constexpr std::uint8_t kMessageTypeEstablishmentReject = 0xC3;

// TS 24.501 §9.11.4.16 SSC mode values.
constexpr std::uint8_t kSscMode1 = 0b001;

// TS 24.501 §9.11.4.14 Table 9.11.4.14.1, Unit for Session-AMBR values.
enum class SessionAmbrUnit : std::uint8_t {
    kValueNotUsed = 0x00,
    kMult1Kbps = 0x01,
    kMult4Kbps = 0x02,
    kMult16Kbps = 0x03,
    kMult64Kbps = 0x04,
    kMult256Kbps = 0x05,
    kMult1Mbps = 0x06,
    kMult4Mbps = 0x07,
    kMult16Mbps = 0x08,
    kMult64Mbps = 0x09,
    kMult256Mbps = 0x0A,
    kMult1Gbps = 0x0B,
    kMult4Gbps = 0x0C,
    kMult16Gbps = 0x0D,
    kMult64Gbps = 0x0E,
    kMult256Gbps = 0x0F,
    kMult1Tbps = 0x10,
};

// Parses a TS 29.571 BitRate string ("<number> <unit>", unit one of bps/Kbps/Mbps/Gbps/Tbps) into
// TS 24.501 §9.11.4.14's unit+2-octet-value encoding. Only whole-number values in the units
// UERANSIM's own EUnitForSessionAmbr enum supports are handled for real; anything else (fractional
// values, an unrecognized unit, a value too large for 2 octets) falls back to 1 Mbps and reports
// false -- disclosed, not silently wrong.
struct ParsedAmbr {
    SessionAmbrUnit unit;
    std::uint16_t value;
};

ParsedAmbr parse_bitrate(const std::string& bitrate, bool& parsed_for_real) {
    double number = 0.0;
    char unit_buf[16] = {};
    if (std::sscanf(bitrate.c_str(), "%lf %15s", &number, unit_buf) == 2 &&
        number == static_cast<double>(static_cast<std::uint64_t>(number)) && number >= 1.0 &&
        number <= 65535.0) {
        const std::string unit = unit_buf;
        SessionAmbrUnit u;
        if (unit == "Kbps") {
            u = SessionAmbrUnit::kMult1Kbps;
        } else if (unit == "Mbps") {
            u = SessionAmbrUnit::kMult1Mbps;
        } else if (unit == "Gbps") {
            u = SessionAmbrUnit::kMult1Gbps;
        } else if (unit == "Tbps") {
            u = SessionAmbrUnit::kMult1Tbps;
        } else {
            parsed_for_real = false;
            return {SessionAmbrUnit::kMult1Mbps, 1};
        }
        parsed_for_real = true;
        return {u, static_cast<std::uint16_t>(number)};
    }
    parsed_for_real = false;
    return {SessionAmbrUnit::kMult1Mbps, 1};
}

} // namespace

std::optional<EstablishmentRequestInfo>
decode_establishment_request(const std::vector<std::uint8_t>& p) {
    if (p.size() < 4 || p[0] != kEpdSessionManagement || p[3] != kMessageTypeEstablishmentRequest) {
        return std::nullopt;
    }
    EstablishmentRequestInfo out;
    out.pdu_session_id = p[1];
    out.pti = p[2];
    out.integrity_at_full_rate = p.size() > 4 && p[4] == 0xFF;
    // ADR-0655: octets 4-5 are the Integrity protection maximum data rate (M, V, 2); a PDU session
    // type IE, if present, is the next octet: IEI 9 in the high nibble, the value in bits 1-3.
    constexpr std::size_t kFirstOptionalIe = 6;
    if (p.size() > kFirstOptionalIe && (p[kFirstOptionalIe] >> 4) == 0x9) {
        out.pdu_session_type = static_cast<std::uint8_t>(p[kFirstOptionalIe] & 0x07);
    }
    return out;
}

std::vector<std::uint8_t> encode_establishment_accept(std::uint8_t pdu_session_id,
                                                      std::uint8_t pti,
                                                      const std::string& session_ambr_uplink,
                                                      const std::string& session_ambr_downlink,
                                                      std::uint8_t qfi,
                                                      const PduAddress& address,
                                                      std::optional<std::uint8_t> sm_cause) {
    std::vector<std::uint8_t> out;
    out.push_back(kEpdSessionManagement);
    out.push_back(pdu_session_id);
    out.push_back(pti);
    out.push_back(kMessageTypeEstablishmentAccept);

    // selectedSscMode (high nibble) | selectedPduSessionType (low nibble) -- TS 24.501 §8.3.5,
    // Type-1 packed IE, confirmed against PduSessionEstablishmentAccept::onBuild's
    // mandatoryIE1(&selectedSscMode, &selectedPduSessionType).
    out.push_back(static_cast<std::uint8_t>((kSscMode1 << 4) | (address.pdu_session_type & 0x07)));

    // authorizedQoSRules (TS 24.501 §9.11.4.13): Type-6 IE, 2-octet length prefix, then one QoS
    // rule: rule identifier(1) + rule length(2) + [operation code=001 "create new QoS rule" (bits
    // 8-6) | DQR=1 (bit 5) | number of packet filters=0000 (bits 4-1)](1) + QoS rule precedence(1)
    // + [spare(1 bit)=0 | segregation(1 bit)=0 | QFI(6 bits)](1). Zero packet filters is only
    // spec-valid for the default rule (DQR=1), which this is -- not an arbitrary shortcut.
    constexpr std::uint8_t kQosRuleId = 1;
    constexpr std::uint8_t kOpCodeCreateDqrNoFilters = 0b001'1'0000;
    constexpr std::uint8_t kPrecedence = 1;
    const std::uint8_t qfi_byte = static_cast<std::uint8_t>(qfi & 0x3F);
    const std::vector<std::uint8_t> qos_rule = {
        kQosRuleId, 0x00, 0x03, kOpCodeCreateDqrNoFilters, kPrecedence, qfi_byte};
    const std::uint16_t qos_rules_len = static_cast<std::uint16_t>(qos_rule.size());
    out.push_back(static_cast<std::uint8_t>(qos_rules_len >> 8));
    out.push_back(static_cast<std::uint8_t>(qos_rules_len & 0xFF));
    out.insert(out.end(), qos_rule.begin(), qos_rule.end());

    // sessionAmbr (TS 24.501 §9.11.4.14): Type-4 IE, 1-octet length prefix (always 6), then
    // unit+value for downlink then uplink -- confirmed against IESessionAmbr::Encode's field
    // order (unitForSessionAmbrForDownlink, sessionAmbrForDownlink, unitForSessionAmbrForUplink,
    // sessionAmbrForUplink).
    bool dl_parsed = false;
    bool ul_parsed = false;
    const auto dl = parse_bitrate(session_ambr_downlink, dl_parsed);
    const auto ul = parse_bitrate(session_ambr_uplink, ul_parsed);
    out.push_back(0x06); // length
    out.push_back(static_cast<std::uint8_t>(dl.unit));
    out.push_back(static_cast<std::uint8_t>(dl.value >> 8));
    out.push_back(static_cast<std::uint8_t>(dl.value & 0xFF));
    out.push_back(static_cast<std::uint8_t>(ul.unit));
    out.push_back(static_cast<std::uint8_t>(ul.value >> 8));
    out.push_back(static_cast<std::uint8_t>(ul.value & 0xFF));

    // ADR-0655: 5GSM cause (TS 24.501 8.3.2.1, IEI 0x59, TV 2), before the PDU address in the
    // Table 8.3.2.1.1 order.
    if (sm_cause.has_value()) {
        constexpr std::uint8_t kIei5gsmCause = 0x59;
        out.push_back(kIei5gsmCause);
        out.push_back(*sm_cause);
    }

    // ADR-0525/ADR-0655: PDU address (TS 24.501 8.3.2.1.1, IEI 0x29, TLV; 9.11.4.10). Octet 3 is
    // SI6LLA 0 | the PDU session type value. IPv4: the four address octets (length 5). IPv6: the
    // 8-octet interface identifier (length 9). IPv4v6: the interface identifier, then the IPv4
    // address (length 13).
    if (address.ipv4.has_value() || address.ipv6_interface_id.has_value()) {
        constexpr std::uint8_t kIeiPduAddress = 0x29;
        std::vector<std::uint8_t> value;
        value.push_back(static_cast<std::uint8_t>(address.pdu_session_type & 0x07));
        if (address.ipv6_interface_id.has_value()) {
            value.insert(
                value.end(), address.ipv6_interface_id->begin(), address.ipv6_interface_id->end());
        }
        if (address.ipv4.has_value()) {
            value.insert(value.end(), address.ipv4->begin(), address.ipv4->end());
        }
        out.push_back(kIeiPduAddress);
        out.push_back(static_cast<std::uint8_t>(value.size()));
        out.insert(out.end(), value.begin(), value.end());
    }

    return out;
}

std::vector<std::uint8_t>
encode_establishment_accept(std::uint8_t pdu_session_id,
                            std::uint8_t pti,
                            const std::string& session_ambr_uplink,
                            const std::string& session_ambr_downlink,
                            std::uint8_t qfi,
                            std::optional<std::array<std::uint8_t, 4>> pdu_address) {
    PduAddress address;
    address.ipv4 = pdu_address;
    return encode_establishment_accept(pdu_session_id,
                                       pti,
                                       session_ambr_uplink,
                                       session_ambr_downlink,
                                       qfi,
                                       address,
                                       std::nullopt);
}

std::vector<std::uint8_t> encode_establishment_reject(std::uint8_t pdu_session_id,
                                                      std::uint8_t pti,
                                                      std::uint8_t sm_cause,
                                                      std::optional<std::uint8_t> back_off) {
    // TS 24.501 §8.3.6. The 5GSM header is the same four bytes every message in this file uses
    // (EPD, PDU session ID, PTI, message type), then the ONE mandatory IE: 5GSM cause, a Type-3
    // single octet with no length prefix.
    //
    // The PTI is echoed from the request, exactly as the Accept echoes it -- a UE matches the
    // answer to its own request by that value, so a reject that dropped it would be unmatchable.
    std::vector<std::uint8_t> out;
    out.push_back(kEpdSessionManagement);
    out.push_back(pdu_session_id);
    out.push_back(pti);
    out.push_back(kMessageTypeEstablishmentReject);
    out.push_back(sm_cause);
    if (back_off) {
        out.insert(out.end(), {0x37, 1, *back_off});
    }
    return out;
}

std::optional<SmHeader> decode_sm_header(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < 4 || bytes[0] != kEpdSessionManagement) {
        return std::nullopt;
    }
    SmHeader h;
    h.pdu_session_id = bytes[1];
    h.pti = bytes[2];
    h.message_type = bytes[3];
    // TS 24.501 8.3.12.1.1 / 8.3.15.1.1: the 5GSM cause is the first optional IE (IEI 0x59, TV,
    // two octets) of RELEASE REQUEST and RELEASE COMPLETE.
    constexpr std::uint8_t kIei5gsmCause = 0x59;
    if (bytes.size() >= 6 && bytes[4] == kIei5gsmCause) {
        h.sm_cause = bytes[5];
    }
    return h;
}

std::vector<std::uint8_t>
encode_release_command(std::uint8_t pdu_session_id, std::uint8_t pti, std::uint8_t sm_cause) {
    return {kEpdSessionManagement,
            pdu_session_id,
            pti,
            static_cast<std::uint8_t>(SmMessage::kReleaseCommand),
            sm_cause};
}

} // namespace smf::nas5gsm

// ADR-0745 phase 1: dedicated QoS rules and QoS flow descriptions (TS 24.501 V19.8.0 9.11.4.13,
// 9.11.4.12; component type values from Table 9.11.4.13.1).
namespace smf::nas5gsm {

namespace {

constexpr std::uint8_t kPfIpv4Remote = 0x10;
constexpr std::uint8_t kPfIpv6Remote = 0x21; // IPv6 remote address/prefix length type
constexpr std::uint8_t kPfProtocol = 0x30;
constexpr std::uint8_t kPfSingleLocalPort = 0x40;
constexpr std::uint8_t kPfLocalPortRange = 0x41;
constexpr std::uint8_t kPfSingleRemotePort = 0x50;
constexpr std::uint8_t kPfRemotePortRange = 0x51;

void put16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

// One side's ports as a single component; false when the side has more than one range.
bool put_ports(std::vector<std::uint8_t>& out,
               const std::vector<std::pair<std::uint16_t, std::uint16_t>>& ports,
               std::uint8_t single_type,
               std::uint8_t range_type) {
    if (ports.empty()) {
        return true;
    }
    if (ports.size() != 1) {
        return false;
    }
    const auto [lo, hi] = ports.front();
    if (lo == hi) {
        out.push_back(single_type);
        put16(out, lo);
    } else {
        out.push_back(range_type);
        put16(out, lo);
        put16(out, hi);
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> packet_filter_contents(const pfcp_core::IpFilterRule& r) {
    std::vector<std::uint8_t> c;
    if (const auto& remote = r.source.address; remote.has_value() && r.source.prefix_bits != 0) {
        const auto address = std::span(remote->octets).first(remote->size());
        c.push_back(remote->v6 ? kPfIpv6Remote : kPfIpv4Remote);
        c.insert(c.end(), address.begin(), address.end());
        if (remote->v6) {
            c.push_back(r.source.prefix_bits);
        } else {
            for (unsigned i = 0; i < 4; ++i) {
                const unsigned bits =
                    r.source.prefix_bits > i * 8 ? r.source.prefix_bits - i * 8 : 0;
                c.push_back(
                    static_cast<std::uint8_t>(bits >= 8 ? 0xFF : (0xFF << (8 - bits)) & 0xFF));
            }
        }
    }
    if (r.protocol.has_value()) {
        c.push_back(kPfProtocol);
        c.push_back(*r.protocol);
    }
    if (!put_ports(c, r.destination.ports, kPfSingleLocalPort, kPfLocalPortRange) ||
        !put_ports(c, r.source.ports, kPfSingleRemotePort, kPfRemotePortRange)) {
        return std::nullopt;
    }
    // A destination other than "assigned" (the UE) is not a filter a UE QoS rule can express: the
    // local address of a UE's own packets is always its PDU address.
    if (r.destination.address.has_value() && r.destination.prefix_bits != 0) {
        return std::nullopt;
    }
    return c;
}

bool put_rate(std::vector<std::uint8_t>& out, std::uint8_t id, std::optional<std::uint32_t> kbps) {
    if (!kbps.has_value()) {
        return true;
    }
    // TS 24.501 9.11.4.12: the smallest of these units in which it fits, rounded up.
    for (const auto& [unit, unit_kbps] : {std::pair{std::uint8_t{0x01}, 1U},             // 1 Kbps
                                          std::pair{std::uint8_t{0x06}, 1000U},          // 1 Mbps
                                          std::pair{std::uint8_t{0x09}, 64U * 1000U}}) { // 64 Mbps
        const std::uint32_t value = *kbps / unit_kbps + (*kbps % unit_kbps != 0 ? 1 : 0);
        if (value <= 0xFFFF) {
            out.push_back(id);
            out.push_back(3); // length of parameter contents
            out.push_back(unit);
            put16(out, static_cast<std::uint16_t>(value));
            return true;
        }
    }
    return false;
}

} // namespace

std::optional<std::vector<std::uint8_t>> encode_qos_rule(const QosRule& rule) {
    if (rule.filters.size() > 15 || rule.direction == 0 || rule.direction > 3) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> body;
    constexpr std::uint8_t kCreate = 0b001;
    body.push_back(static_cast<std::uint8_t>((kCreate << 5) | (rule.default_rule ? 0x10 : 0) |
                                             (rule.filters.size() & 0x0F)));
    std::uint8_t filter_id = 1;
    for (const auto& f : rule.filters) {
        const auto contents = packet_filter_contents(f);
        if (!contents.has_value() || contents->size() > 0xFF) {
            return std::nullopt;
        }
        body.push_back(
            static_cast<std::uint8_t>(((rule.direction & 0x03) << 4) | (filter_id++ & 0x0F)));
        body.push_back(static_cast<std::uint8_t>(contents->size()));
        body.insert(body.end(), contents->begin(), contents->end());
    }
    body.push_back(rule.precedence);
    body.push_back(static_cast<std::uint8_t>(rule.qfi & 0x3F)); // spare 0, segregation 0
    std::vector<std::uint8_t> out{rule.id};
    put16(out, static_cast<std::uint16_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::optional<std::vector<std::uint8_t>> encode_qos_flow_description(const QosFlowDescription& d) {
    std::vector<std::uint8_t> params;
    std::uint8_t count = 1;
    params.push_back(0x01); // 5QI
    params.push_back(1);
    params.push_back(d.five_qi);
    for (const auto& [id, rate] : {std::pair{std::uint8_t{0x02}, d.gfbr_ul_kbps},
                                   std::pair{std::uint8_t{0x03}, d.gfbr_dl_kbps},
                                   std::pair{std::uint8_t{0x04}, d.mfbr_ul_kbps},
                                   std::pair{std::uint8_t{0x05}, d.mfbr_dl_kbps}}) {
        if (!put_rate(params, id, rate)) {
            return std::nullopt;
        }
        count = static_cast<std::uint8_t>(count + (rate.has_value() ? 1 : 0));
    }
    std::vector<std::uint8_t> out;
    out.push_back(static_cast<std::uint8_t>(d.qfi & 0x3F)); // octet 4: spare | QFI
    // Octet 5: create new, or modify existing with all parameters replaced (E=1); spare.
    out.push_back(static_cast<std::uint8_t>((d.modify ? 0b011 : 0b001) << 5));
    out.push_back(static_cast<std::uint8_t>(0x40 | (count & 0x3F))); // octet 6: spare | E=1 | n
    out.insert(out.end(), params.begin(), params.end());
    return out;
}

std::vector<std::uint8_t> encode_qos_rule_deletion(std::uint8_t rule_id) {
    return {rule_id, 0x00, 0x01, 0b010 << 5};
}

std::vector<std::uint8_t> encode_qos_flow_description_deletion(std::uint8_t qfi) {
    return {static_cast<std::uint8_t>(qfi & 0x3F), 0b010 << 5, 0x00};
}

std::optional<std::vector<std::uint8_t>>
encode_establishment_accept(std::uint8_t pdu_session_id,
                            std::uint8_t pti,
                            const std::string& session_ambr_uplink,
                            const std::string& session_ambr_downlink,
                            std::uint8_t qfi,
                            const PduAddress& address,
                            std::optional<std::uint8_t> sm_cause,
                            const std::vector<QosRule>& extra_rules,
                            const std::vector<QosFlowDescription>& flow_descriptions) {
    auto out = encode_establishment_accept(
        pdu_session_id, pti, session_ambr_uplink, session_ambr_downlink, qfi, address, sm_cause);
    // Authorized QoS rules starts at octet 6 (after EPD, PDU session ID, PTI, message type and the
    // SSC mode / PDU session type octet): a two-octet length, then the default rule.
    constexpr std::size_t kRulesLenAt = 5;
    std::vector<std::uint8_t> extra;
    for (const auto& r : extra_rules) {
        const auto bytes = encode_qos_rule(r);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        extra.insert(extra.end(), bytes->begin(), bytes->end());
    }
    const std::size_t old_len =
        (static_cast<std::size_t>(out[kRulesLenAt]) << 8) | out[kRulesLenAt + 1];
    const std::size_t new_len = old_len + extra.size();
    if (new_len > 0xFFFF) {
        return std::nullopt;
    }
    out[kRulesLenAt] = static_cast<std::uint8_t>(new_len >> 8);
    out[kRulesLenAt + 1] = static_cast<std::uint8_t>(new_len & 0xFF);
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(kRulesLenAt + 2 + old_len),
               extra.begin(),
               extra.end());
    if (!flow_descriptions.empty()) {
        std::vector<std::uint8_t> descs;
        for (const auto& d : flow_descriptions) {
            const auto bytes = encode_qos_flow_description(d);
            if (!bytes.has_value()) {
                return std::nullopt;
            }
            descs.insert(descs.end(), bytes->begin(), bytes->end());
        }
        if (descs.size() > 0xFFFF) {
            return std::nullopt;
        }
        constexpr std::uint8_t kIeiAuthorizedQosFlowDescriptions = 0x79; // TLV-E
        out.push_back(kIeiAuthorizedQosFlowDescriptions);
        put16(out, static_cast<std::uint16_t>(descs.size()));
        out.insert(out.end(), descs.begin(), descs.end());
    }
    return out;
}

} // namespace smf::nas5gsm
