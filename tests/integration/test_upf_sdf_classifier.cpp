// ADR-0745 (UPF part): SDF PDRs inside one session -- the IMS voice media PDR next to the
// session's default PDR. TS 29.244 V19.6.0 5.2.1 (highest precedence matching PDR), 8.2.3 (CHID),
// 8.2.5 (SDF Filter), 7.5.2.2/7.5.2.4/7.5.2.5 (Create PDR/URR/QER). Pure logic, no ports.

#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include "sdf_classifier.hpp"

#include <gtest/gtest.h>

namespace {

using pfcp_core::IeType;

constexpr std::uint32_t kTeid = 0x1001;
constexpr std::array<std::uint8_t, 4> kUe{10, 45, 0, 7};
constexpr std::array<std::uint8_t, 4> kServer{192, 0, 2, 10};
const char* const kVoiceFilter = "permit out 17 from any 5004 to assigned";

void put(std::vector<std::uint8_t>& out, IeType type, const std::vector<std::uint8_t>& v) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), v);
}

// The Create PDR shape the SMF sends for a voice flow (nfs/smf/src/pcc_flows.cpp).
std::vector<std::uint8_t> voice_pdr(std::uint16_t id, bool uplink) {
    std::vector<std::uint8_t> pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(uplink ? pfcp_core::InterfaceValue::Access
                                                  : pfcp_core::InterfaceValue::Core));
    if (uplink) {
        put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(1));
    }
    put(pdi, IeType::UeIpAddress, pfcp_core::encode_ue_ip_address_ipv4(kUe, !uplink));
    pfcp_core::SdfFilter f;
    f.flow_description = kVoiceFilter;
    put(pdi, IeType::SdfFilter, pfcp_core::encode_sdf_filter(f));
    if (uplink) {
        put(pdi, IeType::Qfi, pfcp_core::encode_qfi(1));
    }
    std::vector<std::uint8_t> pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(id));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(10));
    put(pdr, IeType::Pdi, pdi);
    put(pdr, IeType::FarId, pfcp_core::encode_far_id(uplink ? 1 : 2));
    put(pdr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    put(pdr, IeType::QerId, pfcp_core::encode_qer_id(10));
    return pdr;
}

// An IPv4/UDP packet (header checksums are not checked by the classifier).
std::vector<std::uint8_t> udp(const std::array<std::uint8_t, 4>& src,
                              std::uint16_t sport,
                              const std::array<std::uint8_t, 4>& dst,
                              std::uint16_t dport,
                              std::size_t payload) {
    std::vector<std::uint8_t> p(28 + payload, 0);
    p[0] = 0x45;
    p[2] = static_cast<std::uint8_t>(p.size() >> 8);
    p[3] = static_cast<std::uint8_t>(p.size() & 0xFF);
    p[8] = 64;
    p[9] = 17;
    std::copy(src.begin(), src.end(), p.begin() + 12);
    std::copy(dst.begin(), dst.end(), p.begin() + 16);
    p[20] = static_cast<std::uint8_t>(sport >> 8);
    p[21] = static_cast<std::uint8_t>(sport & 0xFF);
    p[22] = static_cast<std::uint8_t>(dport >> 8);
    p[23] = static_cast<std::uint8_t>(dport & 0xFF);
    return p;
}

void voice_session(upf::sdf::Classifier& c) {
    c.set_default_precedence(kTeid, 100);
    c.set_ue(kTeid, kUe);
    for (const bool uplink : {true, false}) {
        const auto parsed = upf::sdf::parse_create_pdr(voice_pdr(uplink ? 10 : 20, uplink));
        EXPECT_TRUE(parsed.has_value());
        const auto rule = upf::sdf::rule_from(*parsed);
        EXPECT_TRUE(rule.has_value());
        c.add_rule(kTeid, *rule);
    }
    upf::sdf::QerInfo qer;
    qer.qer_id = 10;
    qer.qfi = 1;
    qer.gate = pfcp_core::GateStatus{false, false};
    c.set_qer(kTeid, qer);
    c.add_urr(kTeid, upf::sdf::UrrLimits{10, 900, 1000});
}

} // namespace

