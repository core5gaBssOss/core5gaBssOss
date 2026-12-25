#include "traffic_endpoint.hpp"

#include <algorithm>

#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

namespace upf::endpoint {

namespace {

using pfcp_core::IeType;
using Bytes = std::vector<std::uint8_t>;

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

bool is(const pfcp_core::Ie& ie, IeType type) {
    return ie.type == static_cast<std::uint16_t>(type);
}

const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}

std::optional<std::uint8_t> endpoint_id(const std::vector<pfcp_core::Ie>& ies) {
    const auto* ie = find(ies, IeType::TrafficEndpointId);
    return ie != nullptr && !ie->value.empty() ? std::optional(ie->value.front()) : std::nullopt;
}

struct Endpoint {
    std::optional<std::uint8_t> choose_id; // the UPF chooses the F-TEID, one per CHOOSE ID
    std::optional<pfcp_core::UeIpAddress> ue_ip;
};

// The PDRs of one endpoint share an F-TEID, as with a CHOOSE ID (8.2.3); with the SMF's CHOOSE ID
// in the endpoint also with the PDRs that have it themselves (ADR-0890). Without one: the upper
// half of the range keeps these apart from the SMF's own.
std::uint8_t choose_id_of(std::uint8_t endpoint) {
    return static_cast<std::uint8_t>(0x80U | endpoint);
}

std::optional<Bytes> expand_pdi(const std::vector<pfcp_core::Ie>& pdi, const Endpoint& endpoint) {
    const auto* from = find(pdi, IeType::SourceInterface);
    if (from == nullptr) {
        return std::nullopt;
    }
    Bytes out;
    for (const auto& ie : pdi) {
        if (!is(ie, IeType::TrafficEndpointId)) {
            pfcp_core::encode_ie(out, ie.type, ie.value);
        }
    }
    if (endpoint.choose_id.has_value()) {
        put(out, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(*endpoint.choose_id));
    }
    if (endpoint.ue_ip.has_value()) {
        auto ue_ip = *endpoint.ue_ip;
        ue_ip.destination =
            pfcp_core::decode_interface_value(from->value) != pfcp_core::InterfaceValue::Access;
        put(out, IeType::UeIpAddress, pfcp_core::encode_ue_ip_address(ue_ip));
    }
    return out;
}

} // namespace

std::optional<Expanded> expand(const Bytes& establishment_ies) {
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    std::map<std::uint8_t, Endpoint> endpoints;
    for (const auto* ie : sdf::find_all(*ies, IeType::CreateTrafficEndpoint)) {
        const auto inner = pfcp_core::decode_ies(ie->value);
        const auto id = inner.has_value() ? endpoint_id(*inner) : std::nullopt;
        if (!id.has_value() || *id >= 0x80U) {
            return std::nullopt;
        }
        Endpoint endpoint;
        if (const auto* f_teid = find(*inner, IeType::FTeid); f_teid != nullptr) {
            if (!pfcp_core::decode_f_teid_is_choose_request(f_teid->value)) {
                return std::nullopt; // the UPF allocates them (5.5.1)
            }
            endpoint.choose_id =
                pfcp_core::decode_f_teid_choose_id(f_teid->value).value_or(choose_id_of(*id));
        }
        if (const auto* ue_ip = find(*inner, IeType::UeIpAddress); ue_ip != nullptr) {
            endpoint.ue_ip = pfcp_core::decode_ue_ip_address(ue_ip->value);
        }
        endpoints[*id] = endpoint;
    }
    Expanded out;
    for (const auto& ie : *ies) {
        if (is(ie, IeType::CreateTrafficEndpoint)) {
            continue;
        }
        const auto pdr = is(ie, IeType::CreatePdr) ? pfcp_core::decode_ies(ie.value) : std::nullopt;
        const auto* pdi_ie = pdr.has_value() ? find(*pdr, IeType::Pdi) : nullptr;
        const auto pdi = pdi_ie != nullptr ? pfcp_core::decode_ies(pdi_ie->value) : std::nullopt;
        const auto id = pdi.has_value() ? endpoint_id(*pdi) : std::nullopt;
        if (!id.has_value()) {
            pfcp_core::encode_ie(out.ies, ie.type, ie.value);
            continue;
        }
        const auto endpoint = endpoints.find(*id);
        const auto* pdr_id_ie = find(*pdr, IeType::PdrId);
        const auto pdr_id =
            pdr_id_ie != nullptr ? pfcp_core::decode_pdr_id(pdr_id_ie->value) : std::nullopt;
        const auto expanded = endpoint != endpoints.end() ? expand_pdi(*pdi, endpoint->second)
                                                          : std::optional<Bytes>{};
        if (!expanded.has_value() || !pdr_id.has_value()) {
            return std::nullopt;
        }
        Bytes value;
        for (const auto& part : *pdr) {
            pfcp_core::encode_ie(value, part.type, is(part, IeType::Pdi) ? *expanded : part.value);
        }
        put(out.ies, IeType::CreatePdr, value);
        out.pdrs[*id].insert(*pdr_id);
    }
    return out;
}

Bytes with_created_endpoints(const Bytes& response_ies,
                             const std::map<std::uint8_t, std::set<std::uint16_t>>& pdrs) {
    const auto ies = pfcp_core::decode_ies(response_ies);
    if (pdrs.empty() || !ies.has_value()) {
        return response_ies;
    }
    Bytes out;
    std::set<std::uint8_t> done;
    for (const auto& ie : *ies) {
        const auto created =
            is(ie, IeType::CreatedPdr) ? pfcp_core::decode_ies(ie.value) : std::nullopt;
        const auto* id_ie = created.has_value() ? find(*created, IeType::PdrId) : nullptr;
        const auto id = id_ie != nullptr ? pfcp_core::decode_pdr_id(id_ie->value) : std::nullopt;
        const auto endpoint = std::find_if(pdrs.begin(), pdrs.end(), [&id](const auto& e) {
            return id.has_value() && e.second.contains(*id);
        });
        const auto* f_teid = created.has_value() ? find(*created, IeType::FTeid) : nullptr;
        if (endpoint == pdrs.end() || f_teid == nullptr) {
            pfcp_core::encode_ie(out, ie.type, ie.value);
        } else if (done.insert(endpoint->first).second) {
            Bytes value;
            put(value, IeType::TrafficEndpointId, {endpoint->first});
            put(value, IeType::FTeid, f_teid->value);
            put(out, IeType::CreatedTrafficEndpoint, value);
        }
    }
    return out;
}

} // namespace upf::endpoint
