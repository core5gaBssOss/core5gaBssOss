#include "n9.hpp"

#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

namespace upf::n9 {

void Table::set_anchor(std::uint32_t session_teid, const Anchor& anchor) {
    const std::lock_guard lock(mutex_);
    anchors_[session_teid] = anchor;
}

std::optional<Anchor> Table::anchor(std::uint32_t session_teid) const {
    const std::lock_guard lock(mutex_);
    const auto it = anchors_.find(session_teid);
    return it == anchors_.end() ? std::nullopt : std::optional(it->second);
}

void Table::add_tunnel(std::uint32_t n9_teid, std::uint32_t session_teid) {
    const std::lock_guard lock(mutex_);
    session_by_tunnel_[n9_teid] = session_teid;
}

std::optional<std::uint32_t> Table::session_of(std::uint32_t n9_teid) const {
    const std::lock_guard lock(mutex_);
    const auto it = session_by_tunnel_.find(n9_teid);
    return it == session_by_tunnel_.end() ? std::nullopt : std::optional(it->second);
}

void Table::remove(std::uint32_t session_teid) {
    const std::lock_guard lock(mutex_);
    if (anchors_.erase(session_teid) > 0) {
        std::erase_if(session_by_tunnel_,
                      [&](const auto& tunnel) { return tunnel.second == session_teid; });
    }
}

Request request_from(const std::vector<std::uint8_t>& establishment_ies,
                     std::optional<std::uint32_t> uplink_far_id) {
    using pfcp_core::IeType;
    const auto find = [](const std::vector<pfcp_core::Ie>& ies, IeType type) {
        return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
    };
    Request out;
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value() || !uplink_far_id.has_value()) {
        return out;
    }
    for (const auto* far : sdf::find_all(*ies, IeType::CreateFar)) {
        const auto far_ies = pfcp_core::decode_ies(far->value);
        if (!far_ies.has_value()) {
            continue;
        }
        const auto* id = find(*far_ies, IeType::FarId);
        const auto* parameters = find(*far_ies, IeType::ForwardingParameters);
        if (id == nullptr || parameters == nullptr ||
            pfcp_core::decode_far_id(id->value) != uplink_far_id) {
            continue;
        }
        const auto inner = pfcp_core::decode_ies(parameters->value);
        const auto* header =
            inner.has_value() ? find(*inner, IeType::OuterHeaderCreation) : nullptr;
        const auto peer = header != nullptr
                              ? pfcp_core::decode_outer_header_creation_gtpu_ipv4(header->value)
                              : std::nullopt;
        if (peer.has_value()) {
            out.anchor = Anchor{peer->teid, peer->ipv4, *uplink_far_id};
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
