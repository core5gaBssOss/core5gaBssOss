#include "sdf_classifier.hpp"

#include <algorithm>

namespace upf::sdf {

namespace {

const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, pfcp_core::IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}

// TS 29.244 V19.6.0 8.2.2: octet 5 bits 1-4 are the Interface value (Table 8.2.2-1).
std::optional<pfcp_core::InterfaceValue> source_interface(const std::vector<std::uint8_t>& value) {
    if (value.empty()) {
        return std::nullopt;
    }
    const auto v = static_cast<std::uint8_t>(value[0] & 0x0F);
    if (v > static_cast<std::uint8_t>(pfcp_core::InterfaceValue::CpFunction)) {
        return std::nullopt;
    }
    return static_cast<pfcp_core::InterfaceValue>(v);
}

std::uint16_t be16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

} // namespace

std::vector<const pfcp_core::Ie*> find_all(const std::vector<pfcp_core::Ie>& ies,
                                           pfcp_core::IeType type) {
    std::vector<const pfcp_core::Ie*> out;
    for (const auto& ie : ies) {
        if (ie.type == static_cast<std::uint16_t>(type)) {
            out.push_back(&ie);
        }
    }
    return out;
}

std::optional<ParsedPdr> parse_create_pdr(const std::vector<std::uint8_t>& value) {
    const auto ies = pfcp_core::decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id_ie = find(*ies, pfcp_core::IeType::PdrId);
    const auto* precedence_ie = find(*ies, pfcp_core::IeType::Precedence);
    const auto* pdi_ie = find(*ies, pfcp_core::IeType::Pdi);
    const auto id = id_ie != nullptr ? pfcp_core::decode_pdr_id(id_ie->value) : std::nullopt;
    const auto precedence = precedence_ie != nullptr
                                ? pfcp_core::decode_precedence(precedence_ie->value)
                                : std::nullopt;
    const auto pdi = pdi_ie != nullptr ? pfcp_core::decode_ies(pdi_ie->value) : std::nullopt;
    if (!id.has_value() || !precedence.has_value() || !pdi.has_value()) {
        return std::nullopt;
    }
    ParsedPdr out;
    out.pdr_id = *id;
    out.precedence = *precedence;
    if (const auto* ie = find(*pdi, pfcp_core::IeType::SourceInterface); ie != nullptr) {
        out.source_interface = source_interface(ie->value);
    }
    if (const auto* ie = find(*pdi, pfcp_core::IeType::FTeid); ie != nullptr) {
        out.f_teid_choose = pfcp_core::decode_f_teid_is_choose_request(ie->value);
        out.choose_id = pfcp_core::decode_f_teid_choose_id(ie->value);
    }
    if (const auto* ie = find(*pdi, pfcp_core::IeType::UeIpAddress); ie != nullptr) {
        out.ue_ip = pfcp_core::decode_ue_ip_address_ipv4(ie->value);
    }
    for (const auto* ie : find_all(*pdi, pfcp_core::IeType::SdfFilter)) {
        const auto filter = pfcp_core::decode_sdf_filter(ie->value);
        if (!filter.has_value()) {
            return std::nullopt;
        }
        if (filter->flow_description.has_value()) {
            out.flow_descriptions.push_back(*filter->flow_description);
        }
    }
    if (const auto* ie = find(*pdi, pfcp_core::IeType::Qfi); ie != nullptr) {
        out.qfi = pfcp_core::decode_qfi(ie->value);
    }
    if (const auto* ie = find(*ies, pfcp_core::IeType::FarId); ie != nullptr) {
        out.far_id = pfcp_core::decode_far_id(ie->value);
    }
    if (const auto* ie = find(*ies, pfcp_core::IeType::UrrId); ie != nullptr) {
        out.urr_id = pfcp_core::decode_urr_id(ie->value);
    }
    if (const auto* ie = find(*ies, pfcp_core::IeType::QerId); ie != nullptr) {
        out.qer_id = pfcp_core::decode_qer_id(ie->value);
    }
    return out;
}

