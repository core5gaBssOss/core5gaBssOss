#include "relay_rules.hpp"

#include <optional>

#include "downlink_rule.hpp"
#include "pcc_flows.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

namespace smf::relay {

namespace {

using pfcp_core::IeType;
using pfcp_core::InterfaceValue;
using Bytes = std::vector<std::uint8_t>;

static_assert(kToGnbFarId == kDlFarId);

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

Bytes pdr(std::uint16_t id, InterfaceValue from, std::uint8_t choose_id, std::uint32_t far_id) {
    constexpr std::uint32_t kPrecedence = 100;
    Bytes pdi;
    put(pdi, IeType::SourceInterface, pfcp_core::encode_source_interface(from));
    put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(choose_id));
    Bytes out;
    put(out, IeType::PdrId, pfcp_core::encode_pdr_id(id));
    put(out, IeType::Precedence, pfcp_core::encode_precedence(kPrecedence));
    put(out, IeType::Pdi, pdi);
    // Clause 8.2.64: the G-PDU of the one tunnel goes, a new one is made for the other.
    put(out, IeType::OuterHeaderRemoval, pfcp_core::encode_outer_header_removal_gtpu_ipv4());
    put(out, IeType::FarId, pfcp_core::encode_far_id(far_id));
    return out;
}

Bytes discarding_far(std::uint32_t id) {
    Bytes out;
    put(out, IeType::FarId, pfcp_core::encode_far_id(id));
    put(out, IeType::ApplyAction, pfcp_core::encode_apply_action_drop());
    return out;
}

Bytes forwarding_update(std::uint32_t far_id, InterfaceValue to, const ulcl::Tunnel& tunnel) {
    Bytes parameters;
    put(parameters, IeType::DestinationInterface, pfcp_core::encode_destination_interface(to));
    put(parameters,
        IeType::OuterHeaderCreation,
        pfcp_core::encode_outer_header_creation_gtpu_ipv4(tunnel.teid, tunnel.ipv4));
    Bytes far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(far_id));
    put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
    put(far, IeType::UpdateForwardingParameters, parameters);
    Bytes out;
    put(out, IeType::UpdateFar, far);
    return out;
}

} // namespace

std::vector<std::uint8_t> establishment_rules() {
    Bytes ies;
    put(ies,
        IeType::CreatePdr,
        pdr(kFromGnbPdrId, InterfaceValue::Access, pcc::kChooseId, pcc::kUplinkFarId));
    put(ies,
        IeType::CreatePdr,
        pdr(ulcl::kFromAnchorPdrId, InterfaceValue::Core, ulcl::kN9ChooseId, kToGnbFarId));
    put(ies, IeType::CreateFar, discarding_far(pcc::kUplinkFarId));
    put(ies, IeType::CreateFar, discarding_far(kToGnbFarId));
    return ies;
}

std::vector<std::uint8_t> uplink_to(const ulcl::Tunnel& anchor) {
    return forwarding_update(pcc::kUplinkFarId, InterfaceValue::Core, anchor);
}

std::vector<std::uint8_t> downlink_to(const ulcl::Tunnel& gnb) {
    return forwarding_update(kToGnbFarId, InterfaceValue::Access, gnb);
}

} // namespace smf::relay
