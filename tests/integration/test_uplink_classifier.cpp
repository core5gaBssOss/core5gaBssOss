// ADR-0878 (TS 23.501 5.6.4.2, TS 23.502 4.3.5.4): the rules the SMF sends to an uplink classifier,
// read by the UPF's own code, and what that makes of packets.

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "downlink.hpp"
#include "n4u.hpp"
#include "n9.hpp"
#include "pcc_flows.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "relay_rules.hpp"
#include "sdf_classifier.hpp"
#include "traffic_endpoint.hpp"
#include "uplink.hpp"
#include "uplink_classifier.hpp"

#include <gtest/gtest.h>

namespace {

using Bytes = std::vector<std::uint8_t>;
using nlohmann::json;
using pfcp_core::IeType;
constexpr std::array<std::uint8_t, 4> kUe{10, 45, 0, 7};
constexpr std::array<std::uint8_t, 4> kAnchor{10, 0, 0, 1};
constexpr std::uint32_t kTeid = 0x11;

sbi_gen::SmPolicyDecision decision() {
    return json::parse(R"({
        "pccRules": {"near": {"pccRuleId": "near", "precedence": 20,
            "flowInfos": [{"flowDescription": "permit out ip from 192.0.2.0/24 to assigned"}],
            "refQosData": ["q"], "refChgData": ["c"], "refTcData": ["t"]}},
        "qosDecs": {"q": {"qosId": "q", "5qi": 8}},
        "chgDecs": {"c": {"chgId": "c", "ratingGroup": 7, "online": true}},
        "traffContDecs": {"t": {"tcId": "t", "routeToLocs": [
            {"dnai": "site-1", "routeProfId": "a"}, {"dnai": "site-2", "routeProfId": "a"}]}}
    })")
        .get<sbi_gen::SmPolicyDecision>();
}

// A UDP packet without a checksum, 28 octets.
Bytes packet(const std::array<std::uint8_t, 4>& from, const std::array<std::uint8_t, 4>& to) {
    Bytes p{0x45, 0, 0, 28, 0, 0, 0, 0, 64, 17, 0, 0};
    p.insert(p.end(), from.begin(), from.end());
    p.insert(p.end(), to.begin(), to.end());
    p.insert(p.end(), {0x10, 0, 0x20, 0, 0, 8, 0, 0});
    return p;
}

smf::ulcl::Session session() {
    auto flows = smf::pcc::sdf_flows_from(decision(), 9).value();
    flows.front().local = true;
    smf::ulcl::Session s;
    s.anchor = {0xabcd, kAnchor};
    s.ue = kUe;
    s.qfi = 9;
    s.flows = flows;
    s.granted_octets = {{7, 1000}};
    return s;
}

TEST(UplinkClassifier, TheFlowKeepsItsDnaisInTheSmContext) {
    const auto flows = smf::pcc::sdf_flows_from(decision(), 9).value();
    ASSERT_EQ(flows.size(), 1u);
    EXPECT_EQ(flows[0].dnais, (std::vector<std::string>{"site-1", "site-2"}));
    EXPECT_FALSE(flows[0].local);
    auto stored = flows;
    stored[0].local = true;
    const auto read = smf::pcc::flows_from_json(smf::pcc::to_json(stored));
    EXPECT_EQ(read[0].dnais, flows[0].dnais);
    EXPECT_EQ(smf::pcc::flows_at(read, true).size(), 1u);
    EXPECT_TRUE(smf::pcc::flows_at(read, false).empty());
    auto unknown = decision();
    unknown.traffContDecs.reset();
    EXPECT_FALSE(smf::pcc::sdf_flows_from(unknown, 9).has_value());
}