// ADR-0964: a packet that comes while a flow is installed finds nothing or all of it. A rule
// without its URR let the packet through uncounted, and one without its QER went through a closed
// gate.
TEST(UpfSdf, APacketNeverFindsAFlowWithoutItsUrrAndGate) {
    upf::sdf::Classifier c;
    c.set_default_precedence(kTeid, 100);
    c.set_ue(kTeid, kUe);
    std::vector<upf::sdf::Rule> rules;
    for (const bool uplink : {true, false}) {
        const auto parsed = upf::sdf::parse_create_pdr(voice_pdr(uplink ? 10 : 20, uplink));
        ASSERT_TRUE(parsed.has_value());
        rules.push_back(upf::sdf::rule_from(*parsed).value());
    }
    upf::sdf::QerInfo closed;
    closed.qer_id = 10;
    closed.gate = pfcp_core::GateStatus{true, true};
    const auto packet = udp(kUe, 50000, kServer, 5004, 160);
    std::atomic<bool> stop{false};
    std::atomic<int> found{0};
    std::atomic<int> without_urr{0};
    std::atomic<int> gate_open{0};
    std::thread datapath([&] {
        while (!stop.load()) {
            if (const auto m = c.classify(kTeid, packet, /*uplink=*/true); m.has_value()) {
                ++found;
                without_urr += m->urr_id.has_value() ? 0 : 1;
                gate_open += m->gate_closed ? 0 : 1;
            }
        }
    });
    for (int i = 0; i < 2000 || found.load() == 0; ++i) {
        c.install(kTeid, {rules, {closed}, {upf::sdf::UrrLimits{10, 900, 1000}}});
        for (const auto& rule : rules) {
            c.remove_rule(kTeid, rule.pdr_id);
        }
        c.remove_urr(kTeid, 10);
        c.remove_qer(kTeid, 10);
    }
    stop = true;
    datapath.join();
    EXPECT_GT(found.load(), 0);
    EXPECT_EQ(without_urr.load(), 0);
    EXPECT_EQ(gate_open.load(), 0);
}

TEST(UpfSdf, ParsesTheVoicePdrTheSmfSends) {
    const auto pdr = upf::sdf::parse_create_pdr(voice_pdr(10, true));
    ASSERT_TRUE(pdr.has_value());
    EXPECT_EQ(pdr->pdr_id, 10);
    EXPECT_EQ(pdr->precedence, 10u);
    EXPECT_EQ(pdr->source_interface, pfcp_core::InterfaceValue::Access);
    EXPECT_TRUE(pdr->f_teid_choose);
    EXPECT_EQ(pdr->choose_id, std::optional<std::uint8_t>(1)); // 8.2.3 CHID
    ASSERT_EQ(pdr->flow_descriptions.size(), 1u);
    EXPECT_EQ(pdr->flow_descriptions[0], kVoiceFilter);
    EXPECT_EQ(pdr->qfi, std::optional<std::uint8_t>(1));
    EXPECT_EQ(pdr->far_id, std::optional<std::uint32_t>(1));
    EXPECT_EQ(pdr->urr_id, std::optional<std::uint32_t>(10));
    EXPECT_EQ(pdr->qer_id, std::optional<std::uint32_t>(10));
}

TEST(UpfSdf, TheDefaultPdrIsNotAnSdfRule) {
    std::vector<std::uint8_t> pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
    put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(1));
    std::vector<std::uint8_t> pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(1));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(100));
    put(pdr, IeType::Pdi, pdi);
    const auto parsed = upf::sdf::parse_create_pdr(pdr);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_FALSE(upf::sdf::rule_from(*parsed).has_value());
    // Mandatory Precedence missing (7.5.2.2-1): refused.
    std::vector<std::uint8_t> bad;
    put(bad, IeType::PdrId, pfcp_core::encode_pdr_id(1));
    put(bad, IeType::Pdi, pdi);
    EXPECT_FALSE(upf::sdf::parse_create_pdr(bad).has_value());
}

TEST(UpfSdf, VoiceMatchesBothWaysOtherTrafficFallsToTheDefaultPdr) {
    upf::sdf::Classifier c;
    voice_session(c);
    const auto ul = c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), /*uplink=*/true);
    ASSERT_TRUE(ul.has_value());
    EXPECT_EQ(ul->pdr_id, 10);
    EXPECT_EQ(ul->urr_id, std::optional<std::uint32_t>(10));
    const auto dl = c.classify(kTeid, udp(kServer, 5004, kUe, 50000, 160), /*uplink=*/false);
    ASSERT_TRUE(dl.has_value());
    EXPECT_EQ(dl->pdr_id, 20);
    EXPECT_EQ(dl->qfi, std::optional<std::uint8_t>(1)); // the QER's QFI for the DL container
    EXPECT_TRUE(ul->own_qer); // ADR-0846: so the Session-AMBR does not slow the voice down
    EXPECT_TRUE(dl->own_qer);
    // Web traffic, another remote port, and an uplink packet looked up as downlink: default PDR.
    EXPECT_FALSE(c.classify(kTeid, udp(kUe, 50000, kServer, 443, 100), true).has_value());
    EXPECT_FALSE(c.classify(kTeid, udp(kServer, 5005, kUe, 50000, 100), false).has_value());
    EXPECT_FALSE(c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), false).has_value());
    EXPECT_FALSE(c.classify(0x9999, udp(kUe, 50000, kServer, 5004, 160), true).has_value());
}

