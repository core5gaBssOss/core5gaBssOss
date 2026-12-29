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
    if (v > static_cast<std::uint8_t>(pfcp_core::InterfaceValue::VnInternalSource)) {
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
    if (const auto* ie = find(*pdi, pfcp_core::IeType::TrafficEndpointId);
        ie != nullptr && !ie->value.empty()) {
        out.traffic_endpoint = ie->value.front();
    }
    if (const auto* ie = find(*pdi, pfcp_core::IeType::UeIpAddress); ie != nullptr) {
        out.ue_ip = pfcp_core::decode_ue_ip_address(ie->value);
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
        out.more_qers = find_all(*ies, pfcp_core::IeType::QerId).size() > 1;
    }
    return out;
}

std::uint64_t quota_octets(std::uint64_t provisioned) {
    return std::max<std::uint64_t>(provisioned, 1);
}

std::optional<UrrLimits> parse_urr_limits(const std::vector<std::uint8_t>& value) {
    const auto ies = pfcp_core::decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id_ie = find(*ies, pfcp_core::IeType::UrrId);
    const auto id = id_ie != nullptr ? pfcp_core::decode_urr_id(id_ie->value) : std::nullopt;
    if (!id.has_value()) {
        return std::nullopt;
    }
    UrrLimits out;
    out.urr_id = *id;
    const auto* threshold_ie = find(*ies, pfcp_core::IeType::VolumeThreshold);
    const auto* quota_ie = find(*ies, pfcp_core::IeType::VolumeQuota);
    out.volume_present = threshold_ie != nullptr || quota_ie != nullptr;
    if (threshold_ie != nullptr) {
        const auto v = pfcp_core::decode_volume_total(threshold_ie->value);
        if (!v.has_value()) {
            return std::nullopt;
        }
        out.volume_threshold = *v;
    }
    if (quota_ie != nullptr) {
        const auto v = pfcp_core::decode_volume_total(quota_ie->value);
        if (!v.has_value()) {
            return std::nullopt;
        }
        out.volume_quota = quota_octets(*v);
    }
    // ADR-0806: the time part.
    if (const auto* ie = find(*ies, pfcp_core::IeType::MeasurementMethod); ie != nullptr) {
        const auto method = pfcp_core::decode_measurement_method(ie->value);
        if (!method.has_value()) {
            return std::nullopt;
        }
        out.measure_duration = method->durat;
    }
    const auto seconds = [&](pfcp_core::IeType type, std::optional<std::uint32_t>& field) -> bool {
        const auto* ie = find(*ies, type);
        if (ie == nullptr) {
            return true;
        }
        field = pfcp_core::decode_seconds(ie->value);
        return field.has_value();
    };
    if (!seconds(pfcp_core::IeType::TimeThreshold, out.time_threshold_s) ||
        !seconds(pfcp_core::IeType::TimeQuota, out.time_quota_s) ||
        !seconds(pfcp_core::IeType::InactivityDetectionTime, out.inactivity_detection_s)) {
        return std::nullopt;
    }
    return out;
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
    if (const auto* ie = find(*ies, pfcp_core::IeType::Mbr); ie != nullptr) {
        out.mbr = pfcp_core::decode_mbr(ie->value);
        if (!out.mbr.has_value()) {
            return std::nullopt;
        }
    }
    return out;
}