TEST(UplinkClassifier, TheUpfReadsTheWayToTheAnchorAndTheTunnelItHasToOffer) {
    const auto rules = smf::ulcl::establishment_rules(session());
    const auto n9 = upf::n9::request_from(rules, smf::pcc::kUplinkFarId);
    ASSERT_TRUE(n9.anchor.has_value());
    EXPECT_EQ(n9.anchor->teid, 0xabcdu);
    EXPECT_EQ(n9.anchor->ipv4, kAnchor);
    EXPECT_EQ(n9.anchor->far_id, smf::pcc::kUplinkFarId);
    EXPECT_EQ(n9.tunnel_pdr_id, smf::ulcl::kFromAnchorPdrId);
    // The first PDR is the session's own, towards the gNB.
    const auto ies = pfcp_core::decode_ies(rules).value();
    const auto pdrs = upf::sdf::find_all(ies, IeType::CreatePdr);
    ASSERT_EQ(pdrs.size(), 3u); // N3, N9 and the flow's uplink PDR
    const auto first = upf::sdf::parse_create_pdr(pdrs[0]->value).value();
    EXPECT_EQ(first.source_interface, pfcp_core::InterfaceValue::Access);
    EXPECT_FALSE(first.urr_id.has_value()) << "the anchor UPF counts this traffic";
}

TEST(UplinkClassifier, OnlyTheFlowLeavesHereAndItIsInTheSessionAmbr) {
    const auto s = session();
    auto rules = smf::ulcl::establishment_rules(s);
    smf::pcc::append_downlink_ies(rules, s.flows, kUe, s.granted_octets);
    const auto ies = pfcp_core::decode_ies(rules).value();
    upf::sdf::Classifier classifier;
    classifier.set_default_precedence(kTeid, 100);
    classifier.set_ue(kTeid, kUe);
    for (const auto* ie : upf::sdf::find_all(ies, IeType::CreatePdr)) {
        if (const auto rule = upf::sdf::rule_from(upf::sdf::parse_create_pdr(ie->value).value())) {
            classifier.add_rule(kTeid, *rule);
        }
    }
    for (const auto* ie : upf::sdf::find_all(ies, IeType::CreateQer)) {
        classifier.set_qer(kTeid, upf::sdf::parse_qer(ie->value).value());
    }
    for (const auto* ie : upf::sdf::find_all(ies, IeType::CreateUrr)) {
        classifier.add_urr(kTeid, upf::sdf::parse_urr_limits(ie->value).value());
    }
    const auto near = classifier.classify(kTeid, packet(kUe, {192, 0, 2, 5}), /*uplink=*/true);
    ASSERT_TRUE(near.has_value());
    EXPECT_NE(near->far_id, smf::pcc::kUplinkFarId) << "it would go to the anchor UPF";
    EXPECT_EQ(near->urr_id, s.flows.front().urr_id);
    EXPECT_FALSE(near->own_qer) << "a flow without GBR is part of the Session-AMBR";
    EXPECT_TRUE(classifier.classify(kTeid, packet({192, 0, 2, 5}, kUe), false).has_value());
    EXPECT_FALSE(classifier.classify(kTeid, packet(kUe, {198, 51, 100, 5}), true).has_value());
}

TEST(UplinkClassifier, N9TunnelsGoWithTheirSession) {
    upf::n9::Table table;
    table.set_anchor(kTeid, {0xabcd, kAnchor, 1});
    table.add_tunnel(0x12, kTeid);
    EXPECT_EQ(table.session_of(0x12), kTeid);
    EXPECT_FALSE(table.session_of(kTeid).has_value()) << "the gNB's tunnel is not one of N9";
    table.remove(kTeid);
    EXPECT_FALSE(table.session_of(0x12).has_value());
    EXPECT_FALSE(table.anchor(kTeid).has_value());
}

// TS 38.415 5.5.2: the frame to the anchor is UL PDU SESSION INFORMATION, the one from it DL.
TEST(UplinkClassifier, TheQfiGoesAlongOnN9) {
    const auto inner = packet(kUe, {198, 51, 100, 5});
    upf::uplink::Message msg;
    ASSERT_EQ(
        upf::uplink::parse(upf::downlink::encapsulate(0xabcd, 5, inner, /*uplink=*/true), msg),
        upf::uplink::Parse::Ok);
    EXPECT_EQ(msg.qfi, 5);
    EXPECT_FALSE(msg.dl_qfi.has_value());
    ASSERT_EQ(upf::uplink::parse(upf::downlink::encapsulate(0x12, 6, inner), msg),
              upf::uplink::Parse::Ok);
    EXPECT_EQ(msg.dl_qfi, 6);
    EXPECT_FALSE(msg.qfi.has_value());
}

