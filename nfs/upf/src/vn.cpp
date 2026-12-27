#include "vn.hpp"

#include <algorithm>
#include <limits>

#include "downlink.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

namespace upf::vn {

namespace {

using pfcp_core::IeType;
using pfcp_core::InterfaceValue;

const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}

std::string text(const std::vector<std::uint8_t>& value) {
    return {value.begin(), value.end()};
}

std::uint32_t key(const Ipv4& ipv4) {
    return std::uint32_t{ipv4[0]} << 24 | std::uint32_t{ipv4[1]} << 16 |
           std::uint32_t{ipv4[2]} << 8 | std::uint32_t{ipv4[3]};
}

// The Network Instance of a PDI or of Forwarding Parameters.
std::string instance_in(const std::vector<pfcp_core::Ie>& ies) {
    const auto* ie = find(ies, IeType::NetworkInstance);
    return ie != nullptr ? text(ie->value) : std::string{};
}

std::optional<Far> far_from(const std::vector<std::uint8_t>& create_far) {
    const auto ies = pfcp_core::decode_ies(create_far);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id_ie = find(*ies, IeType::FarId);
    const auto* action_ie = find(*ies, IeType::ApplyAction);
    const auto id = id_ie != nullptr ? pfcp_core::decode_far_id(id_ie->value) : std::nullopt;
    const auto action =
        action_ie != nullptr ? pfcp_core::decode_apply_action(action_ie->value) : std::nullopt;
    if (!id.has_value() || !action.has_value()) {
        return std::nullopt;
    }
    if (action->drop) {
        return Far{*id, Discard{}};
    }
    const auto* parameters = find(*ies, IeType::ForwardingParameters);
    const auto inner =
        parameters != nullptr ? pfcp_core::decode_ies(parameters->value) : std::nullopt;
    const auto* to_ie = inner.has_value() ? find(*inner, IeType::DestinationInterface) : nullptr;
    const auto to =
        to_ie != nullptr ? pfcp_core::decode_interface_value(to_ie->value) : std::nullopt;
    if (!action->forw || !to.has_value()) {
        return std::nullopt;
    }
    if (*to == InterfaceValue::VnInternalDestination) {
        return Far{*id, ToInternal{instance_in(*inner)}};
    }
    if (*to != InterfaceValue::Core) {
        return std::nullopt;
    }
    const auto* header_ie = find(*inner, IeType::OuterHeaderCreation);
    if (header_ie == nullptr) {
        return Far{*id, ToN6{}};
    }
    const auto header = pfcp_core::decode_outer_header_creation_gtpu_ipv4(header_ie->value);
    if (!header.has_value()) {
        return std::nullopt;
    }
    return Far{*id, Tunnel{header->teid, header->ipv4}};
}

struct PdrWithInstance {
    sdf::ParsedPdr pdr;
    std::string instance;
};

std::optional<PdrWithInstance> parse_pdr(const std::vector<std::uint8_t>& create_pdr) {
    auto pdr = sdf::parse_create_pdr(create_pdr);
    const auto ies = pfcp_core::decode_ies(create_pdr);
    const auto* pdi_ie = ies.has_value() ? find(*ies, IeType::Pdi) : nullptr;
    const auto pdi = pdi_ie != nullptr ? pfcp_core::decode_ies(pdi_ie->value) : std::nullopt;
    if (!pdr.has_value() || !pdi.has_value()) {
        return std::nullopt;
    }
    return PdrWithInstance{std::move(*pdr), instance_in(*pdi)};
}

std::optional<Pdr> pdr_from(const std::vector<std::uint8_t>& create_pdr) {
    const auto parsed = parse_pdr(create_pdr);
    if (!parsed.has_value() || !parsed->pdr.far_id.has_value() ||
        !parsed->pdr.flow_descriptions.empty()) {
        return std::nullopt;
    }
    const auto& in = parsed->pdr;
    Pdr out;
    out.id = in.pdr_id;
    out.precedence = in.precedence;
    out.far_id = *in.far_id;
    if (in.source_interface == InterfaceValue::Core && in.f_teid_choose) {
        out.n19 = true;
        return out;
    }
    if (in.source_interface != InterfaceValue::VnInternalSource || in.f_teid_choose) {
        return std::nullopt;
    }
    out.instance = parsed->instance;
    if (in.ue_ip.has_value()) {
        if (!in.ue_ip->destination || !in.ue_ip->ipv4.has_value()) {
            return std::nullopt;
        }
        out.destination = in.ue_ip->ipv4;
    }
    return out;
}

} // namespace

