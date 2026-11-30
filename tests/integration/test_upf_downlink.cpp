// ADR-0645 (v0.3.0 item 1, UPF part): the userspace downlink's pure logic
// (nfs/upf/src/downlink.hpp)
// -- PDR match on the destination UE IP, the QER's DL gate, and the G-PDU built for the gNB --
// without a TUN device, a socket or CAP_NET_ADMIN. Pure logic, no ports.

#include <cstdint>
#include <optional>
#include <vector>

#include "downlink.hpp"

#include <gtest/gtest.h>

namespace {

using upf::downlink::Ipv4;
using upf::downlink::Outcome;

// A minimal IPv4 packet (RFC 791 3.1): 20-octet header, then `payload` octets of 0xAB.
std::vector<std::uint8_t> ipv4_packet(Ipv4 dst, std::size_t payload = 4) {
    std::vector<std::uint8_t> p(20 + payload, 0xAB);
    p[0] = 0x45; // version 4, IHL 5
    p[12] = 8;
    p[13] = 8;
    p[14] = 8;
    p[15] = 8; // source 8.8.8.8
    p[16] = dst[0];
    p[17] = dst[1];
    p[18] = dst[2];
    p[19] = dst[3];
    return p;
}

constexpr Ipv4 kUe{10, 45, 0, 2};
constexpr Ipv4 kGnb{192, 168, 70, 20};
constexpr std::uint32_t kSessionTeid = 0x11;
constexpr std::uint32_t kGnbTeid = 0xA1B2C3D4;

} // namespace

TEST(UpfDownlink, GpduCarriesThePduSessionContainerWithTheQfi) {
    const std::vector<std::uint8_t> tpdu = {0x45, 0x00, 0x00, 0x14};
    const auto g = upf::downlink::encapsulate(kGnbTeid, 9, tpdu);
    ASSERT_EQ(g.size(), 16u + tpdu.size());
    // TS 29.281 V19.2.0 Figure 5.1-1: version 1, PT 1, E 1, S 0, PN 0; G-PDU (Table 6.1-1).
    EXPECT_EQ(g[0], 0x34);
    EXPECT_EQ(g[1], 0xFF);
    // Length: everything after octet 8 = 4 optional-field octets + 4 container octets + T-PDU.
    EXPECT_EQ(g[2], 0x00);
    EXPECT_EQ(g[3], 12);
    EXPECT_EQ(g[4], 0xA1);
    EXPECT_EQ(g[5], 0xB2);
    EXPECT_EQ(g[6], 0xC3);
    EXPECT_EQ(g[7], 0xD4);
    EXPECT_EQ(g[8], 0x00); // Sequence Number, not interpreted
    EXPECT_EQ(g[9], 0x00);
    EXPECT_EQ(g[10], 0x00); // N-PDU Number, not interpreted
    EXPECT_EQ(g[11], 0x85); // Next Extension Header Type: PDU Session Container (Figure 5.2.1-3)
    // Figure 5.2.2.7-1: length 1 (x4 octets); TS 38.415 V19.1.0 Figure 5.5.2.1-1: PDU Type 0 and
    // no QMP/SNP/MSNP; PPP 0, RQI 0, QFI 9; then no further extension header.
    EXPECT_EQ(g[12], 0x01);
    EXPECT_EQ(g[13], 0x00);
    EXPECT_EQ(g[14], 0x09);
    EXPECT_EQ(g[15], 0x00);
    EXPECT_EQ(std::vector<std::uint8_t>(g.begin() + 16, g.end()), tpdu);
}

TEST(UpfDownlink, QfiIsSixBits) {
    const auto g = upf::downlink::encapsulate(1, 0xFF, {});
    EXPECT_EQ(g[14], 0x3F);
}