TEST(UpfSdf, AnSdfPdrBelowTheDefaultPrecedenceNeverMatches) {
    upf::sdf::Classifier c;
    c.set_default_precedence(kTeid, 5); // default PDR outranks the voice PDR (precedence 10)
    c.set_ue(kTeid, kUe);
    c.add_rule(kTeid, *upf::sdf::rule_from(*upf::sdf::parse_create_pdr(voice_pdr(10, true))));
    EXPECT_FALSE(c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), true).has_value());
}

TEST(UpfSdf, CountsPerUrrReportsThresholdThenQuotaOnce) {
    upf::sdf::Classifier c;
    voice_session(c);
    // 900 octets threshold, 1000 quota (voice_session).
    EXPECT_FALSE(c.admit(kTeid, 10, true, 500).crossing.has_value());
    const auto th = c.admit(kTeid, 10, false, 400).crossing;
    ASSERT_TRUE(th.has_value());
    EXPECT_EQ(th->urr_id, 10u);
    EXPECT_FALSE(th->quota_exhausted);
    EXPECT_EQ(th->volumes, (upf::usage::Volumes{900, 500, 400}));
    EXPECT_FALSE(c.admit(kTeid, 10, true, 50).crossing.has_value()); // threshold already reported
    const auto q = c.admit(kTeid, 10, true, 50).crossing;
    ASSERT_TRUE(q.has_value());
    EXPECT_TRUE(q->quota_exhausted);
    EXPECT_FALSE(c.admit(kTeid, 10, true, 50).forward) << "ADR-0891: beyond the quota";
    // A new grant re-arms both (Update URR, 7.5.4.4).
    EXPECT_TRUE(c.update_urr(kTeid, upf::sdf::UrrLimits{10, 2000, 3000}));
    EXPECT_FALSE(c.update_urr(kTeid, upf::sdf::UrrLimits{11, 1, 1}));
    EXPECT_FALSE(c.admit(kTeid, 99, true, 1).crossing.has_value()); // unknown URR
    const auto final_volumes = c.remove(kTeid);
    ASSERT_EQ(final_volumes.size(), 1u);
    EXPECT_EQ(final_volumes[0].first, 10u);
    EXPECT_EQ(final_volumes[0].second.total, 1000u);
    EXPECT_FALSE(c.has_rules(kTeid));
}

TEST(UpfSdf, UrrAndQerIesParse) {
    std::vector<std::uint8_t> urr;
    put(urr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    put(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
    put(urr, IeType::VolumeThreshold, pfcp_core::encode_volume_total(900));
    put(urr, IeType::VolumeQuota, pfcp_core::encode_volume_total(1000));
    const auto limits = upf::sdf::parse_urr_limits(urr);
    ASSERT_TRUE(limits.has_value());
    EXPECT_EQ(limits->urr_id, 10u);
    EXPECT_EQ(limits->volume_threshold, 900u);
    EXPECT_EQ(limits->volume_quota, 1000u);
    // TS 29.244 5.2.2.3.1: a quota of zero stops the packets. ADR-0891: the meters have 0 for none.
    std::vector<std::uint8_t> zero;
    put(zero, IeType::UrrId, pfcp_core::encode_urr_id(10));
    put(zero, IeType::VolumeQuota, pfcp_core::encode_volume_total(0));
    upf::sdf::Classifier c;
    c.add_urr(kTeid, *upf::sdf::parse_urr_limits(zero));
    EXPECT_FALSE(c.admit(kTeid, 10, true, 40).forward);
    std::vector<std::uint8_t> qer;
    put(qer, IeType::QerId, pfcp_core::encode_qer_id(10));
    put(qer, IeType::Qfi, pfcp_core::encode_qfi(1));
    const auto info = upf::sdf::parse_qer(qer);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->qer_id, 10u);
    EXPECT_EQ(info->qfi, std::optional<std::uint8_t>(1));
}

TEST(UpfSdf, FiveTupleReadsIpv4UdpAndRefusesTheRest) {
    const auto t = upf::sdf::five_tuple(udp(kUe, 50000, kServer, 5004, 0));
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->protocol, 17);
    EXPECT_EQ(t->src_port, 50000);
    EXPECT_EQ(t->dst_port, 5004);
    auto frag = udp(kUe, 50000, kServer, 5004, 8);
    frag[7] = 0x10; // fragment offset != 0: no ports
    EXPECT_EQ(upf::sdf::five_tuple(frag)->dst_port, 0);
    std::vector<std::uint8_t> v6(39, 0); // one octet short
    v6[0] = 0x60;
    EXPECT_FALSE(upf::sdf::five_tuple(v6).has_value());
    EXPECT_FALSE(upf::sdf::five_tuple(std::vector<std::uint8_t>(10, 0x45)).has_value());
}