namespace {

void read_ports(std::span<const std::uint8_t> packet,
                std::size_t at,
                pfcp_core::PacketFiveTuple& tuple) {
    const bool has_ports = tuple.protocol == 6 || tuple.protocol == 17 || tuple.protocol == 132;
    if (has_ports && packet.size() >= at + 4) {
        tuple.src_port = be16(packet.data() + at);
        tuple.dst_port = be16(packet.data() + at + 2);
    }
}

std::optional<pfcp_core::PacketFiveTuple> ipv6_five_tuple(std::span<const std::uint8_t> packet) {
    constexpr std::size_t kHeader = 40; // RFC 8200 3
    if (packet.size() < kHeader) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 16> src{};
    std::array<std::uint8_t, 16> dst{};
    std::copy_n(packet.begin() + 8, 16, src.begin());
    std::copy_n(packet.begin() + 24, 16, dst.begin());
    pfcp_core::PacketFiveTuple t;
    t.src = src;
    t.dst = dst;
    t.protocol = packet[6];
    std::size_t at = kHeader;
    bool first_fragment = true;
    while (packet.size() >= at + 8) {
        std::size_t length = 0;
        switch (t.protocol) {
            case 0:  // Hop-by-Hop Options, RFC 8200 4.3
            case 43: // Routing, 4.4
            case 60: // Destination Options, 4.6
                length = (static_cast<std::size_t>(packet[at + 1]) + 1) * 8;
                break;
            case 44: // Fragment, 4.5
                length = 8;
                first_fragment = first_fragment && (be16(packet.data() + at + 2) & 0xFFF8) == 0;
                break;
            case 51: // Authentication Header, RFC 4302 2.2
                length = (static_cast<std::size_t>(packet[at + 1]) + 2) * 4;
                break;
            default:
                break;
        }
        if (length == 0) {
            break;
        }
        t.protocol = packet[at];
        at += length;
        if (!first_fragment) {
            break; // what follows is the middle of a payload
        }
    }
    if (first_fragment) {
        read_ports(packet, at, t);
    }
    return t;
}

} // namespace

std::optional<pfcp_core::PacketFiveTuple> five_tuple(std::span<const std::uint8_t> packet) {
    if (!packet.empty() && (packet[0] >> 4) == 6) {
        return ipv6_five_tuple(packet);
    }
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
    t.src = std::array<std::uint8_t, 4>{packet[12], packet[13], packet[14], packet[15]};
    t.dst = std::array<std::uint8_t, 4>{packet[16], packet[17], packet[18], packet[19]};
    if ((be16(packet.data() + 6) & 0x1FFF) == 0) { // the first fragment
        read_ports(packet, ihl, t);
    }
    return t;
}

pfcp_core::UeAddresses addresses_of(const pfcp_core::UeIpAddress& ue_ip) {
    return {ue_ip.ipv4, ue_ip.ipv6};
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
        rule.flow_descriptions.push_back(description);
    }
    rule.pdr_id = pdr.pdr_id;
    rule.precedence = pdr.precedence;
    rule.urr_id = pdr.urr_id;
    rule.qer_id = pdr.qer_id;
    rule.far_id = pdr.far_id;
    rule.session_qer_too = pdr.more_qers;
    return rule;
}

void Classifier::set_default_precedence(std::uint32_t teid, std::uint32_t precedence) {
    std::lock_guard lock(mutex_);
    sessions_[teid].default_precedence = precedence;
}

void Classifier::set_ue(std::uint32_t teid, const pfcp_core::UeAddresses& ue) {
    std::lock_guard lock(mutex_);
    sessions_[teid].ue = ue;
}

void Classifier::set_endpoint(std::uint32_t teid, std::uint8_t endpoint_id) {
    std::lock_guard lock(mutex_);
    sessions_[teid].endpoints.insert(endpoint_id);
}

bool Classifier::has_endpoint(std::uint32_t teid, std::uint8_t endpoint_id) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && s->second.endpoints.contains(endpoint_id);
}

bool Classifier::from_ue(std::uint32_t teid, std::span<const std::uint8_t> packet) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end() || s->second.ue.empty()) {
        return true;
    }
    const auto tuple = five_tuple(packet);
    return tuple.has_value() && s->second.ue.contains(tuple->src);
}

void Classifier::add_rule(std::uint32_t teid, Rule rule) {
    std::lock_guard lock(mutex_);
    add_rule_locked(teid, std::move(rule));
}

