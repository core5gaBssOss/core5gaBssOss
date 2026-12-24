#include "n9.hpp"

#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

namespace upf::n9 {

void Table::set_anchor(std::uint32_t session_teid, const Anchor& anchor) {
    const std::lock_guard lock(mutex_);
    sessions_[session_teid].anchor = anchor;
}

std::optional<Anchor> Table::anchor(std::uint32_t session_teid) const {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    return it == sessions_.end() ? std::nullopt : it->second.anchor;
}

void Table::add_tunnel(std::uint32_t n9_teid, std::uint32_t session_teid) {
    const std::lock_guard lock(mutex_);
    session_by_tunnel_[n9_teid] = session_teid;
    sessions_[session_teid].tunnels.push_back(n9_teid);
}

std::optional<std::uint32_t> Table::session_of(std::uint32_t n9_teid) const {
    const std::lock_guard lock(mutex_);
    const auto it = session_by_tunnel_.find(n9_teid);
    return it == session_by_tunnel_.end() ? std::nullopt : std::optional(it->second);
}

void Table::remove(std::uint32_t session_teid) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    if (it == sessions_.end()) {
        return;
    }
    for (const auto tunnel : it->second.tunnels) {
        session_by_tunnel_.erase(tunnel);
    }
    sessions_.erase(it);
}

namespace {

using pfcp_core::IeType;

const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}

struct ForwardingFar {
    std::uint32_t id = 0;
    std::optional<pfcp_core::InterfaceValue> destination;
    std::optional<pfcp_core::OuterHeaderCreationGtpuIpv4> outer_header;
};

std::vector<ForwardingFar> forwarding_fars(const std::vector<pfcp_core::Ie>& ies) {
    std::vector<ForwardingFar> out;
    for (const auto* far : sdf::find_all(ies, IeType::CreateFar)) {
        const auto far_ies = pfcp_core::decode_ies(far->value);
        if (!far_ies.has_value()) {
            continue;
        }
        const auto* id_ie = find(*far_ies, IeType::FarId);
        const auto* parameters = find(*far_ies, IeType::ForwardingParameters);
        const auto id = id_ie != nullptr ? pfcp_core::decode_far_id(id_ie->value) : std::nullopt;
        const auto inner =
            parameters != nullptr ? pfcp_core::decode_ies(parameters->value) : std::nullopt;
        if (!id.has_value() || !inner.has_value()) {
            continue;
        }
        ForwardingFar f;
        f.id = *id;
        if (const auto* to = find(*inner, IeType::DestinationInterface); to != nullptr) {
            f.destination = pfcp_core::decode_interface_value(to->value);
        }
        if (const auto* header = find(*inner, IeType::OuterHeaderCreation); header != nullptr) {
            f.outer_header = pfcp_core::decode_outer_header_creation_gtpu_ipv4(header->value);
        }
        out.push_back(f);
    }
    return out;
}

} // namespace

std::optional<Anchor> smf_tunnel_from(const std::vector<std::uint8_t>& establishment_ies) {
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    for (const auto& far : forwarding_fars(*ies)) {
        if (far.destination == pfcp_core::InterfaceValue::CpFunction &&
            far.outer_header.has_value()) {
            return Anchor{far.outer_header->teid, far.outer_header->ipv4, far.id};
        }
    }
    return std::nullopt;
}

Request request_from(const std::vector<std::uint8_t>& establishment_ies,
                     std::optional<std::uint32_t> uplink_far_id) {
    Request out;
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value() || !uplink_far_id.has_value()) {
        return out;
    }
    for (const auto& far : forwarding_fars(*ies)) {
        if (far.id == uplink_far_id && far.outer_header.has_value()) {
            out.anchor = Anchor{far.outer_header->teid, far.outer_header->ipv4, far.id};
        }
    }
    for (const auto* ie : sdf::find_all(*ies, IeType::CreatePdr)) {
        const auto pdr = sdf::parse_create_pdr(ie->value);
        if (pdr.has_value() && pdr->flow_descriptions.empty() && pdr->f_teid_choose &&
            pdr->source_interface == pfcp_core::InterfaceValue::Core) {
            out.tunnel_pdr_id = pdr->pdr_id;
        }
    }
    return out;
}

} // namespace upf::n9
