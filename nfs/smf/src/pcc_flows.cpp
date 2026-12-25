#include "pcc_flows.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <set>

#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"
#include "usage_reporting.hpp"

namespace smf::pcc {

namespace {

using nlohmann::json;

void put(std::vector<std::uint8_t>& out,
         pfcp_core::IeType type,
         const std::vector<std::uint8_t>& v) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), v);
}

// FlowDirection (TS 29.512 5.6.3.x): DOWNLINK, UPLINK, BIDIRECTIONAL, UNSPECIFIED. TS 24.501
// 9.11.4.13 packet filter direction: 01 downlink only, 10 uplink only, 11 bidirectional.
std::optional<std::uint8_t> nas_direction(const json& flow_direction) {
    if (flow_direction.is_null()) {
        return 3;
    }
    if (!flow_direction.is_string()) {
        return std::nullopt;
    }
    const auto d = flow_direction.get<std::string>();
    if (d == "DOWNLINK") {
        return 1;
    }
    if (d == "UPLINK") {
        return 2;
    }
    if (d == "BIDIRECTIONAL" || d == "UNSPECIFIED") {
        return 3;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> optional_rate(const std::optional<std::string>& rate, bool& bad) {
    if (!rate.has_value()) {
        return std::nullopt;
    }
    const auto bps = bit_rate_bps(*rate);
    bad = bad || !bps.has_value();
    return bps;
}

std::uint32_t kbps(std::uint64_t bps) {
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(bps / 1000, 0xFFFFFFFFULL));
}

std::vector<std::uint8_t> create_pdr(const SdfFlow& flow,
                                     bool uplink,
                                     const pfcp_core::UeAddresses& ue,
                                     bool with_urr,
                                     bool session_qer,
                                     bool traffic_endpoint = false,
                                     bool say_n3 = false) {
    std::vector<std::uint8_t> pdi;
    put(pdi,
        pfcp_core::IeType::SourceInterface,
        pfcp_core::encode_source_interface(uplink ? pfcp_core::InterfaceValue::Access
                                                  : pfcp_core::InterfaceValue::Core));
    if (say_n3) {
        put(pdi, pfcp_core::IeType::InterfaceType3gpp, {pfcp_core::kInterfaceTypeN3For3gppAccess});
    }
    if (traffic_endpoint) { // it has the F-TEID and the UE's address
        put(pdi, pfcp_core::IeType::TrafficEndpointId, {kN3EndpointId});
    } else if (uplink) {
        put(pdi, pfcp_core::IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(kChooseId));
    }
    if (!ue.empty() && !traffic_endpoint) {
        put(pdi,
            pfcp_core::IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address(
                {.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix, .destination = !uplink}));
    }
    for (const auto& description : flow.flow_descriptions) {
        pfcp_core::SdfFilter filter;
        filter.flow_description = description;
        put(pdi, pfcp_core::IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
    }
    if (uplink) {
        put(pdi, pfcp_core::IeType::Qfi, pfcp_core::encode_qfi(flow.qos.qfi));
    }

    std::vector<std::uint8_t> pdr;
    put(pdr,
        pfcp_core::IeType::PdrId,
        pfcp_core::encode_pdr_id(uplink ? flow.uplink_pdr_id : flow.downlink_pdr_id));
    put(pdr, pfcp_core::IeType::Precedence, pfcp_core::encode_precedence(flow.precedence));
    put(pdr, pfcp_core::IeType::Pdi, pdi);
    put(pdr,
        pfcp_core::IeType::FarId,
        pfcp_core::encode_far_id(!uplink      ? kDownlinkFarId
                                 : flow.local ? kLocalFarId
                                              : kUplinkFarId));
    if (with_urr) {
        put(pdr, pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(flow.urr_id));
    }
    put(pdr, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
    if (session_qer && !flow.qos.gbr.has_value()) {
        // The Session-AMBR is for all non-GBR flows together (TS 23.501 5.7.2.6).
        put(pdr, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(kSessionQerId));
    }
    return pdr;
}

} // namespace

bool granted(const SdfFlow& flow,
             const std::map<std::int64_t, std::uint64_t>& granted_octets,
             const TimeGrants& time_grants) {
    return flow.online && flow.rating_group.has_value() &&
           (granted_octets.contains(*flow.rating_group) ||
            time_grants.seconds.contains(*flow.rating_group));
}

std::optional<std::uint64_t> bit_rate_bps(const std::string& rate) {
    const auto space = rate.find(' ');
    if (space == std::string::npos || space == 0) {
        return std::nullopt;
    }
    const auto number = rate.substr(0, space);
    const auto unit = rate.substr(space + 1);
    const auto dot = number.find('.');
    const auto int_part = number.substr(0, dot);
    const auto frac_part = dot == std::string::npos ? std::string{} : number.substr(dot + 1);
    const auto digits = [](const std::string& s) {
        return !s.empty() && s.size() <= 15 &&
               std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
    };
    if (!digits(int_part) || (dot != std::string::npos && !digits(frac_part))) {
        return std::nullopt;
    }
    std::uint64_t multiplier = 0;
    if (unit == "bps") {
        multiplier = 1;
    } else if (unit == "Kbps") {
        multiplier = 1000;
    } else if (unit == "Mbps") {
        multiplier = 1000000;
    } else if (unit == "Gbps") {
        multiplier = 1000000000;
    } else if (unit == "Tbps") {
        multiplier = 1000000000000ULL;
    } else {
        return std::nullopt;
    }
    const long double value = std::stold(number);
    const long double bps = value * static_cast<long double>(multiplier);
    if (bps > 1.8e19L) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(bps);
}

namespace {

// The 5QI, ARP and bit rates of `data`, the QosData of PCC rule `key`.
tl::expected<void, std::string> apply_qos(SdfFlow& flow, const json& data, const std::string& key) {
    sbi_gen::QosData qos;
    try {
        qos = data.get<sbi_gen::QosData>();
    } catch (const json::exception& e) {
        return tl::make_unexpected("QosData of " + key + " does not parse: " + e.what());
    }
    if (!qos.n5qi.has_value() || *qos.n5qi < 1 || *qos.n5qi > 255) {
        return tl::make_unexpected("QosData of " + key + " has no usable 5qi");
    }
    flow.qos.five_qi = static_cast<long>(*qos.n5qi);
    if (qos.arp.has_value()) {
        flow.qos.arp_priority_level = static_cast<long>(qos.arp->priorityLevel);
        flow.qos.arp_may_trigger_pre_emption =
            qos.arp->preemptCap.value == sbi_gen::PreemptionCapability::MAY_PREEMPT;
        flow.qos.arp_pre_emptable =
            qos.arp->preemptVuln.value == sbi_gen::PreemptionVulnerability::PREEMPTABLE;
    }
    bool bad_rate = false;
    const auto gbr_ul = optional_rate(qos.gbrUl, bad_rate);
    const auto gbr_dl = optional_rate(qos.gbrDl, bad_rate);
    flow.mbr_ul_bps = optional_rate(qos.maxbrUl, bad_rate);
    flow.mbr_dl_bps = optional_rate(qos.maxbrDl, bad_rate);
    if (bad_rate) {
        return tl::make_unexpected("QosData of " + key +
                                   " has a bit rate that is not a "
                                   "TS 29.571 BitRate");
    }
    if (gbr_ul.has_value() || gbr_dl.has_value()) {
        if (!gbr_ul.has_value() || !gbr_dl.has_value() || !flow.mbr_ul_bps.has_value() ||
            !flow.mbr_dl_bps.has_value()) {
            return tl::make_unexpected("QosData of " + key +
                                       " is GBR but lacks one of "
                                       "gbrUl, gbrDl, maxbrUl, maxbrDl");
        }
        flow.qos.gbr =
            smf::n2::QosFlowSetup::Gbr{*flow.mbr_dl_bps, *flow.mbr_ul_bps, *gbr_dl, *gbr_ul};
    }
    return {};
}

} // namespace

tl::expected<std::vector<SdfFlow>, std::string>
sdf_flows_from(const sbi_gen::SmPolicyDecision& decision, std::uint8_t default_qfi) {
    std::vector<SdfFlow> flows;
    if (!decision.pccRules.has_value() || decision.pccRules->is_null()) {
        return flows;
    }
    if (!decision.pccRules->is_object()) {
        return tl::make_unexpected(std::string("pccRules is not a map"));
    }
    const json qos_decs = decision.qosDecs.value_or(json::object());
    const json chg_decs = decision.chgDecs.value_or(json::object());
    const json tc_decs = decision.traffContDecs.value_or(json::object());
    std::set<std::uint8_t> used_qfi{default_qfi};
    for (const auto& [key, value] : decision.pccRules->items()) {
        if (value.is_null()) {
            continue; // a removed rule in an update (PccRule is nullable in the map)
        }
        sbi_gen::PccRule rule;
        try {
            rule = value.get<sbi_gen::PccRule>();
        } catch (const json::exception& e) {
            return tl::make_unexpected("PCC rule " + key + " does not parse: " + e.what());
        }
        if (!rule.flowInfos.has_value() || rule.flowInfos->empty()) {
            return tl::make_unexpected("PCC rule " + key +
                                       " has no flowInfos (application detection is not "
                                       "supported)");
        }
        if (flows.size() == kMaxFlows) {
            return tl::make_unexpected(std::string("more than 8 SDF PCC rules in one session"));
        }
        SdfFlow flow;
        flow.pcc_rule_id = rule.pccRuleId;
        const auto precedence = rule.precedence.value_or(255);
        if (precedence > 255) {
            return tl::make_unexpected("PCC rule " + key +
                                       " precedence above 255 (one octet in the NAS QoS rule)");
        }
        flow.precedence = static_cast<std::uint8_t>(precedence);
        std::optional<std::uint8_t> direction;
        for (const auto& info : *rule.flowInfos) {
            if (!info.flowDescription.has_value() ||
                !pfcp_core::parse_ip_filter_rule(*info.flowDescription).has_value()) {
                return tl::make_unexpected("PCC rule " + key +
                                           " has a flow description this SMF cannot install: " +
                                           info.flowDescription.value_or("<none>"));
            }
            const auto d = nas_direction(info.flowDirection.value_or(json(nullptr)));
            if (!d.has_value() || (direction.has_value() && *direction != *d)) {
                return tl::make_unexpected("PCC rule " + key +
                                           " has an unsupported or mixed flowDirection");
            }
            direction = d;
            flow.flow_descriptions.push_back(*info.flowDescription);
        }
        flow.direction = direction.value_or(3);

        if (!rule.refQosData.has_value() || rule.refQosData->size() != 1 ||
            !qos_decs.contains(rule.refQosData->front())) {
            return tl::make_unexpected("PCC rule " + key + " needs exactly one known refQosData");
        }
        flow.qos_id = rule.refQosData->front();
        if (auto applied = apply_qos(flow, qos_decs.at(flow.qos_id), key); !applied) {
            return tl::make_unexpected(applied.error());
        }
        std::uint8_t qfi = static_cast<std::uint8_t>(flow.qos.five_qi & 0x3F);
        for (std::uint8_t candidate = 1; qfi == 0 || used_qfi.contains(qfi); ++candidate) {
            if (candidate > 63) {
                return tl::make_unexpected(std::string("no free QFI"));
            }
            qfi = candidate;
        }
        used_qfi.insert(qfi);
        flow.qos.qfi = qfi;

        if (rule.refChgData.has_value() && !rule.refChgData->empty()) {
            if (rule.refChgData->size() != 1 || !chg_decs.contains(rule.refChgData->front())) {
                return tl::make_unexpected("PCC rule " + key +
                                           " needs exactly one known "
                                           "refChgData");
            }
            sbi_gen::ChargingData chg;
            try {
                chg = chg_decs.at(rule.refChgData->front()).get<sbi_gen::ChargingData>();
            } catch (const json::exception& e) {
                return tl::make_unexpected("ChargingData of " + key +
                                           " does not parse: " + e.what());
            }
            if (chg.ratingGroup.has_value()) {
                flow.rating_group = static_cast<std::int64_t>(*chg.ratingGroup);
            }
            flow.online = chg.online.value_or(false);
        }
        if (rule.refTcData.has_value() && !rule.refTcData->empty()) { // ADR-0878
            const auto& id = rule.refTcData->front();
            if (rule.refTcData->size() != 1 || !tc_decs.contains(id)) {
                return tl::make_unexpected("PCC rule " + key +
                                           " needs exactly one known refTcData");
            }
            const auto routes = tc_decs.at(id).find("routeToLocs");
            if (routes != tc_decs.at(id).end() && routes->is_array()) {
                for (const auto& route : *routes) {
                    if (route.is_object() && route.contains("dnai")) {
                        flow.dnais.push_back(route.at("dnai").get<std::string>());
                    }
                }
            }
        }
        const auto index = flows.size();
        flow.uplink_pdr_id = static_cast<std::uint16_t>(kFirstUplinkPdrId + index);
        flow.downlink_pdr_id = static_cast<std::uint16_t>(kFirstDownlinkPdrId + index);
        flow.qer_id = static_cast<std::uint32_t>(kFirstQerId + index);
        flow.urr_id = static_cast<std::uint32_t>(kFirstUrrId + index);
        flows.push_back(std::move(flow));
    }
    return flows;
}

std::set<std::string> removed_rule_ids(const sbi_gen::SmPolicyDecision& decision) {
    std::set<std::string> ids;
    if (decision.pccRules.has_value() && decision.pccRules->is_object()) {
        for (const auto& [id, rule] : decision.pccRules->items()) {
            if (rule.is_null()) {
                ids.insert(id);
            }
        }
    }
    return ids;
}

std::size_t flow_index(const SdfFlow& flow) {
    return static_cast<std::size_t>(flow.downlink_pdr_id - kFirstDownlinkPdrId);
}

std::uint8_t nas_qos_rule_id(std::size_t index) {
    return static_cast<std::uint8_t>(2 + index);
}

bool same_authorization(const SdfFlow& a, const SdfFlow& b) {
    const auto gbr = [](const SdfFlow& f) {
        const auto g = f.qos.gbr.value_or(smf::n2::QosFlowSetup::Gbr{});
        return std::array{g.mfbr_dl_bps, g.mfbr_ul_bps, g.gfbr_dl_bps, g.gfbr_ul_bps};
    };
    return a.precedence == b.precedence && a.flow_descriptions == b.flow_descriptions &&
           a.direction == b.direction && a.qos.five_qi == b.qos.five_qi &&
           a.qos.arp_priority_level == b.qos.arp_priority_level &&
           a.qos.arp_may_trigger_pre_emption == b.qos.arp_may_trigger_pre_emption &&
           a.qos.arp_pre_emptable == b.qos.arp_pre_emptable && gbr(a) == gbr(b) &&
           a.mbr_ul_bps == b.mbr_ul_bps && a.mbr_dl_bps == b.mbr_dl_bps &&
           a.rating_group == b.rating_group && a.online == b.online && a.dnais == b.dnais;
}

SdfFlow with_rates_of(SdfFlow installed, const SdfFlow& authorized) {
    installed.qos.gbr = authorized.qos.gbr;
    installed.mbr_ul_bps = authorized.mbr_ul_bps;
    installed.mbr_dl_bps = authorized.mbr_dl_bps;
    return installed;
}

bool only_rates_differ(const SdfFlow& a, const SdfFlow& b) {
    return a.qos.gbr.has_value() == b.qos.gbr.has_value() &&
           a.mbr_ul_bps.has_value() == b.mbr_ul_bps.has_value() &&
           a.mbr_dl_bps.has_value() == b.mbr_dl_bps.has_value() && !same_authorization(a, b) &&
           same_authorization(with_rates_of(a, b), b);
}

std::vector<SdfFlow> flows_with_new_qos(const std::vector<SdfFlow>& flows,
                                        const sbi_gen::SmPolicyDecision& decision) {
    std::vector<SdfFlow> out;
    const json qos_decs = decision.qosDecs.value_or(json::object());
    const json pcc_rules = decision.pccRules.value_or(json::object());
    for (auto flow : flows) {
        if (!qos_decs.contains(flow.qos_id) || pcc_rules.contains(flow.pcc_rule_id)) {
            continue;
        }
        flow.qos.gbr.reset();
        if (apply_qos(flow, qos_decs.at(flow.qos_id), flow.pcc_rule_id)) {
            out.push_back(std::move(flow));
        }
    }
    return out;
}

void append_bit_rates(std::vector<std::uint8_t>& qer, const SdfFlow& flow) {
    if (flow.mbr_ul_bps.has_value() || flow.mbr_dl_bps.has_value()) {
        put(qer,
            pfcp_core::IeType::Mbr,
            pfcp_core::encode_mbr(
                {kbps(flow.mbr_ul_bps.value_or(0)), kbps(flow.mbr_dl_bps.value_or(0))}));
    }
    if (const auto& gbr = flow.qos.gbr; gbr.has_value()) {
        put(qer,
            pfcp_core::IeType::Gbr,
            pfcp_core::encode_gbr({kbps(gbr->gfbr_ul_bps), kbps(gbr->gfbr_dl_bps)}));
    }
}

std::vector<std::uint8_t> rate_update_ies(const std::vector<SdfFlow>& flows) {
    std::vector<std::uint8_t> ies;
    for (const auto& flow : flows) {
        std::vector<std::uint8_t> qer;
        put(qer, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
        append_bit_rates(qer, flow);
        put(ies, pfcp_core::IeType::UpdateQer, qer);
    }
    return ies;
}

smf::nas5gsm::QosRule nas_qos_rule(const SdfFlow& flow, std::size_t index) {
    smf::nas5gsm::QosRule rule;
    rule.id = nas_qos_rule_id(index);
    rule.precedence = flow.precedence;
    rule.qfi = flow.qos.qfi;
    rule.direction = flow.direction;
    for (const auto& description : flow.flow_descriptions) {
        rule.filters.push_back(*pfcp_core::parse_ip_filter_rule(description)); // checked above
    }
    return rule;
}

smf::nas5gsm::QosFlowDescription nas_qos_flow_description(const SdfFlow& flow) {
    smf::nas5gsm::QosFlowDescription d;
    d.qfi = flow.qos.qfi;
    d.five_qi = static_cast<std::uint8_t>(flow.qos.five_qi);
    if (flow.qos.gbr.has_value()) {
        d.gfbr_ul_kbps = kbps(flow.qos.gbr->gfbr_ul_bps);
        d.gfbr_dl_kbps = kbps(flow.qos.gbr->gfbr_dl_bps);
        d.mfbr_ul_kbps = kbps(flow.qos.gbr->mfbr_ul_bps);
        d.mfbr_dl_kbps = kbps(flow.qos.gbr->mfbr_dl_bps);
    }
    return d;
}

std::uint64_t volume_threshold(std::uint64_t granted_octets) {
    return smf::usage::volume_threshold(granted_octets);
}

std::uint32_t time_threshold(std::uint32_t granted_seconds) {
    return smf::usage::time_threshold(granted_seconds);
}

std::vector<std::uint8_t> urr_body(std::uint32_t urr_id,
                                   std::optional<std::uint64_t> octets,
                                   std::optional<std::uint32_t> seconds,
                                   std::uint32_t inactivity_detection_s) {
    std::vector<std::uint8_t> urr;
    put(urr, pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(urr_id));
    pfcp_core::MeasurementMethod method;
    method.volum = true;
    method.durat = seconds.has_value();
    put(urr, pfcp_core::IeType::MeasurementMethod, pfcp_core::encode_measurement_method(method));
    pfcp_core::ReportingTriggerFlags triggers;
    triggers.volth = octets.has_value();
    triggers.volqu = octets.has_value();
    triggers.timth = seconds.has_value();
    triggers.timqu = seconds.has_value();
    put(urr, pfcp_core::IeType::ReportingTriggers, pfcp_core::encode_reporting_triggers(triggers));
    if (octets.has_value()) {
        put(urr,
            pfcp_core::IeType::VolumeThreshold,
            pfcp_core::encode_volume_total(volume_threshold(*octets)));
        put(urr, pfcp_core::IeType::VolumeQuota, pfcp_core::encode_volume_total(*octets));
    }
    if (seconds.has_value()) {
        put(urr,
            pfcp_core::IeType::TimeThreshold,
            pfcp_core::encode_seconds(time_threshold(*seconds)));
        put(urr, pfcp_core::IeType::TimeQuota, pfcp_core::encode_seconds(*seconds));
        if (inactivity_detection_s != 0) {
            put(urr,
                pfcp_core::IeType::InactivityDetectionTime,
                pfcp_core::encode_seconds(inactivity_detection_s));
        }
    }
    return urr;
}

void append_establishment_ies(std::vector<std::uint8_t>& ies,
                              const std::vector<SdfFlow>& flows,
                              const pfcp_core::UeAddresses& ue,
                              const std::map<std::int64_t, std::uint64_t>& granted_octets,
                              const TimeGrants& time_grants,
                              bool session_qer,
                              bool traffic_endpoint,
                              bool say_n3) {
    for (const auto& flow : flows) {
        const bool with_urr = granted(flow, granted_octets, time_grants);
        put(ies,
            pfcp_core::IeType::CreatePdr,
            create_pdr(flow, /*uplink=*/true, ue, with_urr, session_qer, traffic_endpoint, say_n3));

        std::vector<std::uint8_t> qer;
        put(qer, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
        // Online charging without units fails closed (ADR-0745; the project's fail-closed rule,
        // docs/reviews/REVIEW-5ae0ef1.md SEC-06): the flow's PDR still matches first, and its QER
        // drops the packets, rather than let them pass uncounted.
        pfcp_core::GateStatus gate{};
        gate.ul_closed = flow.online && !with_urr;
        gate.dl_closed = gate.ul_closed;
        put(qer, pfcp_core::IeType::GateStatus, pfcp_core::encode_gate_status(gate));
        append_bit_rates(qer, flow);
        put(qer, pfcp_core::IeType::Qfi, pfcp_core::encode_qfi(flow.qos.qfi));
        put(ies, pfcp_core::IeType::CreateQer, qer);

        if (with_urr) {
            const auto rg = *flow.rating_group;
            const auto octets = granted_octets.find(rg);
            const auto seconds = time_grants.seconds.find(rg);
            put(ies,
                pfcp_core::IeType::CreateUrr,
                urr_body(flow.urr_id,
                         octets != granted_octets.end() ? std::optional(octets->second)
                                                        : std::nullopt,
                         seconds != time_grants.seconds.end() ? std::optional(seconds->second)
                                                              : std::nullopt,
                         time_grants.inactivity_detection_s));
        }
    }
}

std::vector<std::uint8_t> n3_endpoint(const pfcp_core::UeAddresses& ue) {
    std::vector<std::uint8_t> out;
    put(out, pfcp_core::IeType::TrafficEndpointId, {kN3EndpointId});
    put(out, pfcp_core::IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(kChooseId));
    if (!ue.empty()) {
        put(out,
            pfcp_core::IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address(
                {.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix, .destination = false}));
    }
    return out;
}

std::vector<std::uint8_t> uplink_pdr_at_endpoint(const SdfFlow& flow, bool with_urr) {
    return create_pdr(flow,
                      /*uplink=*/true,
                      {},
                      with_urr,
                      /*session_qer=*/true,
                      /*traffic_endpoint=*/true);
}

void append_downlink_ies(std::vector<std::uint8_t>& ies,
                         const std::vector<SdfFlow>& flows,
                         const pfcp_core::UeAddresses& ue,
                         const std::map<std::int64_t, std::uint64_t>& granted_octets,
                         const TimeGrants& time_grants) {
    for (const auto& flow : flows) {
        put(ies,
            pfcp_core::IeType::CreatePdr,
            create_pdr(flow,
                       /*uplink=*/false,
                       ue,
                       granted(flow, granted_octets, time_grants),
                       /*session_qer=*/true));
    }
}

std::vector<SdfFlow> flows_at(const std::vector<SdfFlow>& flows, bool local) {
    std::vector<SdfFlow> out;
    std::copy_if(flows.begin(), flows.end(), std::back_inserter(out), [local](const SdfFlow& f) {
        return f.local == local;
    });
    return out;
}

json to_json(const std::vector<SdfFlow>& flows) {
    json out = json::array();
    for (const auto& f : flows) {
        json j{{"pccRuleId", f.pcc_rule_id},
               {"qosId", f.qos_id},
               {"precedence", f.precedence},
               {"flowDescriptions", f.flow_descriptions},
               {"direction", f.direction},
               {"qfi", f.qos.qfi},
               {"fiveQi", f.qos.five_qi},
               {"arpPriorityLevel", f.qos.arp_priority_level},
               {"arpMayPreempt", f.qos.arp_may_trigger_pre_emption},
               {"arpPreemptable", f.qos.arp_pre_emptable},
               {"online", f.online},
               {"uplinkPdrId", f.uplink_pdr_id},
               {"downlinkPdrId", f.downlink_pdr_id},
               {"qerId", f.qer_id},
               {"urrId", f.urr_id},
               {"dnais", f.dnais},
               {"local", f.local}};
        if (f.qos.gbr.has_value()) {
            j["gbr"] = {f.qos.gbr->mfbr_dl_bps,
                        f.qos.gbr->mfbr_ul_bps,
                        f.qos.gbr->gfbr_dl_bps,
                        f.qos.gbr->gfbr_ul_bps};
        }
        if (f.mbr_ul_bps.has_value()) {
            j["mbrUlBps"] = *f.mbr_ul_bps;
        }
        if (f.mbr_dl_bps.has_value()) {
            j["mbrDlBps"] = *f.mbr_dl_bps;
        }
        if (f.rating_group.has_value()) {
            j["ratingGroup"] = *f.rating_group;
        }
        out.push_back(std::move(j));
    }
    return out;
}

std::vector<SdfFlow> flows_from_json(const json& stored) {
    std::vector<SdfFlow> flows;
    if (!stored.is_array()) {
        return flows;
    }
    for (const auto& j : stored) {
        SdfFlow f;
        f.pcc_rule_id = j.value("pccRuleId", std::string{});
        f.qos_id = j.value("qosId", std::string{});
        f.precedence = j.value("precedence", std::uint8_t{255});
        f.flow_descriptions = j.value("flowDescriptions", std::vector<std::string>{});
        f.direction = j.value("direction", std::uint8_t{3});
        f.qos.qfi = j.value("qfi", std::uint8_t{1});
        f.qos.five_qi = j.value("fiveQi", 9L);
        f.qos.arp_priority_level = j.value("arpPriorityLevel", 8L);
        f.qos.arp_may_trigger_pre_emption = j.value("arpMayPreempt", false);
        f.qos.arp_pre_emptable = j.value("arpPreemptable", false);
        if (const auto it = j.find("gbr"); it != j.end() && it->is_array() && it->size() == 4) {
            f.qos.gbr = smf::n2::QosFlowSetup::Gbr{(*it)[0].get<std::uint64_t>(),
                                                   (*it)[1].get<std::uint64_t>(),
                                                   (*it)[2].get<std::uint64_t>(),
                                                   (*it)[3].get<std::uint64_t>()};
        }
        if (j.contains("mbrUlBps")) {
            f.mbr_ul_bps = j.at("mbrUlBps").get<std::uint64_t>();
        }
        if (j.contains("mbrDlBps")) {
            f.mbr_dl_bps = j.at("mbrDlBps").get<std::uint64_t>();
        }
        if (j.contains("ratingGroup")) {
            f.rating_group = j.at("ratingGroup").get<std::int64_t>();
        }
        f.online = j.value("online", false);
        f.uplink_pdr_id = j.value("uplinkPdrId", std::uint16_t{0});
        f.downlink_pdr_id = j.value("downlinkPdrId", std::uint16_t{0});
        f.qer_id = j.value("qerId", std::uint32_t{0});
        f.urr_id = j.value("urrId", std::uint32_t{0});
        f.dnais = j.value("dnais", std::vector<std::string>{});
        f.local = j.value("local", false);
        flows.push_back(std::move(f));
    }
    return flows;
}

} // namespace smf::pcc