std::optional<UrrLimits> parse_urr_limits(const std::vector<std::uint8_t>& value) {
    const auto ies = pfcp_core::decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id_ie = find(*ies, pfcp_core::IeType::UrrId);
    const auto* threshold_ie = find(*ies, pfcp_core::IeType::VolumeThreshold);
    const auto* quota_ie = find(*ies, pfcp_core::IeType::VolumeQuota);
    const auto id = id_ie != nullptr ? pfcp_core::decode_urr_id(id_ie->value) : std::nullopt;
    const auto threshold = threshold_ie != nullptr
                               ? pfcp_core::decode_volume_total(threshold_ie->value)
                               : std::nullopt;
    const auto quota =
        quota_ie != nullptr ? pfcp_core::decode_volume_total(quota_ie->value) : std::nullopt;
    if (!id.has_value() || !threshold.has_value() || !quota.has_value()) {
        return std::nullopt;
    }
    return UrrLimits{*id, *threshold, *quota};
}

std::optional<QerInfo> parse_qer(const std::vector<std::uint8_t>& value) {
    const auto ies = pfcp_core::decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id_ie = find(*ies, pfcp_core::IeType::QerId);
    const auto id = id_ie != nullptr ? pfcp_core::decode_qer_id(id_ie->value) : std::nullopt;
    if (!id.has_value()) {
        return std::nullopt;
    }
    QerInfo out;
    out.qer_id = *id;
    if (const auto* ie = find(*ies, pfcp_core::IeType::Qfi); ie != nullptr) {
        out.qfi = pfcp_core::decode_qfi(ie->value);
    }
    if (const auto* ie = find(*ies, pfcp_core::IeType::GateStatus); ie != nullptr) {
        out.gate = pfcp_core::decode_gate_status(ie->value);
        if (!out.gate.has_value()) {
            return std::nullopt;
        }
    }
    return out;
}

std::optional<pfcp_core::PacketFiveTuple> five_tuple(std::span<const std::uint8_t> packet) {
    // RFC 791 3.1: version 4, IHL >= 5 words, Total Length, Flags/Fragment Offset, Protocol.
    if (packet.size() < 20 || (packet[0] >> 4) != 4) {
        return std::nullopt;
    }
    const std::size_t ihl = static_cast<std::size_t>(packet[0] & 0x0F) * 4;
    if (ihl < 20 || packet.size() < ihl) {
        return std::nullopt;
    }
    pfcp_core::PacketFiveTuple t;
    t.protocol = packet[9];
    std::copy_n(packet.begin() + 12, 4, t.src.begin());
    std::copy_n(packet.begin() + 16, 4, t.dst.begin());
    const bool first_fragment = (be16(packet.data() + 6) & 0x1FFF) == 0;
    const bool has_ports = t.protocol == 6 || t.protocol == 17 || t.protocol == 132;
    if (has_ports && first_fragment && packet.size() >= ihl + 4) {
        t.src_port = be16(packet.data() + ihl);
        t.dst_port = be16(packet.data() + ihl + 2);
    }
    return t;
}

std::optional<Rule> rule_from(const ParsedPdr& pdr) {
    if (pdr.flow_descriptions.empty() || !pdr.source_interface.has_value()) {
        return std::nullopt;
    }
    Rule rule;
    if (*pdr.source_interface == pfcp_core::InterfaceValue::Access) {
        rule.uplink = true;
    } else if (*pdr.source_interface == pfcp_core::InterfaceValue::Core) {
        rule.uplink = false;
    } else {
        return std::nullopt;
    }
    for (const auto& description : pdr.flow_descriptions) {
        const auto filter = pfcp_core::parse_ip_filter_rule(description);
        if (!filter.has_value()) {
            return std::nullopt;
        }
        rule.filters.push_back(*filter);
    }
    rule.pdr_id = pdr.pdr_id;
    rule.precedence = pdr.precedence;
    rule.urr_id = pdr.urr_id;
    rule.qer_id = pdr.qer_id;
    return rule;
}

void Classifier::set_default_precedence(std::uint32_t teid, std::uint32_t precedence) {
    std::lock_guard lock(mutex_);
    sessions_[teid].default_precedence = precedence;
}

void Classifier::set_ue_ipv4(std::uint32_t teid, const Ipv4& ue_ipv4) {
    std::lock_guard lock(mutex_);
    sessions_[teid].ue_ipv4 = ue_ipv4;
}

void Classifier::add_rule(std::uint32_t teid, Rule rule) {
    std::lock_guard lock(mutex_);
    auto& rules = sessions_[teid].rules;
    std::erase_if(rules, [&](const Rule& r) { return r.pdr_id == rule.pdr_id; });
    const auto at = std::upper_bound(
        rules.begin(), rules.end(), rule.precedence, [](std::uint32_t p, const Rule& r) {
            return p < r.precedence;
        });
    rules.insert(at, std::move(rule));
}