void Classifier::install(std::uint32_t teid, NewFlows flows) {
    std::lock_guard lock(mutex_);
    for (const auto& qer : flows.qers) {
        set_qer_locked(teid, qer);
    }
    for (const auto& urr : flows.urrs) {
        add_urr_locked(teid, urr);
    }
    for (auto& rule : flows.rules) {
        add_rule_locked(teid, std::move(rule));
    }
}

void Classifier::add_rule_locked(std::uint32_t teid, Rule rule) {
    auto& session = sessions_[teid];
    auto& rules = session.rules;
    std::erase_if(rules, [&](const Rule& r) { return r.pdr_id == rule.pdr_id; });
    rule.flows.clear();
    for (const auto& description : rule.flow_descriptions) {
        rule.flows.push_back(flow_of(session, description));
    }
    const auto at = std::upper_bound(
        rules.begin(), rules.end(), rule.precedence, [](std::uint32_t p, const Rule& r) {
            return p < r.precedence;
        });
    rules.insert(at, std::move(rule));
}

namespace {
std::uint64_t flow_key(std::uint32_t teid, std::uint32_t qer_id) {
    return (static_cast<std::uint64_t>(teid) << 32) | qer_id;
}
} // namespace

void Classifier::set_qer(std::uint32_t teid, const QerInfo& qer) {
    std::lock_guard lock(mutex_);
    set_qer_locked(teid, qer);
}

void Classifier::set_qer_locked(std::uint32_t teid, const QerInfo& qer) {
    sessions_[teid].qers[qer.qer_id] = qer;
    const auto mbr = qer.mbr.value_or(pfcp_core::Mbr{});
    flow_mbr_.set(flow_key(teid, qer.qer_id), mbr.ul_kbps, mbr.dl_kbps);
}

bool Classifier::within_mbr(std::uint32_t teid,
                            std::uint32_t qer_id,
                            bool uplink,
                            std::uint64_t octets,
                            std::uint64_t now_ns) {
    return flow_mbr_.allow(flow_key(teid, qer_id),
                           uplink ? RateLimiter::Direction::Uplink
                                  : RateLimiter::Direction::Downlink,
                           octets,
                           now_ns);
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
    if (qer.mbr.has_value()) {
        q->second.mbr = qer.mbr;
        flow_mbr_.update(flow_key(teid, qer.qer_id), qer.mbr->ul_kbps, qer.mbr->dl_kbps);
    }
    return true;
}

bool Classifier::has_qer(std::uint32_t teid, std::uint32_t qer_id) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s != sessions_.end() && s->second.qers.contains(qer_id);
}

void Classifier::set_reporting_mode(usage::ReportingMode mode) {
    std::lock_guard lock(mutex_);
    mode_ = mode;
}

namespace {
Crossing sdf_crossing(std::uint32_t urr_id, const usage::Crossing& c) {
    Crossing out{urr_id, c.volumes, c.quota_exhausted};
    out.volume_threshold = c.volume_threshold;
    out.time_threshold = c.time_threshold;
    out.time_quota = c.time_quota;
    out.duration_s = c.duration_s;
    return out;
}
} // namespace

void Classifier::add_urr(std::uint32_t teid, const UrrLimits& limits) {
    std::lock_guard lock(mutex_);
    add_urr_locked(teid, limits);
}