TEST(UpfDownlink, OnlyACompleteIpv4HeaderHasADestination) {
    EXPECT_EQ(upf::downlink::ipv4_destination(ipv4_packet(kUe)), std::optional<Ipv4>(kUe));
    auto v6 = ipv4_packet(kUe);
    v6[0] = 0x60;
    EXPECT_FALSE(upf::downlink::ipv4_destination(v6).has_value());
    EXPECT_FALSE(upf::downlink::ipv4_destination(std::vector<std::uint8_t>(19, 0x45)).has_value());
    auto bad_ihl = ipv4_packet(kUe);
    bad_ihl[0] = 0x44;
    EXPECT_FALSE(upf::downlink::ipv4_destination(bad_ihl).has_value());
}

TEST(UpfDownlink, PacketForTheUeIpGoesToTheGnbTunnelWithTheSessionQfi) {
    upf::downlink::RuleTable rules;
    rules.set_qfi(kSessionTeid, 9);
    rules.set_target(kSessionTeid, kUe, kGnbTeid, kGnb);
    const auto pkt = ipv4_packet(kUe);
    std::optional<upf::downlink::Forward> fwd;
    ASSERT_EQ(rules.route(pkt, fwd), Outcome::Forwarded);
    ASSERT_TRUE(fwd.has_value());
    EXPECT_EQ(fwd->gnb_ipv4, kGnb);
    EXPECT_EQ(fwd->gtpu, upf::downlink::encapsulate(kGnbTeid, 9, pkt));
    EXPECT_EQ(fwd->session_teid, kSessionTeid); // the URR that counts it (ADR-0646)
}

TEST(UpfDownlink, NothingIsSentWithoutAMatchingRuleOrWithTheGateClosed) {
    upf::downlink::RuleTable rules;
    std::optional<upf::downlink::Forward> fwd;
    EXPECT_EQ(rules.route(std::vector<std::uint8_t>{0x60, 0, 0, 0}, fwd), Outcome::NotIpv4);
    EXPECT_EQ(rules.route(ipv4_packet(kUe), fwd), Outcome::NoRule);
    rules.set_target(kSessionTeid, kUe, kGnbTeid, kGnb);
    EXPECT_EQ(rules.route(ipv4_packet(Ipv4{10, 45, 0, 3}), fwd), Outcome::NoRule);
    // TS 29.244 8.2.7: a closed DL gate stops the downlink; opening it again resumes it.
    rules.set_gate_closed(kSessionTeid, true);
    EXPECT_EQ(rules.route(ipv4_packet(kUe), fwd), Outcome::GateClosed);
    EXPECT_FALSE(fwd.has_value());
    rules.set_gate_closed(kSessionTeid, false);
    EXPECT_EQ(rules.route(ipv4_packet(kUe), fwd), Outcome::Forwarded);
}

TEST(UpfDownlink, ANewTargetReplacesTheOldOneAndDeletionForgetsTheSession) {
    upf::downlink::RuleTable rules;
    rules.set_target(kSessionTeid, kUe, kGnbTeid, kGnb);
    // Path switch (ADR-0259): the same session now points at another gNB and UE address.
    constexpr Ipv4 kOtherUe{10, 45, 0, 9};
    constexpr Ipv4 kOtherGnb{192, 168, 70, 21};
    rules.set_target(kSessionTeid, kOtherUe, 0x77, kOtherGnb);
    std::optional<upf::downlink::Forward> fwd;
    EXPECT_EQ(rules.route(ipv4_packet(kUe), fwd), Outcome::NoRule);
    ASSERT_EQ(rules.route(ipv4_packet(kOtherUe), fwd), Outcome::Forwarded);
    EXPECT_EQ(fwd->gnb_ipv4, kOtherGnb);
    EXPECT_EQ(fwd->gtpu[7], 0x77);
    EXPECT_EQ(rules.sessions(), 1u);
    rules.remove(kSessionTeid);
    EXPECT_EQ(rules.route(ipv4_packet(kOtherUe), fwd), Outcome::NoRule);
    EXPECT_EQ(rules.sessions(), 0u);
}
