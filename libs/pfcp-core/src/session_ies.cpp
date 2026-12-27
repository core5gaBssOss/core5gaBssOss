#include "pfcp_core/session_ies.hpp"

#include <algorithm>
#include <cstddef>

namespace pfcp_core {

std::vector<std::uint8_t> encode_source_interface(InterfaceValue v) {
    return {static_cast<std::uint8_t>(static_cast<std::uint8_t>(v) & 0x0F)};
}

std::vector<std::uint8_t> encode_destination_interface(InterfaceValue v) {
    return {static_cast<std::uint8_t>(static_cast<std::uint8_t>(v) & 0x0F)};
}

std::optional<InterfaceValue> decode_interface_value(const std::vector<std::uint8_t>& value) {
    if (value.size() != 1) {
        return std::nullopt;
    }
    return static_cast<InterfaceValue>(value[0] & 0x0F);
}

std::vector<std::uint8_t> encode_pdr_id(std::uint16_t id) {
    return {static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>(id & 0xFF)};
}

std::optional<std::uint16_t> decode_pdr_id(const std::vector<std::uint8_t>& value) {
    if (value.size() != 2) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(value[0]) << 8) | value[1]);
}

std::vector<std::uint8_t> encode_precedence(std::uint32_t value) {
    return {
        static_cast<std::uint8_t>((value >> 24) & 0xFF),
        static_cast<std::uint8_t>((value >> 16) & 0xFF),
        static_cast<std::uint8_t>((value >> 8) & 0xFF),
        static_cast<std::uint8_t>(value & 0xFF),
    };
}