void Classifier::set_qer(std::uint32_t teid, const QerInfo& qer) {
    std::lock_guard lock(mutex_);
    sessions_[teid].qers[qer.qer_id] = qer;
}

bool Classifier::update_qer(std::uint32_t teid, const QerInfo& qer) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return false;
    }
    const auto q = s->second.qers.find(qer.qer_id);
    if (q == s->second.qers.end()) {
        return false;
    }
    if (qer.qfi.has_value()) {
        q->second.qfi = qer.qfi;
    }
    if (qer.gate.has_value()) {
        q->second.gate = qer.gate;
    }
    return true;
}

bool Classifier::has_qer(std::uint32_t teid, std::uint32_t qer_id) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && s->second.qers.contains(qer_id);
}

void Classifier::kernel_uplink_dropped(std::uint32_t teid, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s != sessions_.end()) {
        s->second.kernel_uplink_octets += octets;
    }
}

void Classifier::set_reporting_mode(usage::ReportingMode mode) {
    std::lock_guard lock(mutex_);
    mode_ = mode;
}

void Classifier::add_urr(std::uint32_t teid, const UrrLimits& limits) {
    std::lock_guard lock(mutex_);
    sessions_[teid].urrs[limits.urr_id] =
        Urr{limits, usage::UrrReporting(limits.volume_threshold, limits.volume_quota)};
}

bool Classifier::update_urr(std::uint32_t teid, const UrrLimits& limits) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return false;
    }
    const auto u = s->second.urrs.find(limits.urr_id);
    if (u == s->second.urrs.end()) {
        return false;
    }
    u->second.limits = limits;
    u->second.reporting.update(limits.volume_threshold, limits.volume_quota);
    return true;
}

bool Classifier::has_urr(std::uint32_t teid, std::uint32_t urr_id) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && s->second.urrs.contains(urr_id);
}

bool Classifier::has_rules(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && !s->second.rules.empty();
}

std::optional<Match>
Classifier::classify(std::uint32_t teid, std::span<const std::uint8_t> packet, bool uplink) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end() || s->second.rules.empty()) {
        return std::nullopt;
    }
    const auto tuple = five_tuple(packet);
    if (!tuple.has_value()) {
        return std::nullopt;
    }
    const Session& session = s->second;
    // "assigned" is the UE's address; without one on record, take the packet's UE side.
    const Ipv4 ue = session.ue_ipv4.value_or(uplink ? tuple->src : tuple->dst);
    for (const auto& rule : session.rules) {
        if (session.default_precedence.has_value() &&
            rule.precedence >= *session.default_precedence) {
            break; // the default PDR wins from here on (ascending order)
        }
        if (rule.uplink != uplink) {
            continue;
        }
        const bool hit = std::any_of(rule.filters.begin(), rule.filters.end(), [&](const auto& f) {
            return uplink ? pfcp_core::matches_uplink(f, *tuple, ue)
                          : pfcp_core::matches_downlink(f, *tuple, ue);
        });
        if (!hit) {
            continue;
        }
        Match m;
        m.pdr_id = rule.pdr_id;
        if (rule.urr_id.has_value() && session.urrs.contains(*rule.urr_id)) {
            m.urr_id = rule.urr_id;
        }
        if (rule.qer_id.has_value()) {
            if (const auto q = session.qers.find(*rule.qer_id); q != session.qers.end()) {
                m.qfi = q->second.qfi;
                if (q->second.gate.has_value()) {
                    m.gate_closed = uplink ? q->second.gate->ul_closed : q->second.gate->dl_closed;
                }
            }
        }
        return m;
    }
    return std::nullopt;
}

std::optional<Crossing> Classifier::count(std::uint32_t teid,
                                          std::uint32_t urr_id,
                                          bool uplink,
                                          std::uint64_t octets,
                                          bool kernel_counted) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return std::nullopt;
    }
    const auto u = s->second.urrs.find(urr_id);
    if (u == s->second.urrs.end()) {
        return std::nullopt;
    }
    Urr& urr = u->second;
    (uplink ? urr.uplink : urr.downlink) += octets;
    if (uplink && kernel_counted) {
        s->second.kernel_uplink_octets += octets;
    }
    const usage::Volumes v{urr.uplink + urr.downlink, urr.uplink, urr.downlink};
    // ADR-0803: the same reporting rules as the session URR (upf::usage::UrrReporting).
    const auto crossing = urr.reporting.evaluate(v, mode_);
    if (!crossing.has_value()) {
        return std::nullopt;
    }
    return Crossing{urr_id, crossing->volumes, crossing->quota_exhausted};
}