// TS 29.244 8.2.7 Gate Status on the SDF PDR's QER: the SMF closes both gates of a flow charged
// online when the CHF granted no units (fail closed, SMF part of ADR-0745); the UPF must drop those
// packets in both directions and not count them. Update QER with the SDF QER ID reopens them.
TEST(UpfSdf, AClosedSdfQerGateDropsThatFlowBothWays) {
    std::vector<std::uint8_t> create_qer;
    put(create_qer, IeType::QerId, pfcp_core::encode_qer_id(10));
    put(create_qer,
        IeType::GateStatus,
        pfcp_core::encode_gate_status(pfcp_core::GateStatus{true, true}));
    put(create_qer, IeType::Qfi, pfcp_core::encode_qfi(1));
    const auto closed = upf::sdf::parse_qer(create_qer);
    ASSERT_TRUE(closed.has_value());
    ASSERT_TRUE(closed->gate.has_value());

    upf::sdf::Classifier c;
    voice_session(c);
    c.set_qer(kTeid, *closed);
    const auto ul = c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), /*uplink=*/true);
    const auto dl = c.classify(kTeid, udp(kServer, 5004, kUe, 50000, 160), /*uplink=*/false);
    ASSERT_TRUE(ul.has_value());
    ASSERT_TRUE(dl.has_value());
    EXPECT_TRUE(ul->gate_closed);
    EXPECT_TRUE(dl->gate_closed);
    // Other traffic of the session is not the voice QER's: it still falls to the default PDR.
    EXPECT_FALSE(c.classify(kTeid, udp(kUe, 50000, kServer, 443, 100), true).has_value());

    EXPECT_EQ(c.volumes(kTeid)[0].second.total, 0u); // nothing counted on the voice URR

    // Update QER (7.5.4.5) with the SDF QER ID: uplink reopened, downlink kept closed.
    std::vector<std::uint8_t> update_qer;
    put(update_qer, IeType::QerId, pfcp_core::encode_qer_id(10));
    put(update_qer,
        IeType::GateStatus,
        pfcp_core::encode_gate_status(pfcp_core::GateStatus{false, true}));
    const auto update = upf::sdf::parse_qer(update_qer);
    ASSERT_TRUE(update.has_value());
    EXPECT_TRUE(c.has_qer(kTeid, 10));
    EXPECT_TRUE(c.update_qer(kTeid, *update));
    EXPECT_FALSE(c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), true)->gate_closed);
    EXPECT_TRUE(c.classify(kTeid, udp(kServer, 5004, kUe, 50000, 160), false)->gate_closed);
    EXPECT_EQ(c.classify(kTeid, udp(kServer, 5004, kUe, 50000, 160), false)->qfi,
              std::optional<std::uint8_t>(1)); // QFI kept when the update has none
    upf::sdf::QerInfo unknown;
    unknown.qer_id = 99;
    EXPECT_FALSE(c.update_qer(kTeid, unknown));
    EXPECT_FALSE(c.has_qer(kTeid, 99));
}

TEST(UpfSdf, SinceLastReportTheSdfUrrReportsIntervalsAndTheDeletionTheRemainder) {
    // ADR-0803: the SDF URRs follow the same mode as the session URR (TS 29.244 5.2.2.3.1).
    upf::sdf::Classifier c;
    c.set_reporting_mode(upf::usage::ReportingMode::SinceLastReport);
    voice_session(c); // 900 threshold, 1000 quota
    const auto th = c.admit(kTeid, 10, true, 950).crossing;
    ASSERT_TRUE(th.has_value());
    EXPECT_FALSE(th->quota_exhausted);
    EXPECT_EQ(th->volumes.total, 950u);
    // 50 of the quota is left.
    const auto qu = c.admit(kTeid, 10, false, 50).crossing;
    ASSERT_TRUE(qu.has_value());
    EXPECT_TRUE(qu->quota_exhausted);
    EXPECT_EQ(qu->volumes.total, 50u);
    ASSERT_TRUE(c.update_urr(kTeid, upf::sdf::UrrLimits{10, 900, 1000}));
    EXPECT_FALSE(c.admit(kTeid, 10, true, 40).crossing.has_value());
    const auto final_volumes = c.remove(kTeid);
    ASSERT_EQ(final_volumes.size(), 1u);
    EXPECT_EQ(final_volumes[0].second.total, 40u); // since the last report
    EXPECT_EQ(th->volumes.total + qu->volumes.total + final_volumes[0].second.total, 1040u);
}