// ADR-0922: a UPF that only passes a session on. Both tunnels exist before either end is known.
TEST(PassedOnSession, TheUpfReadsTheRulesAndWhereTheyGoLater) {
    const auto rules = smf::relay::establishment_rules();
    const auto n9 = upf::n9::request_from(rules, smf::pcc::kUplinkFarId);
    EXPECT_FALSE(n9.anchor.has_value());
    EXPECT_EQ(n9.tunnel_pdr_id, smf::ulcl::kFromAnchorPdrId);
    EXPECT_EQ(n9.relay_far_id, smf::relay::kToGnbFarId);
    const auto ies = pfcp_core::decode_ies(rules).value();
    EXPECT_TRUE(upf::sdf::find_all(ies, IeType::CreateQer).empty()) << "its QFI would be forced";
    EXPECT_TRUE(upf::sdf::find_all(ies, IeType::CreateUrr).empty()) << "the anchor counts";
    // A session of our own network with an uplink classifier stays what it was.
    EXPECT_FALSE(
        upf::n9::request_from(smf::ulcl::establishment_rules(session()), smf::pcc::kUplinkFarId)
            .relay_far_id.has_value());

    const auto tunnel_in = [](const Bytes& update) {
        const auto far = pfcp_core::decode_ies(update).value();
        const auto parts = pfcp_core::decode_ies(far.at(0).value).value();
        const auto* parameters = pfcp_core::find_ie(
            parts, static_cast<std::uint16_t>(IeType::UpdateForwardingParameters));
        return upf::n9::new_tunnel_from(parameters->value);
    };
    const auto up = tunnel_in(smf::relay::uplink_to({0xabcd, kAnchor}));
    ASSERT_TRUE(up.has_value());
    EXPECT_TRUE(up->to_anchor);
    EXPECT_EQ(up->teid, 0xabcdu);
    EXPECT_EQ(up->ipv4, kAnchor);
    const auto down = tunnel_in(smf::relay::downlink_to({0x77, {10, 0, 0, 9}}));
    ASSERT_TRUE(down.has_value());
    EXPECT_FALSE(down->to_anchor);
    EXPECT_EQ(down->teid, 0x77u);
}

TEST(PassedOnSession, OnlyItsOwnFarMovesTheAnchor) {
    upf::n9::Table table;
    EXPECT_FALSE(table.move_anchor(kTeid, {0xabcd, kAnchor, 1})) << "no such session";
    table.set_anchor(kTeid, {.far_id = 1});
    EXPECT_FALSE(table.anchor(kTeid)->known());
    EXPECT_FALSE(table.move_anchor(kTeid, {0xabcd, kAnchor, 2}));
    ASSERT_TRUE(table.move_anchor(kTeid, {0xabcd, kAnchor, 1}));
    EXPECT_TRUE(table.anchor(kTeid)->known());
}