std::uint64_t Classifier::kernel_uplink_octets(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s == sessions_.end() ? 0 : s->second.kernel_uplink_octets;
}

std::vector<std::pair<std::uint32_t, usage::Volumes>>
Classifier::volumes(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<std::uint32_t, usage::Volumes>> out;
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return out;
    }
    for (const auto& [id, urr] : s->second.urrs) {
        out.emplace_back(id, usage::Volumes{urr.uplink + urr.downlink, urr.uplink, urr.downlink});
    }
    return out;
}

bool Classifier::remove_rule(std::uint32_t teid, std::uint16_t pdr_id) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && std::erase_if(s->second.rules, [pdr_id](const Rule& rule) {
                                       return rule.pdr_id == pdr_id;
                                   }) > 0;
}

bool Classifier::remove_qer(std::uint32_t teid, std::uint32_t qer_id) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && s->second.qers.erase(qer_id) > 0;
}

std::optional<usage::Volumes> Classifier::remove_urr(std::uint32_t teid, std::uint32_t urr_id) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return std::nullopt;
    }
    const auto it = s->second.urrs.find(urr_id);
    if (it == s->second.urrs.end()) {
        return std::nullopt;
    }
    auto& urr = it->second;
    const usage::Volumes v{urr.uplink + urr.downlink, urr.uplink, urr.downlink};
    const auto final_usage = urr.reporting.final_usage(v, mode_);
    s->second.urrs.erase(it);
    return final_usage;
}

std::vector<std::pair<std::uint32_t, usage::Volumes>> Classifier::remove(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<std::uint32_t, usage::Volumes>> out;
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return out;
    }
    for (const auto& [id, urr] : s->second.urrs) {
        const usage::Volumes v{urr.uplink + urr.downlink, urr.uplink, urr.downlink};
        out.emplace_back(id, urr.reporting.final_usage(v, mode_));
    }
    sessions_.erase(s);
    return out;
}

namespace {

// The value of the one ID IE a Remove PDR / QER / URR holds.
std::optional<std::vector<std::uint8_t>> id_value(const pfcp_core::Ie& remove,
                                                  pfcp_core::IeType id_type) {
    const auto inner = pfcp_core::decode_ies(remove.value);
    const auto* id = inner.has_value()
                         ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(id_type))
                         : nullptr;
    return id != nullptr ? std::optional(id->value) : std::nullopt;
}

} // namespace

RemovedFlowRules remove_flow_rules(const std::vector<pfcp_core::Ie>& ies,
                                   std::uint32_t teid,
                                   Classifier& classifier) {
    RemovedFlowRules out;
    for (const auto* ie : find_all(ies, pfcp_core::IeType::RemovePdr)) {
        const auto value = id_value(*ie, pfcp_core::IeType::PdrId);
        const auto id = value.has_value() ? pfcp_core::decode_pdr_id(*value) : std::nullopt;
        if (!id.has_value() || !classifier.remove_rule(teid, *id)) {
            out.errors.push_back("Remove PDR " + std::to_string(id.value_or(0)) +
                                 ": no such service data flow PDR");
        }
    }
    for (const auto* ie : find_all(ies, pfcp_core::IeType::RemoveUrr)) {
        const auto value = id_value(*ie, pfcp_core::IeType::UrrId);
        const auto id = value.has_value() ? pfcp_core::decode_urr_id(*value) : std::nullopt;
        const auto usage = id.has_value() ? classifier.remove_urr(teid, *id) : std::nullopt;
        if (usage.has_value()) {
            out.usage.emplace_back(*id, *usage);
        } else {
            out.errors.push_back("Remove URR " + std::to_string(id.value_or(0)) +
                                 ": no such service data flow URR");
        }
    }
    for (const auto* ie : find_all(ies, pfcp_core::IeType::RemoveQer)) {
        const auto value = id_value(*ie, pfcp_core::IeType::QerId);
        const auto id = value.has_value() ? pfcp_core::decode_qer_id(*value) : std::nullopt;
        if (!id.has_value() || !classifier.remove_qer(teid, *id)) {
            out.other_qer = true;
        }
    }
    return out;
}

} // namespace upf::sdf