// ADR-0837: the call is over, its flow goes, the session stays.
TEST(UpfSdf, ARemovedFlowReportsItsUsageAndLeavesTheRestAlone) {
    upf::sdf::Classifier c;
    voice_session(c);
    const auto media = udp(kServer, 5004, kUe, 40000, 72); // 100 octets
    ASSERT_TRUE(c.classify(kTeid, media, false).has_value());
    c.admit(kTeid, 10, false, 100);
    c.admit(kTeid, 10, true, 60);
    auto second = *upf::sdf::rule_from(*upf::sdf::parse_create_pdr(voice_pdr(21, false)));
    second.precedence = 11;
    second.urr_id = 11;
    second.qer_id = 11;
    c.add_rule(kTeid, second);
    upf::sdf::QerInfo qer;
    qer.qer_id = 11;
    c.set_qer(kTeid, qer);
    c.add_urr(kTeid, upf::sdf::UrrLimits{11, 900, 1000});

    EXPECT_TRUE(c.remove_rule(kTeid, 10));
    EXPECT_TRUE(c.remove_rule(kTeid, 20));
    EXPECT_FALSE(c.remove_rule(kTeid, 20)) << "already gone";
    EXPECT_TRUE(c.remove_qer(kTeid, 10));
    EXPECT_FALSE(c.remove_qer(kTeid, 10));
    const auto usage = c.remove_urr(kTeid, 10);
    ASSERT_TRUE(usage.has_value());
    EXPECT_EQ(usage->total, 160U);
    EXPECT_EQ(usage->uplink, 60U);
    EXPECT_EQ(usage->downlink, 100U);
    EXPECT_FALSE(c.remove_urr(kTeid, 10).has_value());

    const auto match = c.classify(kTeid, media, false);
    ASSERT_TRUE(match.has_value()) << "the second flow stays";
    EXPECT_EQ(match->pdr_id, 21);
    EXPECT_TRUE(c.has_qer(kTeid, 11));
    EXPECT_TRUE(c.has_urr(kTeid, 11));
    EXPECT_FALSE(c.remove_rule(kTeid + 1, 21)) << "another session";

    // The next call may use the same IDs and starts counting at zero.
    c.add_urr(kTeid, upf::sdf::UrrLimits{10, 900, 1000});
    EXPECT_EQ(c.remove_urr(kTeid, 10)->total, 0U);
}