// The home networks give addresses that ours, or another one, gives too.
TEST(PassedOnSession, TheTunnelDecidesNotTheAddress) {
    constexpr std::uint32_t kOther = 0x21;
    constexpr std::uint32_t kOwn = 0x31;
    upf::downlink::RuleTable rules;
    rules.set_relay(kTeid, 3, 2);
    rules.set_relay(kOther, 3, 2);
    rules.set_target(kOwn, kUe, 0x99, {10, 0, 0, 9});
    const auto down = packet({198, 51, 100, 5}, kUe);
    std::optional<upf::downlink::Forward> to;
    EXPECT_EQ(rules.route_from_anchor(kTeid, down, to), upf::downlink::Outcome::NoTarget);
    ASSERT_TRUE(rules.retarget(kTeid, 2, 0x77, {10, 0, 0, 9}, false));
    EXPECT_EQ(rules.route_from_anchor(kTeid, down, to), upf::downlink::Outcome::Discarded)
        << "the FAR still says so";
    ASSERT_TRUE(rules.set_action(kTeid, 2, upf::downlink::Action::Forward, false));
    ASSERT_EQ(rules.route_from_anchor(kTeid, down, to), upf::downlink::Outcome::Forwarded);
    EXPECT_EQ(to->gnb_teid, 0x77u);
    EXPECT_EQ(rules.route_from_anchor(kOther, down, to), upf::downlink::Outcome::NoTarget);
    ASSERT_EQ(rules.route(down, to), upf::downlink::Outcome::Forwarded);
    EXPECT_EQ(to->gnb_teid, 0x99u) << "from N6 only our own UE gets it";
    EXPECT_EQ(rules.route_from_anchor(kOwn, packet(kAnchor, {10, 45, 0, 8}), to),
              upf::downlink::Outcome::NoRule)
        << "a session with an address takes only packets for it";
    rules.remove(kTeid);
    EXPECT_EQ(rules.route(down, to), upf::downlink::Outcome::Forwarded);
}

// ADR-0923: a new I-SMF has the session, and no gNB has had a tunnel for it here.
TEST(PassedOnSession, APacketWaitsForTheFirstTunnelToAGnb) {
    upf::downlink::RuleTable rules;
    rules.set_relay(kTeid, 3, 2);
    rules.set_qfi(kTeid, 9);
    ASSERT_TRUE(rules.set_action(kTeid, 2, upf::downlink::Action::Buffer, true));
    const auto down = packet({198, 51, 100, 5}, kUe);
    std::optional<upf::downlink::Forward> to;
    ASSERT_EQ(rules.route_from_anchor(kTeid, down, to), upf::downlink::Outcome::Buffering);
    EXPECT_EQ(to->session_teid, kTeid);
    EXPECT_EQ(rules.buffer(kTeid, down, 0, /*anchor_qfi=*/6), 3) << "the SMF has to hear of it";
    Bytes out;
    upf::downlink::Forward released;
    EXPECT_FALSE(rules.next_released(out, released, 1));
    ASSERT_TRUE(rules.retarget(kTeid, 2, 0x77, {10, 0, 0, 9}, false));
    ASSERT_TRUE(rules.set_action(kTeid, 2, upf::downlink::Action::Forward, false));
    ASSERT_TRUE(rules.next_released(out, released, 1));
    EXPECT_EQ(released.gtpu, upf::downlink::encapsulate(0x77, 6, down));
}

// An idle UE: a packet from the anchor waits with those from N6 and keeps the QFI it came with.
TEST(UplinkClassifier, APacketFromTheAnchorWaitsForAnIdleUe) {
    upf::downlink::RuleTable rules;
    rules.set_qfi(kTeid, 9);
    rules.set_target(kTeid, kUe, 0x77, {10, 0, 0, 9});
    rules.set_rule_ids(kTeid, 2, 2);
    ASSERT_TRUE(rules.set_action(kTeid, 2, upf::downlink::Action::Buffer, true));
    const auto down = packet({198, 51, 100, 5}, kUe);
    EXPECT_EQ(rules.buffer(kTeid, down, 0, /*anchor_qfi=*/6), 2);
    EXPECT_FALSE(rules.buffer(kTeid, down, 0).has_value()); // one report for both
    ASSERT_TRUE(rules.set_action(kTeid, 2, upf::downlink::Action::Forward, false));
    Bytes out;
    upf::downlink::Forward to;
    ASSERT_TRUE(rules.next_released(out, to, 1));
    EXPECT_TRUE(to.from_anchor);
    EXPECT_EQ(to.gtpu, upf::downlink::encapsulate(0x77, 6, down));
    ASSERT_TRUE(rules.next_released(out, to, 1));
    EXPECT_FALSE(to.from_anchor);
    EXPECT_EQ(to.qfi, 9);
}