std::optional<std::uint32_t> decode_precedence(const std::vector<std::uint8_t>& value) {
    if (value.size() != 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

std::vector<std::uint8_t> encode_far_id(std::uint32_t id) {
    return {
        static_cast<std::uint8_t>((id >> 24) & 0xFF),
        static_cast<std::uint8_t>((id >> 16) & 0xFF),
        static_cast<std::uint8_t>((id >> 8) & 0xFF),
        static_cast<std::uint8_t>(id & 0xFF),
    };
}

std::optional<std::uint32_t> decode_far_id(const std::vector<std::uint8_t>& value) {
    if (value.size() != 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

namespace {
constexpr std::uint8_t kApplyActionForwBit = 0x02; // bit 2 - FORW
} // namespace

std::vector<std::uint8_t> encode_apply_action_forward() {
    return {kApplyActionForwBit};
}

bool decode_apply_action_has_forward(const std::vector<std::uint8_t>& value) {
    return value.size() == 1 && (value[0] & kApplyActionForwBit) != 0;
}

namespace {
constexpr std::uint8_t kApplyActionDropBit = 0x01; // bit 1 - DROP
constexpr std::uint8_t kApplyActionBuffBit = 0x04; // bit 3 - BUFF
constexpr std::uint8_t kApplyActionNocpBit = 0x08; // bit 4 - NOCP
} // namespace

std::vector<std::uint8_t> encode_apply_action_buffer_notify_cp() {
    return {static_cast<std::uint8_t>(kApplyActionBuffBit | kApplyActionNocpBit)};
}

std::vector<std::uint8_t> encode_outer_header_removal_gtpu_ipv4() {
    return {0};
}

std::vector<std::uint8_t> encode_apply_action_drop() {
    return {kApplyActionDropBit};
}

std::optional<ApplyAction> decode_apply_action(const std::vector<std::uint8_t>& value) {
    if (value.empty()) {
        return std::nullopt;
    }
    return ApplyAction{.drop = (value[0] & kApplyActionDropBit) != 0,
                       .forw = (value[0] & kApplyActionForwBit) != 0,
                       .buff = (value[0] & kApplyActionBuffBit) != 0,
                       .nocp = (value[0] & kApplyActionNocpBit) != 0};
}

namespace {
constexpr std::uint8_t kFTeidV4Bit = 0x01;
constexpr std::uint8_t kFTeidChBit = 0x04;
constexpr std::uint8_t kFTeidChidBit = 0x08;
} // namespace

std::vector<std::uint8_t> encode_f_teid_choose_ipv4() {
    return {kFTeidV4Bit | kFTeidChBit};
}

std::vector<std::uint8_t> encode_f_teid_choose_ipv4(std::uint8_t choose_id) {
    return {kFTeidV4Bit | kFTeidChBit | kFTeidChidBit, choose_id};
}

std::optional<std::uint8_t> decode_f_teid_choose_id(const std::vector<std::uint8_t>& value) {
    if (value.size() < 2 || (value[0] & kFTeidChBit) == 0 || (value[0] & kFTeidChidBit) == 0) {
        return std::nullopt;
    }
    return value[1];
}

std::vector<std::uint8_t> encode_ue_ip_address_ipv4(std::array<std::uint8_t, 4> ipv4,
                                                    bool destination) {
    constexpr std::uint8_t kV4 = 0x02; // bit 2
    constexpr std::uint8_t kSd = 0x04; // bit 3, S/D
    return {static_cast<std::uint8_t>(kV4 | (destination ? kSd : 0)),
            ipv4[0],
            ipv4[1],
            ipv4[2],
            ipv4[3]};
}

std::optional<UeIpAddressIpv4> decode_ue_ip_address_ipv4(const std::vector<std::uint8_t>& value) {
    constexpr std::uint8_t kV4 = 0x02; // bit 2
    constexpr std::uint8_t kSd = 0x04; // bit 3, S/D
    if (value.size() < 5 || (value[0] & kV4) == 0) {
        return std::nullopt;
    }
    return UeIpAddressIpv4{{value[1], value[2], value[3], value[4]}, (value[0] & kSd) != 0};
}

namespace {
constexpr std::uint8_t kUeIpV6 = 0x01;    // bit 1
constexpr std::uint8_t kUeIpV4 = 0x02;    // bit 2
constexpr std::uint8_t kUeIpSd = 0x04;    // bit 3
constexpr std::uint8_t kUeIpIpv6d = 0x08; // bit 4
constexpr std::uint8_t kUeIpChv4 = 0x10;  // bit 5
constexpr std::uint8_t kUeIpChv6 = 0x20;  // bit 6
constexpr std::uint8_t kUeIpIp6pl = 0x40; // bit 7

bool ue_ip_flags_valid(bool v4, bool v6, bool chv4, bool chv6, bool ipv6d, bool ip6pl) {
    // Bits 1-2: V4/V6 "then the CHV4/CHV6 bit shall not be set". Bit 4: IPv6D "only applicable
    // ... when the V6 bit or CHV6 bit is set". Bit 7: IP6PL only with V6 or CHV6 "and the IPv6D
    // bit is set to 0".
    if ((v4 && chv4) || (v6 && chv6)) {
        return false;
    }
    if ((ipv6d || ip6pl) && !(v6 || chv6)) {
        return false;
    }
    return !(ipv6d && ip6pl);
}
} // namespace

std::vector<std::uint8_t> encode_ue_ip_address(const UeIpAddress& ue_ip) {
    const bool v4 = ue_ip.ipv4.has_value();
    const bool v6 = ue_ip.ipv6.has_value();
    const bool ipv6d = ue_ip.ipv6_prefix_delegation_bits.has_value();
    const bool ip6pl = ue_ip.ipv6_prefix_length.has_value();
    if (!ue_ip_flags_valid(v4, v6, ue_ip.choose_ipv4, ue_ip.choose_ipv6, ipv6d, ip6pl)) {
        return {};
    }
    std::uint8_t flags = 0;
    flags |= v6 ? kUeIpV6 : 0;
    flags |= v4 ? kUeIpV4 : 0;
    flags |= ue_ip.destination ? kUeIpSd : 0;
    flags |= ipv6d ? kUeIpIpv6d : 0;
    flags |= ue_ip.choose_ipv4 ? kUeIpChv4 : 0;
    flags |= ue_ip.choose_ipv6 ? kUeIpChv6 : 0;
    flags |= ip6pl ? kUeIpIp6pl : 0;
    std::vector<std::uint8_t> out{flags};
    if (v4) {
        out.insert(out.end(), ue_ip.ipv4->begin(), ue_ip.ipv4->end());
    }
    if (v6) {
        out.insert(out.end(), ue_ip.ipv6->begin(), ue_ip.ipv6->end());
    }
    if (ipv6d) {
        out.push_back(*ue_ip.ipv6_prefix_delegation_bits);
    }
    if (ip6pl) {
        out.push_back(*ue_ip.ipv6_prefix_length);
    }
    return out;
}

std::optional<UeIpAddress> decode_ue_ip_address(const std::vector<std::uint8_t>& value) {
    if (value.empty()) {
        return std::nullopt;
    }
    const std::uint8_t flags = value[0];
    const bool v4 = (flags & kUeIpV4) != 0;
    const bool v6 = (flags & kUeIpV6) != 0;
    const bool ipv6d = (flags & kUeIpIpv6d) != 0;
    const bool ip6pl = (flags & kUeIpIp6pl) != 0;
    UeIpAddress out;
    out.destination = (flags & kUeIpSd) != 0;
    out.choose_ipv4 = (flags & kUeIpChv4) != 0;
    out.choose_ipv6 = (flags & kUeIpChv6) != 0;
    if (!ue_ip_flags_valid(v4, v6, out.choose_ipv4, out.choose_ipv6, ipv6d, ip6pl)) {
        return std::nullopt;
    }
    const std::size_t needed =
        1 + (v4 ? 4u : 0u) + (v6 ? 16u : 0u) + (ipv6d ? 1u : 0u) + (ip6pl ? 1u : 0u);
    if (value.size() < needed) {
        return std::nullopt;
    }
    std::size_t at = 1;
    if (v4) {
        std::array<std::uint8_t, 4> a{};
        std::copy_n(value.begin() + static_cast<std::ptrdiff_t>(at), 4, a.begin());
        out.ipv4 = a;
        at += 4;
    }
    if (v6) {
        std::array<std::uint8_t, 16> a{};
        std::copy_n(value.begin() + static_cast<std::ptrdiff_t>(at), 16, a.begin());
        out.ipv6 = a;
        at += 16;
    }
    if (ipv6d) {
        out.ipv6_prefix_delegation_bits = value[at++];
    }
    if (ip6pl) {
        out.ipv6_prefix_length = value[at++];
    }
    return out;
}

std::vector<std::uint8_t> encode_f_teid_allocated_ipv4(std::uint32_t teid,
                                                       std::array<std::uint8_t, 4> ipv4) {
    std::vector<std::uint8_t> out;
    out.push_back(kFTeidV4Bit);
    out.push_back(static_cast<std::uint8_t>((teid >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(teid & 0xFF));
    out.insert(out.end(), ipv4.begin(), ipv4.end());
    return out;
}

std::optional<FTeidAllocated> decode_f_teid_allocated_ipv4(const std::vector<std::uint8_t>& value) {
    if (value.size() != 9 || (value[0] & kFTeidChBit) != 0 || (value[0] & kFTeidV4Bit) == 0) {
        return std::nullopt;
    }
    FTeidAllocated out;
    out.teid = (static_cast<std::uint32_t>(value[1]) << 24) |
               (static_cast<std::uint32_t>(value[2]) << 16) |
               (static_cast<std::uint32_t>(value[3]) << 8) | static_cast<std::uint32_t>(value[4]);
    out.ipv4 = {value[5], value[6], value[7], value[8]};
    return out;
}

bool decode_f_teid_is_choose_request(const std::vector<std::uint8_t>& value) {
    return !value.empty() && (value[0] & kFTeidChBit) != 0;
}

namespace {
constexpr std::uint8_t kFSeidV4Bit = 0x02;
} // namespace

std::vector<std::uint8_t> encode_f_seid_ipv4(const FSeid& f_seid) {
    std::vector<std::uint8_t> out;
    out.push_back(kFSeidV4Bit);
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>((f_seid.seid >> shift) & 0xFF));
    }
    out.insert(out.end(), f_seid.ipv4.begin(), f_seid.ipv4.end());
    return out;
}

std::optional<FSeid> decode_f_seid_ipv4(const std::vector<std::uint8_t>& value) {
    if (value.size() != 13 || (value[0] & kFSeidV4Bit) == 0) {
        return std::nullopt;
    }
    FSeid out;
    std::uint64_t seid = 0;
    for (int i = 0; i < 8; ++i) {
        seid = (seid << 8) | value[static_cast<std::size_t>(1 + i)];
    }
    out.seid = seid;
    out.ipv4 = {value[9], value[10], value[11], value[12]};
    return out;
}

std::vector<std::uint8_t> encode_urr_id(std::uint32_t id) {
    return {
        static_cast<std::uint8_t>((id >> 24) & 0xFF),
        static_cast<std::uint8_t>((id >> 16) & 0xFF),
        static_cast<std::uint8_t>((id >> 8) & 0xFF),
        static_cast<std::uint8_t>(id & 0xFF),
    };
}

std::optional<std::uint32_t> decode_urr_id(const std::vector<std::uint8_t>& value) {
    if (value.size() != 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

std::vector<std::uint8_t> encode_ur_seqn(std::uint32_t seqn) {
    return {
        static_cast<std::uint8_t>((seqn >> 24) & 0xFF),
        static_cast<std::uint8_t>((seqn >> 16) & 0xFF),
        static_cast<std::uint8_t>((seqn >> 8) & 0xFF),
        static_cast<std::uint8_t>(seqn & 0xFF),
    };
}

std::optional<std::uint32_t> decode_ur_seqn(const std::vector<std::uint8_t>& value) {
    if (value.size() != 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

namespace {
constexpr std::uint8_t kMeasurementMethodDuratBit = 0x01; // bit 1 - DURAT (ADR-0806)
constexpr std::uint8_t kMeasurementMethodVolumBit = 0x02; // bit 2 - VOLUM
constexpr std::uint8_t kMeasurementMethodEventBit = 0x04; // bit 3 - EVENT (ADR-0806)
constexpr std::uint8_t kReportingTriggersTimth = 0x04;    // octet 5, bit 3 - TIMTH (ADR-0806)
constexpr std::uint8_t kReportingTriggersTimqu = 0x02;    // octet 6, bit 2 - TIMQU (ADR-0806)
constexpr std::uint8_t kReportingTriggersVolth = 0x02;    // octet 5, bit 2 - VOLTH
constexpr std::uint8_t kReportingTriggersVolqu = 0x01;    // octet 6, bit 1 - VOLQU
constexpr std::uint8_t kVolumeTovolBit = 0x01;          // octet 5, bit 1 - TOVOL (all 3 volume IEs)
constexpr std::uint8_t kVolumeUlvolBit = 0x02;          // octet 5, bit 2 - ULVOL
constexpr std::uint8_t kVolumeDlvolBit = 0x04;          // octet 5, bit 3 - DLVOL
constexpr std::uint8_t kReportTypeUsar = 0x02;          // bit 2 - USAR
constexpr std::uint8_t kUsageReportTriggerVolth = 0x02; // octet 5, bit 2 - VOLTH
constexpr std::uint8_t kUsageReportTriggerVolqu = 0x01; // octet 6, bit 1 - VOLQU
constexpr std::uint8_t kUsageReportTriggerTermr = 0x08; // octet 6, bit 4 - TERMR
constexpr std::uint8_t kUsageReportTriggerTimth = 0x04; // octet 5, bit 3 - TIMTH (ADR-0806)
constexpr std::uint8_t kUsageReportTriggerTimqu = 0x02; // octet 6, bit 2 - TIMQU (ADR-0806)
} // namespace

std::vector<std::uint8_t> encode_measurement_method_volume() {
    return {kMeasurementMethodVolumBit};
}

std::vector<std::uint8_t> encode_measurement_method(const MeasurementMethod& method) {
    std::uint8_t octet = 0;
    if (method.durat) {
        octet |= kMeasurementMethodDuratBit;
    }
    if (method.volum) {
        octet |= kMeasurementMethodVolumBit;
    }
    if (method.event) {
        octet |= kMeasurementMethodEventBit;
    }
    return {octet};
}

std::optional<MeasurementMethod> decode_measurement_method(const std::vector<std::uint8_t>& value) {
    if (value.empty()) {
        return std::nullopt;
    }
    MeasurementMethod out;
    out.durat = (value[0] & kMeasurementMethodDuratBit) != 0;
    out.volum = (value[0] & kMeasurementMethodVolumBit) != 0;
    out.event = (value[0] & kMeasurementMethodEventBit) != 0;
    if (!out.durat && !out.volum && !out.event) {
        return std::nullopt;
    }
    return out;
}

std::vector<std::uint8_t> encode_reporting_triggers(const ReportingTriggerFlags& flags) {
    std::uint8_t octet5 = 0;
    std::uint8_t octet6 = 0;
    if (flags.volth) {
        octet5 |= kReportingTriggersVolth;
    }
    if (flags.timth) {
        octet5 |= kReportingTriggersTimth;
    }
    if (flags.volqu) {
        octet6 |= kReportingTriggersVolqu;
    }
    if (flags.timqu) {
        octet6 |= kReportingTriggersTimqu;
    }
    return {octet5, octet6};
}

std::vector<std::uint8_t> encode_seconds(std::uint32_t seconds) {
    return {
        static_cast<std::uint8_t>((seconds >> 24) & 0xFF),
        static_cast<std::uint8_t>((seconds >> 16) & 0xFF),
        static_cast<std::uint8_t>((seconds >> 8) & 0xFF),
        static_cast<std::uint8_t>(seconds & 0xFF),
    };
}

std::optional<std::uint32_t> decode_seconds(const std::vector<std::uint8_t>& value) {
    if (value.size() < 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

std::vector<std::uint8_t> encode_reporting_triggers_volume() {
    return {kReportingTriggersVolth, kReportingTriggersVolqu};
}

std::vector<std::uint8_t> encode_volume_total(std::uint64_t total_octets) {
    std::vector<std::uint8_t> out;
    out.push_back(kVolumeTovolBit);
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>((total_octets >> shift) & 0xFF));
    }
    return out;
}

std::optional<std::uint64_t> decode_volume_total(const std::vector<std::uint8_t>& value) {
    // Figure 8.2.44-1: Total Volume, when present, is octets 6 to 13, before any other field.
    if (value.size() < 9 || (value[0] & kVolumeTovolBit) == 0) {
        return std::nullopt;
    }
    std::uint64_t total = 0;
    for (int i = 0; i < 8; ++i) {
        total = (total << 8) | value[static_cast<std::size_t>(1 + i)];
    }
    return total;
}

std::vector<std::uint8_t> encode_volume_measurement(std::uint64_t total_octets,
                                                    std::uint64_t uplink_octets,
                                                    std::uint64_t downlink_octets) {
    std::vector<std::uint8_t> out;
    out.reserve(25);
    out.push_back(kVolumeTovolBit | kVolumeUlvolBit | kVolumeDlvolBit);
    for (const std::uint64_t field : {total_octets, uplink_octets, downlink_octets}) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<std::uint8_t>((field >> shift) & 0xFF));
        }
    }
    return out;
}

bool decode_report_type_has_usage_report(const std::vector<std::uint8_t>& value) {
    return !value.empty() && (value[0] & kReportTypeUsar) != 0;
}

std::vector<std::uint8_t> encode_report_type_usage_report() {
    return {kReportTypeUsar};
}

namespace {
constexpr std::uint8_t kReportTypeDldr = 0x01; // bit 1 - DLDR
} // namespace

bool decode_report_type_has_downlink_data_report(const std::vector<std::uint8_t>& value) {
    return !value.empty() && (value[0] & kReportTypeDldr) != 0;
}

std::vector<std::uint8_t> encode_report_type_downlink_data_report() {
    return {kReportTypeDldr};
}

std::optional<std::vector<std::uint16_t>>
decode_downlink_data_report_pdr_ids(const std::vector<std::uint8_t>& value) {
    const auto ies = decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    std::vector<std::uint16_t> pdr_ids;
    for (const auto& ie : *ies) {
        if (ie.type == static_cast<std::uint16_t>(IeType::PdrId)) {
            const auto id = decode_pdr_id(ie.value);
            if (!id.has_value()) {
                return std::nullopt;
            }
            pdr_ids.push_back(*id);
        }
    }
    if (pdr_ids.empty()) {
        return std::nullopt;
    }
    return pdr_ids;
}

UsageReportTriggerValue decode_usage_report_trigger(const std::vector<std::uint8_t>& value) {
    if (value.size() >= 1 && (value[0] & kUsageReportTriggerVolth) != 0) {
        return UsageReportTriggerValue::VolumeThreshold;
    }
    if (value.size() >= 2 && (value[1] & kUsageReportTriggerVolqu) != 0) {
        return UsageReportTriggerValue::VolumeQuotaExhausted;
    }
    return UsageReportTriggerValue::Other;
}

std::vector<std::uint8_t> encode_usage_report_trigger_volth() {
    return {kUsageReportTriggerVolth, 0x00};
}

std::vector<std::uint8_t> encode_usage_report_trigger_volqu() {
    return {0x00, kUsageReportTriggerVolqu};
}

std::vector<std::uint8_t> encode_usage_report_triggers(const UsageReportTriggerFlags& flags) {
    std::uint8_t octet5 = 0;
    std::uint8_t octet6 = 0;
    if (flags.volth) {
        octet5 |= kUsageReportTriggerVolth;
    }
    if (flags.timth) {
        octet5 |= kUsageReportTriggerTimth;
    }
    if (flags.volqu) {
        octet6 |= kUsageReportTriggerVolqu;
    }
    if (flags.timqu) {
        octet6 |= kUsageReportTriggerTimqu;
    }
    if (flags.termr) {
        octet6 |= kUsageReportTriggerTermr;
    }
    return {octet5, octet6};
}

UsageReportTriggerFlags decode_usage_report_triggers(const std::vector<std::uint8_t>& value) {
    UsageReportTriggerFlags out;
    if (!value.empty()) {
        out.volth = (value[0] & kUsageReportTriggerVolth) != 0;
        out.timth = (value[0] & kUsageReportTriggerTimth) != 0;
    }
    if (value.size() >= 2) {
        out.volqu = (value[1] & kUsageReportTriggerVolqu) != 0;
        out.timqu = (value[1] & kUsageReportTriggerTimqu) != 0;
        out.termr = (value[1] & kUsageReportTriggerTermr) != 0;
    }
    return out;
}

std::vector<std::uint8_t> encode_usage_report_trigger_termr() {
    return {0x00, kUsageReportTriggerTermr};
}

// --- ADR-0071 (gap-closure Tier 1d): QER ID, BAR ID, Gate Status, MBR ---

std::vector<std::uint8_t> encode_qer_id(std::uint32_t id) {
    return {
        static_cast<std::uint8_t>((id >> 24) & 0xFF),
        static_cast<std::uint8_t>((id >> 16) & 0xFF),
        static_cast<std::uint8_t>((id >> 8) & 0xFF),
        static_cast<std::uint8_t>(id & 0xFF),
    };
}

std::optional<std::uint32_t> decode_qer_id(const std::vector<std::uint8_t>& value) {
    if (value.size() != 4) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(value[0]) << 24) |
           (static_cast<std::uint32_t>(value[1]) << 16) |
           (static_cast<std::uint32_t>(value[2]) << 8) | static_cast<std::uint32_t>(value[3]);
}

std::vector<std::uint8_t> encode_bar_id(std::uint8_t id) {
    return {id};
}

std::optional<std::uint8_t> decode_bar_id(const std::vector<std::uint8_t>& value) {
    if (value.size() != 1) {
        return std::nullopt;
    }
    return value[0];
}

std::vector<std::uint8_t> encode_qfi(std::uint8_t qfi) {
    return {static_cast<std::uint8_t>(qfi & 0x3F)};
}

std::optional<std::uint8_t> decode_qfi(const std::vector<std::uint8_t>& value) {
    if (value.empty()) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(value[0] & 0x3F);
}

namespace {
constexpr std::uint8_t kGateStatusUlShift = 2; // bits 4-3
constexpr std::uint8_t kGateStatusDlShift = 0; // bits 2-1
constexpr std::uint8_t kGateStatusMask = 0x03;
} // namespace

std::vector<std::uint8_t> encode_gate_status(const GateStatus& v) {
    std::uint8_t octet = 0;
    if (v.ul_closed) {
        octet |= (0x01 << kGateStatusUlShift);
    }
    if (v.dl_closed) {
        octet |= (0x01 << kGateStatusDlShift);
    }
    return {octet};
}

std::optional<GateStatus> decode_gate_status(const std::vector<std::uint8_t>& value) {
    if (value.size() != 1) {
        return std::nullopt;
    }
    GateStatus out;
    // Real spec rule (Table 8.2.7-1/8.2.7-2): 0=OPEN, 1=CLOSED, 2-3 reserved-for-future-use and
    // "shall be interpreted as the value '1'" (CLOSED) if received -- so any non-zero 2-bit field
    // means closed, not just the literal value 1.
    out.ul_closed = ((value[0] >> kGateStatusUlShift) & kGateStatusMask) != 0;
    out.dl_closed = ((value[0] >> kGateStatusDlShift) & kGateStatusMask) != 0;
    return out;
}

std::vector<std::uint8_t> encode_mbr(const Mbr& v) {
    std::vector<std::uint8_t> out(10);
    for (int i = 0; i < 5; ++i) {
        out[static_cast<std::size_t>(4 - i)] =
            static_cast<std::uint8_t>((v.ul_kbps >> (8 * i)) & 0xFF);
    }
    for (int i = 0; i < 5; ++i) {
        out[static_cast<std::size_t>(9 - i)] =
            static_cast<std::uint8_t>((v.dl_kbps >> (8 * i)) & 0xFF);
    }
    return out;
}

std::optional<Mbr> decode_mbr(const std::vector<std::uint8_t>& value) {
    if (value.size() != 10) {
        return std::nullopt;
    }
    Mbr out;
    for (int i = 0; i < 5; ++i) {
        out.ul_kbps = (out.ul_kbps << 8) | value[static_cast<std::size_t>(i)];
    }
    for (int i = 0; i < 5; ++i) {
        out.dl_kbps = (out.dl_kbps << 8) | value[static_cast<std::size_t>(5 + i)];
    }
    return out;
}

std::vector<std::uint8_t> encode_gbr(const Mbr& v) {
    return encode_mbr(v);
}
std::optional<Mbr> decode_gbr(const std::vector<std::uint8_t>& value) {
    return decode_mbr(value);
}

namespace {
// TS 29.244 §8.2.56 Table 8.2.56-1: octet 5 bit 1 = "GTP-U/UDP/IPv4" -- this project's only real
// encapsulation choice, same real bit-position convention encode_f_teid_allocated_ipv4's own
// kFTeidV4Bit comment already establishes for a different IE.
constexpr std::uint8_t kOhcGtpuIpv4Bit = 0x01;
} // namespace

std::vector<std::uint8_t> encode_outer_header_creation_gtpu_ipv4(std::uint32_t teid,
                                                                 std::array<std::uint8_t, 4> ipv4) {
    std::vector<std::uint8_t> out;
    out.push_back(kOhcGtpuIpv4Bit);
    out.push_back(0x00); // octet 6: spare, no other bits this project ever sets
    out.push_back(static_cast<std::uint8_t>((teid >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(teid & 0xFF));
    out.insert(out.end(), ipv4.begin(), ipv4.end());
    return out;
}

std::optional<OuterHeaderCreationGtpuIpv4>
decode_outer_header_creation_gtpu_ipv4(const std::vector<std::uint8_t>& value) {
    if (value.size() != 10 || (value[0] & kOhcGtpuIpv4Bit) == 0) {
        return std::nullopt;
    }
    OuterHeaderCreationGtpuIpv4 out;
    out.teid = (static_cast<std::uint32_t>(value[2]) << 24) |
               (static_cast<std::uint32_t>(value[3]) << 16) |
               (static_cast<std::uint32_t>(value[4]) << 8) | static_cast<std::uint32_t>(value[5]);
    out.ipv4 = {value[6], value[7], value[8], value[9]};
    return out;
}

} // namespace pfcp_core
