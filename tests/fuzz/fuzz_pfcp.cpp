// libFuzzer harness for libs/pfcp-core's decode paths (ADR-0761, track B9): the PFCP header
// (TS 29.244 7.2.2), the IE TLV region (7.2.3) and every IE value decoder the SMF and UPF call on
// bytes received over N4. Grouped IEs are decoded by callers with decode_ies on the IE's value, so
// the harness does the same one level down. Also the IPFilterRule parser (ADR-0745), which reads
// the flow description inside an SDF Filter IE.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/pfd_ies.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

namespace {

void decode_every_value(const std::vector<std::uint8_t>& v) {
    using namespace pfcp_core;
    (void)decode_cause(v);
    (void)decode_recovery_time_stamp(v);
    (void)decode_node_report_type(v);
    (void)decode_interface_value(v);
    (void)decode_pdr_id(v);
    (void)decode_precedence(v);
    (void)decode_far_id(v);
    (void)decode_apply_action_has_forward(v);
    (void)decode_f_teid_choose_id(v);
    (void)decode_ue_ip_address_ipv4(v);
    (void)decode_ue_ip_address(v);
    (void)decode_f_teid_allocated_ipv4(v);
    (void)decode_f_teid_is_choose_request(v);
    (void)decode_f_seid_ipv4(v);
    (void)decode_urr_id(v);
    (void)decode_ur_seqn(v);
    (void)decode_volume_total(v);
    (void)decode_report_type_has_usage_report(v);
    (void)decode_report_type_has_downlink_data_report(v);
    (void)decode_usage_report_trigger(v);
    (void)decode_qer_id(v);
    (void)decode_bar_id(v);
    (void)decode_qfi(v);
    (void)decode_gate_status(v);
    (void)decode_mbr(v);
    (void)decode_application_id(v);
    (void)decode_pfd_contents(v);
    (void)decode_sdf_filter(v);
}

void decode_region(const std::vector<std::uint8_t>& region, int depth) {
    const auto ies = pfcp_core::decode_ies(region);
    if (!ies.has_value()) {
        return;
    }
    for (const auto& ie : *ies) {
        decode_every_value(ie.value);
        if (depth < 2) {
            decode_region(ie.value, depth + 1); // as for a Grouped IE
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::vector<std::uint8_t> bytes(data, data + size);

    std::size_t offset = 0;
    std::uint16_t ies_length = 0;
    const auto header = pfcp_core::decode_header(bytes, offset, ies_length);
    if (header.has_value() && offset <= bytes.size()) {
        const std::size_t end =
            offset + ies_length <= bytes.size() ? offset + ies_length : bytes.size();
        const std::vector<std::uint8_t> region(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                               bytes.begin() + static_cast<std::ptrdiff_t>(end));
        decode_region(region, 0);
    }

    // The IE region and the value decoders on their own, without a valid header.
    decode_region(bytes, 1);
    decode_every_value(bytes);
    (void)pfcp_core::parse_ip_filter_rule(std::string(bytes.begin(), bytes.end()));
    return 0;
}