std::optional<Rules> rules_from(const std::vector<std::uint8_t>& request_ies) {
    const auto ies = pfcp_core::decode_ies(request_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    Rules out;
    for (const auto& ie : *ies) {
        switch (static_cast<IeType>(ie.type)) {
            case IeType::CreatePdr: {
                auto pdr = pdr_from(ie.value);
                if (!pdr.has_value()) {
                    return std::nullopt;
                }
                out.pdrs.push_back(std::move(*pdr));
                break;
            }
            case IeType::CreateFar: {
                auto far = far_from(ie.value);
                if (!far.has_value()) {
                    return std::nullopt;
                }
                out.fars.push_back(std::move(*far));
                break;
            }
            case IeType::RemovePdr: {
                const auto inner = pfcp_core::decode_ies(ie.value);
                const auto* id_ie = inner.has_value() ? find(*inner, IeType::PdrId) : nullptr;
                const auto id =
                    id_ie != nullptr ? pfcp_core::decode_pdr_id(id_ie->value) : std::nullopt;
                if (!id.has_value()) {
                    return std::nullopt;
                }
                out.remove_pdrs.push_back(*id);
                break;
            }
            case IeType::RemoveFar: {
                const auto inner = pfcp_core::decode_ies(ie.value);
                const auto* id_ie = inner.has_value() ? find(*inner, IeType::FarId) : nullptr;
                const auto id =
                    id_ie != nullptr ? pfcp_core::decode_far_id(id_ie->value) : std::nullopt;
                if (!id.has_value()) {
                    return std::nullopt;
                }
                out.remove_fars.push_back(*id);
                break;
            }
            case IeType::NodeId:
            case IeType::FSeid:
            case IeType::PdnType:
                break;
            default: // a change that this UPF would not make
                return std::nullopt;
        }
    }
    return out;
}

bool is_group_session(const std::vector<std::uint8_t>& establishment_ies) {
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value()) {
        return false;
    }
    bool internal = false;
    for (const auto* ie : sdf::find_all(*ies, IeType::CreatePdr)) {
        const auto pdr = sdf::parse_create_pdr(ie->value);
        if (!pdr.has_value() || pdr->source_interface == InterfaceValue::Access ||
            pdr->traffic_endpoint.has_value()) {
            return false;
        }
        internal = internal || pdr->source_interface == InterfaceValue::VnInternalSource;
    }
    for (const auto* ie : sdf::find_all(*ies, IeType::CreateFar)) {
        const auto far = far_from(ie->value);
        internal = internal || (far.has_value() && std::holds_alternative<ToInternal>(far->target));
    }
    return internal;
}