TEST(UpfSdf, TheRemoveIesOfAModificationTakeOneFlowAway) {
    upf::sdf::Classifier c;
    voice_session(c);
    c.admit(kTeid, 10, false, 250);
    const auto remove = [](std::vector<std::uint8_t>& out,
                           IeType type,
                           IeType id_type,
                           const std::vector<std::uint8_t>& id) {
        std::vector<std::uint8_t> inner;
        put(inner, id_type, id);
        put(out, type, inner);
    };
    std::vector<std::uint8_t> request;
    remove(request, IeType::RemovePdr, IeType::PdrId, pfcp_core::encode_pdr_id(10));
    remove(request, IeType::RemovePdr, IeType::PdrId, pfcp_core::encode_pdr_id(20));
    remove(request, IeType::RemoveUrr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    remove(request, IeType::RemoveQer, IeType::QerId, pfcp_core::encode_qer_id(10));
    const auto ies = *pfcp_core::decode_ies(request);
    auto removed = upf::sdf::remove_flow_rules(ies, kTeid, c);
    EXPECT_TRUE(removed.errors.empty());
    EXPECT_FALSE(removed.other_qer) << "the session's own QER stays";
    ASSERT_EQ(removed.usage.size(), 1U);
    EXPECT_EQ(removed.usage.front().first, 10U);
    EXPECT_EQ(removed.usage.front().second.total, 250U);
    EXPECT_FALSE(c.has_rules(kTeid));

    removed = upf::sdf::remove_flow_rules(ies, kTeid, c); // the same again
    EXPECT_EQ(removed.errors.size(), 3U);
    EXPECT_TRUE(removed.other_qer);
    EXPECT_TRUE(removed.usage.empty());
}

// ADR-0883: matched and sent, not counted yet, when the flow is removed.
TEST(UpfSdf, APacketUnderWayIsInTheFinalReportOfItsFlow) {
    upf::sdf::Classifier c;
    voice_session(c);
    std::vector<std::uint8_t> request;
    const auto put_remove = [&request](IeType type, IeType id_type, std::vector<std::uint8_t> id) {
        std::vector<std::uint8_t> inner;
        put(inner, id_type, id);
        put(request, type, inner);
    };
    put_remove(IeType::RemovePdr, IeType::PdrId, pfcp_core::encode_pdr_id(10));
    put_remove(IeType::RemoveUrr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    const auto ies = *pfcp_core::decode_ies(request);

    std::future<upf::sdf::RemovedFlowRules> removed;
    {
        const auto packet = c.packets().begin(upf::PacketsUnderWay::Path::Downlink);
        removed = std::async(std::launch::async,
                             [&] { return upf::sdf::remove_flow_rules(ies, kTeid, c); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        c.admit(kTeid, 10, false, 528);
    }
    const auto result = removed.get();
    ASSERT_EQ(result.usage.size(), 1U);
    EXPECT_EQ(result.usage.front().second.downlink, 528U);
}

TEST(UpfSdf, APathThatHangsDoesNotStopN4) {
    upf::PacketsUnderWay packets;
    EXPECT_TRUE(packets.wait()) << "nothing under way";
    const auto packet = packets.begin(upf::PacketsUnderWay::Path::Uplink);
    EXPECT_FALSE(packets.wait(std::chrono::milliseconds(5)));
}

// ---- ADR-0806: an SDF URR that measures duration (the per-minute voice rating group) ----

namespace {
std::uint64_t g_sdf_now_ms = 0;
std::uint64_t sdf_clock() {
    return g_sdf_now_ms;
}
} // namespace

// Create URR with Measurement Method DURAT|VOLUM, Time Threshold, Time Quota and Inactivity
// Detection Time and no volume limits (what smf::pcc::urr_body sends for a time grant).
TEST(UpfSdf, ATimeOnlyCreateUrrParses) {
    std::vector<std::uint8_t> urr;
    put(urr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    put(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method({true, true, false}));
    put(urr, IeType::TimeThreshold, pfcp_core::encode_seconds(54));
    put(urr, IeType::TimeQuota, pfcp_core::encode_seconds(60));
    put(urr, IeType::InactivityDetectionTime, pfcp_core::encode_seconds(2));
    const auto limits = upf::sdf::parse_urr_limits(urr);
    ASSERT_TRUE(limits.has_value());
    EXPECT_FALSE(limits->volume_present);
    EXPECT_EQ(limits->volume_quota, 0u);
    EXPECT_EQ(limits->measure_duration, std::optional<bool>(true));
    EXPECT_EQ(limits->time_threshold_s, std::optional<std::uint32_t>(54));
    EXPECT_EQ(limits->time_quota_s, std::optional<std::uint32_t>(60));
    EXPECT_EQ(limits->inactivity_detection_s, std::optional<std::uint32_t>(2));
    // A Time Quota that does not decode makes the IE malformed, not silently unlimited.
    std::vector<std::uint8_t> bad;
    put(bad, IeType::UrrId, pfcp_core::encode_urr_id(10));
    put(bad, IeType::TimeQuota, {0, 60});
    EXPECT_FALSE(upf::sdf::parse_urr_limits(bad).has_value());
}

// Voice media at one packet a second counts minutes on the SDF URR; the tick finds the time quota
// with no packet; an Update URR with a new Time Quota re-arms it; the Session Deletion Response
// gets the seconds.
TEST(UpfSdf, VoiceMediaDrawsDownATimeQuota) {
    upf::sdf::Classifier c;
    c.set_clock(&sdf_clock);
    g_sdf_now_ms = 0;
    voice_session(c);
    upf::sdf::UrrLimits time_urr{11, 0, 0};
    time_urr.volume_present = false;
    time_urr.measure_duration = true;
    time_urr.time_threshold_s = 54;
    time_urr.time_quota_s = 60;
    time_urr.inactivity_detection_s = 2;
    c.add_urr(kTeid, time_urr);
    std::optional<upf::sdf::Crossing> threshold;
    for (std::uint64_t t = 0; t <= 54000; t += 1000) {
        g_sdf_now_ms = t;
        if (auto x = c.admit(kTeid, 11, true, 160).crossing; x.has_value()) {
            threshold = x;
        }
    }
    ASSERT_TRUE(threshold.has_value());
    EXPECT_TRUE(threshold->time_threshold);
    EXPECT_EQ(threshold->duration_s, std::optional<std::uint32_t>(54));
    for (std::uint64_t t = 55000; t <= 59000; t += 1000) {
        g_sdf_now_ms = t;
        EXPECT_FALSE(c.admit(kTeid, 11, true, 160).crossing.has_value());
    }
    // No packet after 59 s; the 2 s Inactivity Detection Time carries the meter to 61 s.
    g_sdf_now_ms = 60500;
    const auto ticked = c.check_time();
    ASSERT_EQ(ticked.size(), 1u);
    EXPECT_EQ(ticked[0].first, kTeid);
    EXPECT_EQ(ticked[0].second.urr_id, 11u);
    EXPECT_TRUE(ticked[0].second.time_quota);
    EXPECT_EQ(ticked[0].second.duration_s, std::optional<std::uint32_t>(60));
    EXPECT_TRUE(c.check_time().empty()); // reported once
    upf::sdf::UrrLimits regrant{11, 0, 0};
    regrant.volume_present = false;
    regrant.time_threshold_s = 108;
    regrant.time_quota_s = 120;
    EXPECT_TRUE(c.update_urr(kTeid, regrant));
    g_sdf_now_ms = 100000;
    EXPECT_TRUE(c.check_time().empty()); // 61 s < 108 s
    const auto durations = c.final_durations(kTeid);
    ASSERT_EQ(durations.size(), 1u); // URR 10 is volume-only
    EXPECT_EQ(durations[0], (std::pair<std::uint32_t, std::uint32_t>{11, 61}));
}

// ADR-0806 with ADR-0837: a call whose flow goes before the session reports its seconds in the
// Session Modification Response, or the end of every call is never charged.
TEST(UpfSdf, ARemovedVoiceFlowReportsItsSeconds) {
    upf::sdf::Classifier c;
    c.set_clock(&sdf_clock);
    g_sdf_now_ms = 0;
    voice_session(c);
    upf::sdf::UrrLimits time_urr{11, 0, 0};
    time_urr.volume_present = false;
    time_urr.measure_duration = true;
    time_urr.time_threshold_s = 540;
    time_urr.time_quota_s = 600;
    time_urr.inactivity_detection_s = 2;
    c.add_urr(kTeid, time_urr);
    for (std::uint64_t t = 0; t <= 95000; t += 1000) {
        g_sdf_now_ms = t;
        c.admit(kTeid, 11, true, 160);
    }
    const auto remove = [](std::vector<std::uint8_t>& out,
                           IeType type,
                           IeType id_type,
                           const std::vector<std::uint8_t>& id) {
        std::vector<std::uint8_t> inner;
        put(inner, id_type, id);
        put(out, type, inner);
    };
    std::vector<std::uint8_t> request;
    remove(request, IeType::RemoveUrr, IeType::UrrId, pfcp_core::encode_urr_id(11));
    remove(request, IeType::RemoveUrr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    const auto removed = upf::sdf::remove_flow_rules(*pfcp_core::decode_ies(request), kTeid, c);
    EXPECT_TRUE(removed.errors.empty());
    ASSERT_EQ(removed.usage.size(), 2U);
    ASSERT_EQ(removed.durations.size(), 1U) << "URR 10 measures volume only";
    EXPECT_EQ(removed.durations[0].first, 11U);
    EXPECT_GE(removed.durations[0].second, 95U);
    EXPECT_LE(removed.durations[0].second, 97U) << "95 s of media, at most the 2 s IDT after";
    EXPECT_FALSE(c.final_duration(kTeid, 11).has_value()) << "gone with its URR";
}

// ADR-0879 (TS 23.501 5.7.1.8): each flow has the Maximum Bitrate of its own QER.
TEST(UpfSdf, AFlowIsHeldToTheMaximumBitrateOfItsQerAlsoAfterAnUpdate) {
    upf::sdf::Classifier c;
    voice_session(c);
    const auto with_mbr = [](std::uint64_t ul, std::uint64_t dl) {
        std::vector<std::uint8_t> qer;
        put(qer, IeType::QerId, pfcp_core::encode_qer_id(10));
        put(qer, IeType::Mbr, pfcp_core::encode_mbr({ul, dl}));
        return upf::sdf::parse_qer(qer).value();
    };
    // Octets of `kbps` offered in 1200-octet packets that pass in the ten seconds from `from_s`.
    const auto passed_kbps = [&](bool uplink, std::uint64_t kbps, std::uint64_t from_s) {
        std::uint64_t octets = 0;
        const std::uint64_t packets = kbps * 125 * 10 / 1200;
        for (std::uint64_t i = 0; i < packets; ++i) {
            const auto now = from_s * 1000000000ULL + i * 10000000000ULL / packets;
            octets += c.within_mbr(kTeid, 10, uplink, 1200, now) ? 1200 : 0;
        }
        return static_cast<double>(octets) / 1250.0;
    };
    EXPECT_NEAR(passed_kbps(true, 8000, 1), 8000, 10) << "the QER has no Maximum Bitrate";
    ASSERT_TRUE(c.update_qer(kTeid, with_mbr(2000, 1000)));
    EXPECT_NEAR(passed_kbps(true, 8000, 20), 2200, 30); // and the bucket of one second
    EXPECT_NEAR(passed_kbps(false, 8000, 20), 1100, 30);
    ASSERT_TRUE(c.update_qer(kTeid, with_mbr(500, 1000)));
    EXPECT_NEAR(passed_kbps(true, 8000, 40), 550, 30);
    const auto match = c.classify(kTeid, udp(kUe, 50000, kServer, 5004, 160), /*uplink=*/true);
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->qer_id, std::optional<std::uint32_t>(10));
    c.remove(kTeid);
    EXPECT_NEAR(passed_kbps(true, 8000, 60), 8000, 10) << "the limit outlived the session";
}

// ADR-0942: the counts for the NWDAF outlive the flow, so that the session's never goes down.
TEST(UpfSdf, TheVolumePerFlowOutlivesItsRuleAndUrr) {
    upf::sdf::Classifier c;
    voice_session(c);
    const auto packet = udp(kServer, 5004, kUe, 6000, 72); // 100 octets
    const auto match = c.classify(kTeid, packet, /*uplink=*/false);
    ASSERT_TRUE(match.has_value());
    c.count_flow(kTeid, *match, false, 100);
    c.count_flow(kTeid, *match, false, 100);
    c.count_flow(kTeid, *match, false, 100, /*add=*/false);
    const auto up = c.classify(kTeid, udp(kUe, 6000, kServer, 5004, 72), /*uplink=*/true);
    ASSERT_TRUE(up.has_value());
    c.count_flow(kTeid, *up, true, 50);
    EXPECT_TRUE(c.remove_rule(kTeid, 10) && c.remove_rule(kTeid, 20));
    EXPECT_TRUE(c.remove_urr(kTeid, 10).has_value());

    const upf::usage::Volumes both{150, 50, 100};
    EXPECT_EQ(c.own_urr_volumes(kTeid), both);
    const auto flows = c.flow_volumes(kTeid);
    ASSERT_EQ(flows.size(), 1u) << "uplink and downlink have the same description";
    EXPECT_EQ(flows[0].first, kVoiceFilter);
    EXPECT_EQ(flows[0].second, both);
    c.remove(kTeid);
    EXPECT_TRUE(c.flow_volumes(kTeid).empty());
}

TEST(UpfSdf, FlowsWithoutARuleMakeRoom) {
    upf::sdf::Classifier c;
    const auto add = [&](std::uint16_t pdr_id, std::size_t port) {
        const auto text = "permit out 17 from any " + std::to_string(port) + " to assigned";
        upf::sdf::Rule rule;
        rule.pdr_id = pdr_id;
        rule.uplink = false;
        rule.filters.push_back(*pfcp_core::parse_ip_filter_rule(text));
        rule.flow_descriptions.push_back(text);
        c.add_rule(kTeid, rule);
    };
    const auto counted = [&](std::size_t port) {
        const auto match =
            c.classify(kTeid, udp(kServer, static_cast<std::uint16_t>(port), kUe, 6000, 72), false);
        return match.has_value() && match->flow.has_value();
    };
    constexpr auto kMost = upf::sdf::Classifier::kMaxFlows;
    for (std::size_t i = 0; i < kMost; ++i) {
        add(static_cast<std::uint16_t>(i), 1000 + i);
    }
    add(5000, 5000);
    EXPECT_FALSE(counted(5000)) << "all in use";
    EXPECT_TRUE(c.remove_rule(kTeid, 7));
    add(5001, 5001);
    EXPECT_TRUE(counted(5001));
    EXPECT_EQ(c.flow_volumes(kTeid).size(), kMost);
}
