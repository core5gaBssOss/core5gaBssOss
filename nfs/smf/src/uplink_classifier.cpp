#include "uplink_classifier.hpp"

#include "downlink_rule.hpp"
#include "n4u.hpp"
#include "pfcp_core/ie.hpp"

namespace smf::ulcl {

namespace {

using pfcp_core::IeType;
using Bytes = std::vector<std::uint8_t>;

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

Bytes far(std::uint32_t id,
          const Bytes& action,
          pfcp_core::InterfaceValue to,
          const std::optional<Tunnel>& tunnel = std::nullopt) {
    Bytes parameters;
    put(parameters, IeType::DestinationInterface, pfcp_core::encode_destination_interface(to));
    if (tunnel.has_value()) {
        put(parameters,
            IeType::OuterHeaderCreation,
            pfcp_core::encode_outer_header_creation_gtpu_ipv4(tunnel->teid, tunnel->ipv4));
    }
    Bytes out;
    put(out, IeType::FarId, pfcp_core::encode_far_id(id));
    put(out, IeType::ApplyAction, action);
    put(out, IeType::ForwardingParameters, parameters);
    return out;
}

Bytes pdr(std::uint16_t id,
          pfcp_core::InterfaceValue from,
          std::uint8_t choose_id,
          const pfcp_core::UeAddresses& ue,
          bool downlink,
          std::uint32_t far_id,
          bool traffic_endpoint = false) {
    constexpr std::uint32_t kPrecedence = 100; // the session's default rule, as without an UL CL
    Bytes pdi;
    put(pdi, IeType::SourceInterface, pfcp_core::encode_source_interface(from));
    if (traffic_endpoint) {
        put(pdi, IeType::TrafficEndpointId, {pcc::kN3EndpointId});
    } else {
        put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(choose_id));
        put(pdi,
            IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address(
                {.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix, .destination = downlink}));
    }
    Bytes out;
    put(out, IeType::PdrId, pfcp_core::encode_pdr_id(id));
    put(out, IeType::Precedence, pfcp_core::encode_precedence(kPrecedence));
    put(out, IeType::Pdi, pdi);
    put(out, IeType::FarId, pfcp_core::encode_far_id(far_id));
    put(out, IeType::QerId, pfcp_core::encode_qer_id(pcc::kSessionQerId));
    return out;
}

} // namespace

std::vector<std::uint8_t> establishment_rules(const Session& session) {
    using pfcp_core::InterfaceValue;
    Bytes ies;
    put(ies,
        IeType::CreatePdr,
        pdr(1,
            InterfaceValue::Access,
            pcc::kChooseId,
            session.ue,
            false,
            pcc::kUplinkFarId,
            session.traffic_endpoint));
    put(ies,
        IeType::CreatePdr,
        pdr(kFromAnchorPdrId, InterfaceValue::Core, kN9ChooseId, session.ue, true, kDlFarId));
    put(ies,
        IeType::CreateFar,
        far(pcc::kUplinkFarId,
            pfcp_core::encode_apply_action_forward(),
            InterfaceValue::Core,
            session.anchor));
    put(ies,
        IeType::CreateFar,
        far(kDlFarId, pfcp_core::encode_apply_action_drop(), InterfaceValue::Access));
    put(ies,
        IeType::CreateFar,
        far(pcc::kLocalFarId, pfcp_core::encode_apply_action_forward(), InterfaceValue::Core));

    Bytes qer;
    put(qer, IeType::QerId, pfcp_core::encode_qer_id(pcc::kSessionQerId));
    put(qer, IeType::GateStatus, pfcp_core::encode_gate_status({}));
    if (session.ambr.has_value()) {
        put(qer, IeType::Mbr, pfcp_core::encode_mbr(*session.ambr));
    }
    put(qer, IeType::Qfi, pfcp_core::encode_qfi(session.qfi));
    put(ies, IeType::CreateQer, qer);

    pcc::append_establishment_ies(ies,
                                  session.flows,
                                  session.ue,
                                  session.granted_octets,
                                  session.time_grants,
                                  /*session_qer=*/true,
                                  session.traffic_endpoint);
    if (session.traffic_endpoint) { // Table 7.5.2.7-1
        Bytes endpoint;
        put(endpoint, IeType::TrafficEndpointId, {pcc::kN3EndpointId});
        put(endpoint, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(pcc::kChooseId));
        put(endpoint,
            IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address(
                {.ipv4 = session.ue.ipv4, .ipv6 = session.ue.ipv6_prefix, .destination = false}));
        put(ies, IeType::CreateTrafficEndpoint, endpoint);
    }
    if (session.smf.has_value()) {
        n4u::append_from_ue_rules(ies, *session.smf);
    }
    return ies;
}

} // namespace smf::ulcl