std::optional<MemberUplink> member_uplink_from(const std::vector<std::uint8_t>& establishment_ies) {
    const auto ies = pfcp_core::decode_ies(establishment_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    for (const auto* ie : sdf::find_all(*ies, IeType::CreateFar)) {
        const auto far = far_from(ie->value);
        if (!far.has_value()) {
            continue;
        }
        if (const auto* internal = std::get_if<ToInternal>(&far->target); internal != nullptr) {
            return MemberUplink{far->id, internal->instance};
        }
    }
    return std::nullopt;
}

std::optional<MemberDownlink>
member_downlink_from(const std::vector<std::uint8_t>& modification_ies) {
    const auto ies = pfcp_core::decode_ies(modification_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    std::optional<MemberDownlink> out;
    bool from_n6 = false;
    for (const auto* ie : sdf::find_all(*ies, IeType::CreatePdr)) {
        const auto parsed = parse_pdr(ie->value);
        if (!parsed.has_value() || !parsed->pdr.flow_descriptions.empty() ||
            !parsed->pdr.ue_ip.has_value() || !parsed->pdr.ue_ip->destination ||
            !parsed->pdr.ue_ip->ipv4.has_value()) {
            continue;
        }
        if (parsed->pdr.source_interface == InterfaceValue::Core) {
            from_n6 = true;
        } else if (parsed->pdr.source_interface == InterfaceValue::VnInternalSource) {
            out = MemberDownlink{.instance = parsed->instance,
                                 .ipv4 = *parsed->pdr.ue_ip->ipv4,
                                 .precedence = parsed->pdr.precedence};
        }
    }
    if (out.has_value()) {
        out->from_n6 = from_n6;
    }
    return out;
}

void Table::set_member_uplink(std::uint32_t session_teid, const MemberUplink& uplink) {
    const std::lock_guard lock(mutex_);
    members_[session_teid].uplink = uplink;
    used_.store(true);
}

void Table::set_member_downlink(std::uint32_t session_teid, const MemberDownlink& downlink) {
    const std::lock_guard lock(mutex_);
    auto& member = members_[session_teid];
    if (member.downlink.has_value()) {
        auto& local = instances_[member.downlink->instance].local;
        if (const auto it = local.find(key(member.downlink->ipv4));
            it != local.end() && it->second == session_teid) {
            local.erase(it);
        }
    }
    member.downlink = downlink;
    instances_[downlink.instance].local[key(downlink.ipv4)] = session_teid;
    used_.store(true);
}

void Table::remove_member(std::uint32_t session_teid) {
    if (!used_.load()) {
        return;
    }
    const std::lock_guard lock(mutex_);
    const auto member = members_.find(session_teid);
    if (member == members_.end()) {
        return;
    }
    if (member->second.downlink.has_value()) {
        auto& local = instances_[member->second.downlink->instance].local;
        if (const auto it = local.find(key(member->second.downlink->ipv4));
            it != local.end() && it->second == session_teid) {
            local.erase(it);
        }
    }
    members_.erase(member);
    used_.store(!unused_locked());
}

std::optional<std::string> Table::instance_of(std::uint32_t session_teid,
                                              std::optional<std::uint32_t> far_id) const {
    if (!used_.load()) {
        return std::nullopt;
    }
    const std::lock_guard lock(mutex_);
    const auto member = members_.find(session_teid);
    if (member == members_.end() || !member->second.uplink.has_value() ||
        (far_id.has_value() && *far_id != member->second.uplink->far_id)) {
        return std::nullopt;
    }
    return member->second.uplink->instance;
}

bool Table::closed_to_n6(std::uint32_t session_teid) const {
    if (!used_.load()) {
        return false;
    }
    const std::lock_guard lock(mutex_);
    const auto member = members_.find(session_teid);
    return member != members_.end() && member->second.downlink.has_value() &&
           !member->second.downlink->from_n6;
}

Table::Change Table::apply(std::uint64_t seid, const Rules& rules, std::uint32_t& next_teid) {
    const std::lock_guard lock(mutex_);
    const auto existing = groups_.find(seid);
    Group next = existing != groups_.end() ? existing->second : Group{};
    for (const auto id : rules.remove_pdrs) {
        if (next.pdrs.erase(id) == 0) {
            return {};
        }
        next.n19_teids.erase(id);
    }
    for (const auto id : rules.remove_fars) {
        if (next.fars.erase(id) == 0) {
            return {};
        }
    }
    for (const auto& far : rules.fars) {
        if (!next.fars.emplace(far.id, far.target).second) {
            return {};
        }
    }
    Change change;
    std::uint32_t teid = next_teid;
    for (const auto& pdr : rules.pdrs) {
        if (!next.pdrs.emplace(pdr.id, pdr).second) {
            return {};
        }
        if (pdr.n19) {
            next.n19_teids[pdr.id] = teid;
            change.n19_teids.emplace_back(pdr.id, teid);
            ++teid;
        }
    }
    std::size_t remote = 0;
    for (const auto& [id, pdr] : next.pdrs) {
        const auto far = next.fars.find(pdr.far_id);
        // What an N19 tunnel brings goes to the internal interface, and nothing goes from there to
        // there.
        if (far == next.fars.end() || std::holds_alternative<ToInternal>(far->second) != pdr.n19) {
            return {};
        }
        remote += pdr.destination.has_value() ? 1U : 0U;
    }
    for (const auto& [other, group] : groups_) {
        if (other != seid) {
            remote += static_cast<std::size_t>(std::ranges::count_if(
                group.pdrs, [](const auto& p) { return p.second.destination.has_value(); }));
        }
    }
    if (remote > limit_) {
        return {};
    }
    next_teid = teid;
    groups_[seid] = std::move(next);
    index_locked();
    change.ok = true;
    return change;
}

bool Table::has_group(std::uint64_t seid) const {
    if (!used_.load()) {
        return false;
    }
    const std::lock_guard lock(mutex_);
    return groups_.contains(seid);
}

bool Table::remove_group(std::uint64_t seid) {
    const std::lock_guard lock(mutex_);
    const bool removed = groups_.erase(seid) > 0;
    index_locked();
    return removed;
}

std::vector<std::uint64_t> Table::groups() const {
    const std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    for (const auto& [seid, group] : groups_) {
        out.push_back(seid);
    }
    return out;
}

std::optional<std::string> Table::instance_of_tunnel(std::uint32_t teid) const {
    if (!used_.load()) {
        return std::nullopt;
    }
    const std::lock_guard lock(mutex_);
    const auto it = instance_by_tunnel_.find(teid);
    return it != instance_by_tunnel_.end() ? std::optional(it->second) : std::nullopt;
}

// Everything the group-level sessions give; the members' own entries stay.
void Table::index_locked() {
    instance_by_tunnel_.clear();
    for (auto& [name, instance] : instances_) {
        instance.remote.clear();
        instance.match_all.reset();
    }
    for (const auto& [seid, group] : groups_) {
        for (const auto& [id, pdr] : group.pdrs) {
            if (pdr.n19) {
                instance_by_tunnel_[group.n19_teids.at(id)] =
                    std::get<ToInternal>(group.fars.at(pdr.far_id)).instance;
                continue;
            }
            auto& instance = instances_[pdr.instance];
            const auto precedence_of = [this](const Remote& r) {
                return groups_.at(r.seid).pdrs.at(r.pdr_id).precedence;
            };
            if (!pdr.destination.has_value()) {
                if (!instance.match_all.has_value() ||
                    pdr.precedence < precedence_of(*instance.match_all)) {
                    instance.match_all = Remote{seid, id};
                }
                continue;
            }
            const auto [it, added] =
                instance.remote.try_emplace(key(*pdr.destination), Remote{seid, id});
            if (!added && pdr.precedence < precedence_of(it->second)) {
                it->second = Remote{seid, id};
            }
        }
    }
    used_.store(!unused_locked());
}

bool Table::unused_locked() const {
    return members_.empty() && groups_.empty();
}

Decision Table::decide(const std::string& instance,
                       std::span<const std::uint8_t> packet,
                       bool from_n19) const {
    const std::lock_guard lock(mutex_);
    const auto found = instances_.find(instance);
    if (found == instances_.end()) {
        return Discard{};
    }
    const auto& in = found->second;
    // TS 29.244 5.2.1: the PDR with the lowest Precedence value. A member that is here comes before
    // a rule for another UPF with the same value.
    std::uint32_t best = std::numeric_limits<std::uint32_t>::max();
    Decision decision = Discard{};
    const auto consider = [&](const std::optional<Remote>& remote) {
        if (!remote.has_value()) {
            return;
        }
        const auto& group = groups_.at(remote->seid);
        const auto& pdr = group.pdrs.at(remote->pdr_id);
        if (pdr.precedence >= best) {
            return;
        }
        best = pdr.precedence;
        const auto& target = group.fars.at(pdr.far_id);
        if (const auto* tunnel = std::get_if<Tunnel>(&target); tunnel != nullptr) {
            decision = from_n19 ? Decision(Discard{}) : Decision(*tunnel);
        } else if (std::holds_alternative<ToN6>(target)) {
            decision = ToN6{};
        } else {
            decision = Discard{};
        }
    };
    if (packet.size() >= 20 && (packet[0] >> 4) == 4) {
        const std::uint32_t destination = key({packet[16], packet[17], packet[18], packet[19]});
        if (const auto local = in.local.find(destination); local != in.local.end()) {
            best = members_.at(local->second).downlink->precedence;
            decision = ToMember{local->second};
        }
        if (const auto remote = in.remote.find(destination); remote != in.remote.end()) {
            consider(remote->second);
        }
    }
    consider(in.match_all);
    return decision;
}

void Table::set_limit(std::size_t remote_members) {
    const std::lock_guard lock(mutex_);
    limit_ = remote_members;
}

std::size_t Table::remote_members() const {
    const std::lock_guard lock(mutex_);
    std::size_t n = 0;
    for (const auto& [name, instance] : instances_) {
        n += instance.remote.size();
    }
    return n;
}

} // namespace upf::vn