// ADR-0883, TS 29.244 5.2.1A.2: with a Traffic Endpoint the UPF makes the same session of the
// rules, and a flow that comes later names the endpoint.
TEST(UplinkClassifier, ATrafficEndpointMeansTheSameTunnelAndTakesAFlowLater) {
    auto s = session();
    const auto usual = smf::ulcl::establishment_rules(s);
    s.traffic_endpoint = true;
    const auto with_endpoint = smf::ulcl::establishment_rules(s);
    const auto expanded = upf::endpoint::expand(with_endpoint);
    ASSERT_TRUE(expanded.has_value());
    const auto pdrs_of = [](const Bytes& rules) {
        std::vector<upf::sdf::ParsedPdr> out;
        for (const auto* ie :
             upf::sdf::find_all(pfcp_core::decode_ies(rules).value(), IeType::CreatePdr)) {
            out.push_back(upf::sdf::parse_create_pdr(ie->value).value());
        }
        return out;
    };
    const auto want = pdrs_of(usual);
    const auto got = pdrs_of(expanded->ies);
    ASSERT_EQ(got.size(), want.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].pdr_id, want[i].pdr_id);
        EXPECT_EQ(got[i].f_teid_choose, want[i].f_teid_choose);
        ASSERT_EQ(got[i].ue_ip.has_value(), want[i].ue_ip.has_value());
        EXPECT_EQ(got[i].ue_ip->ipv4, want[i].ue_ip->ipv4);
        EXPECT_EQ(got[i].flow_descriptions, want[i].flow_descriptions);
    }
    // The two uplink PDRs share one tunnel; the one of N9 has its own.
    EXPECT_EQ(got[0].choose_id, got[2].choose_id);
    EXPECT_NE(got[0].choose_id, got[1].choose_id);
    EXPECT_EQ(expanded->pdrs.at(smf::pcc::kN3EndpointId),
              (std::set<std::uint16_t>{got[0].pdr_id, got[2].pdr_id}));

    const auto later = smf::pcc::uplink_pdr_at_endpoint(s.flows.front(), true);
    const auto pdr = upf::sdf::parse_create_pdr(later).value();
    EXPECT_EQ(pdr.traffic_endpoint, smf::pcc::kN3EndpointId);
    EXPECT_FALSE(pdr.f_teid_choose);
    EXPECT_EQ(pdr.far_id, smf::pcc::kLocalFarId);
}

// ADR-0890: the rule for a UE's Router Solicitations (ADR-0881) has the F-TEID of the endpoint, by
// their CHOOSE ID; the UE's address of the endpoint is not one of its own.
TEST(UplinkClassifier, AnEndpointAndARuleWithItsChooseIdHaveOneTunnel) {
    auto s = session();
    s.traffic_endpoint = true;
    s.smf = smf::ulcl::Tunnel{0x99, {10, 0, 0, 3}};
    const auto expanded = upf::endpoint::expand(smf::ulcl::establishment_rules(s));
    ASSERT_TRUE(expanded.has_value());
    std::map<std::uint16_t, upf::sdf::ParsedPdr> pdrs;
    for (const auto* ie :
         upf::sdf::find_all(pfcp_core::decode_ies(expanded->ies).value(), IeType::CreatePdr)) {
        const auto pdr = upf::sdf::parse_create_pdr(ie->value).value();
        pdrs[pdr.pdr_id] = pdr;
    }
    const auto& from_ue = pdrs.at(smf::n4u::kFromUePdrId);
    EXPECT_EQ(from_ue.choose_id, pdrs.at(1).choose_id);
    EXPECT_FALSE(from_ue.ue_ip.has_value());
}

TEST(UplinkClassifier, AnEndpointThatNobodyCreatesIsRefused) {
    auto s = session();
    s.traffic_endpoint = true;
    const auto ies = pfcp_core::decode_ies(smf::ulcl::establishment_rules(s)).value();
    Bytes without;
    for (const auto& ie : ies) {
        if (ie.type != static_cast<std::uint16_t>(IeType::CreateTrafficEndpoint)) {
            pfcp_core::encode_ie(without, ie.type, ie.value);
        }
    }
    EXPECT_FALSE(upf::endpoint::expand(without).has_value());
}

} // namespace