void Classifier::add_urr_locked(std::uint32_t teid, const UrrLimits& limits) {
    auto& urr = sessions_[teid].urrs[limits.urr_id];
    urr = Urr{limits, usage::UrrReporting(limits.volume_threshold, limits.volume_quota), {}};
    // ADR-0806.
    urr.reporting.set_time(usage::TimeLimits{limits.measure_duration.value_or(false),
                                             limits.time_threshold_s.value_or(0),
                                             limits.time_quota_s.value_or(0),
                                             limits.inactivity_detection_s.value_or(0)},
                           clock_());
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
    Urr& urr = u->second;
    const std::uint64_t now = clock_();
    if (limits.volume_present) {
        urr.limits.volume_threshold = limits.volume_threshold;
        urr.limits.volume_quota = limits.volume_quota;
        urr.reporting.update(limits.volume_threshold, limits.volume_quota);
    }
    // ADR-0806: a Measurement Method that turns duration measurement on or off sets the time part
    // anew; otherwise the time values present replace the stored ones.
    if (limits.measure_duration.has_value() &&
        *limits.measure_duration != urr.reporting.time_limits().measure) {
        const auto& old = urr.reporting.time_limits();
        urr.reporting.set_time(
            usage::TimeLimits{*limits.measure_duration,
                              limits.time_threshold_s.value_or(old.threshold_s),
                              limits.time_quota_s.value_or(old.quota_s),
                              limits.inactivity_detection_s.value_or(old.inactivity_detection_s)},
            now);
    } else {
        urr.reporting.update_time(
            limits.time_threshold_s, limits.time_quota_s, limits.inactivity_detection_s, now);
    }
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
    auto ue = session.ue;
    if (ue.empty()) {
        const auto& side = uplink ? tuple->src : tuple->dst;
        if (side.v6) {
            ue.ipv6_prefix = side.octets;
        } else {
            ue.ipv4.emplace();
            std::copy_n(side.octets.begin(), 4, ue.ipv4->begin());
        }
    }
    for (const auto& rule : session.rules) {
        if (session.default_precedence.has_value() &&
            rule.precedence >= *session.default_precedence) {
            break; // the default PDR wins from here on (ascending order)
        }
        if (rule.uplink != uplink) {
            continue;
        }
        const auto hit = std::ranges::find_if(rule.filters, [&](const auto& f) {
            return uplink ? pfcp_core::matches_uplink(f, *tuple, ue)
                          : pfcp_core::matches_downlink(f, *tuple, ue);
        });
        if (hit == rule.filters.end()) {
            continue;
        }
        Match m;
        if (const auto at = static_cast<std::size_t>(hit - rule.filters.begin());
            at < rule.flows.size()) {
            m.flow = rule.flows[at];
        }
        m.pdr_id = rule.pdr_id;
        m.far_id = rule.far_id;
        if (rule.urr_id.has_value() && session.urrs.contains(*rule.urr_id)) {
            m.urr_id = rule.urr_id;
        }
        if (rule.qer_id.has_value()) {
            if (const auto q = session.qers.find(*rule.qer_id); q != session.qers.end()) {
                m.own_qer = !rule.session_qer_too;
                m.qer_id = rule.qer_id;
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

Classifier::Admission
Classifier::admit(std::uint32_t teid, std::uint32_t urr_id, bool uplink, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return {};
    }
    const auto u = s->second.urrs.find(urr_id);
    if (u == s->second.urrs.end()) {
        return {};
    }
    // ADR-0803: the same reporting rules as the session URR (upf::usage::UrrReporting).
    Urr& urr = u->second;
    const auto decided = urr.reporting.admit(urr.used, uplink, octets, mode_, clock_());
    Admission out{decided.forward, std::nullopt};
    if (decided.crossing.has_value()) {
        out.crossing = sdf_crossing(urr_id, *decided.crossing);
    }
    return out;
}

void Classifier::give_back(std::uint32_t teid,
                           std::uint32_t urr_id,
                           bool uplink,
                           std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return;
    }
    if (const auto u = s->second.urrs.find(urr_id); u != s->second.urrs.end()) {
        u->second.used = usage::minus(
            u->second.used, usage::Volumes{octets, uplink ? octets : 0, uplink ? 0 : octets});
    }
}

std::optional<std::uint32_t> Classifier::flow_of(Session& session, const std::string& description) {
    auto& flows = session.flows;
    auto at = std::ranges::find(flows, description, [](const auto& flow) { return flow.first; });
    if (at == flows.end() && flows.size() < kMaxFlows) {
        at = flows.insert(flows.end(), {description, {}});
    } else if (at == flows.end()) {
        std::set<std::uint32_t> used;
        for (const auto& rule : session.rules) {
            for (const auto& flow : rule.flows) {
                if (flow.has_value()) {
                    used.insert(*flow);
                }
            }
        }
        for (std::uint32_t i = 0; i < flows.size(); ++i) {
            if (!used.contains(i)) {
                flows[i] = {description, {}};
                return i;
            }
        }
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(at - flows.begin());
}

void Classifier::count_flow(
    std::uint32_t teid, const Match& match, bool uplink, std::uint64_t octets, bool add) {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return;
    }
    const usage::Volumes packet{octets, uplink ? octets : 0, uplink ? 0 : octets};
    const auto count = [&](usage::Volumes& volumes) {
        if (!add) {
            volumes = usage::minus(volumes, packet);
            return;
        }
        volumes.total += packet.total;
        volumes.uplink += packet.uplink;
        volumes.downlink += packet.downlink;
    };
    if (match.urr_id.has_value()) {
        count(s->second.own_urrs);
    }
    if (match.flow.has_value() && *match.flow < s->second.flows.size()) {
        count(s->second.flows[*match.flow].second);
    }
}

usage::Volumes Classifier::own_urr_volumes(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s == sessions_.end() ? usage::Volumes{} : s->second.own_urrs;
}

std::vector<std::pair<std::string, usage::Volumes>>
Classifier::flow_volumes(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    return s == sessions_.end() ? std::vector<std::pair<std::string, usage::Volumes>>{}
                                : s->second.flows;
}

std::vector<std::pair<std::uint32_t, Crossing>> Classifier::check_time() {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<std::uint32_t, Crossing>> out;
    const std::uint64_t now = clock_();
    for (auto& [teid, session] : sessions_) {
        for (auto& [urr_id, urr] : session.urrs) {
            if (!urr.reporting.time_limits().measure) {
                continue;
            }
            if (const auto c = urr.reporting.evaluate_at(urr.used, mode_, now); c.has_value()) {
                out.emplace_back(teid, sdf_crossing(urr_id, *c));
            }
        }
    }
    return out;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>>
Classifier::final_durations(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return out;
    }
    const std::uint64_t now = clock_();
    for (const auto& [urr_id, urr] : s->second.urrs) {
        if (const auto d = urr.reporting.final_duration_s(mode_, now); d.has_value()) {
            out.emplace_back(urr_id, *d);
        }
    }
    return out;
}

std::optional<std::uint32_t> Classifier::final_duration(std::uint32_t teid,
                                                        std::uint32_t urr_id) const {
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(teid);
    if (s == sessions_.end()) {
        return std::nullopt;
    }
    const auto it = s->second.urrs.find(urr_id);
    if (it == s->second.urrs.end()) {
        return std::nullopt;
    }
    return it->second.reporting.final_duration_s(mode_, clock_());
}

void Classifier::set_clock(std::uint64_t (*clock)()) {
    std::lock_guard lock(mutex_);
    clock_ = clock;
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
        out.emplace_back(id, urr.used);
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
    flow_mbr_.remove(flow_key(teid, qer_id));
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
    const auto final_usage = urr.reporting.final_usage(urr.used, mode_);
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
        out.emplace_back(id, urr.reporting.final_usage(urr.used, mode_));
    }
    for (const auto& [id, qer] : s->second.qers) {
        flow_mbr_.remove(flow_key(teid, id));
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
    const auto urrs = find_all(ies, pfcp_core::IeType::RemoveUrr);
    out.packet_still_under_way = !urrs.empty() && !classifier.packets().wait();
    for (const auto* ie : urrs) {
        const auto value = id_value(*ie, pfcp_core::IeType::UrrId);
        const auto id = value.has_value() ? pfcp_core::decode_urr_id(*value) : std::nullopt;
        const auto seconds = id.has_value() ? classifier.final_duration(teid, *id) : std::nullopt;
        const auto usage = id.has_value() ? classifier.remove_urr(teid, *id) : std::nullopt;
        if (usage.has_value()) {
            out.usage.emplace_back(*id, *usage);
            if (seconds.has_value()) {
                out.durations.emplace_back(*id, *seconds);
            }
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
