// TS 29.244 V19.6.0 §8.2.5 SDF Filter, and the IPFilterRule (RFC 6733 §4.3) its Flow Description
// carries: the packet detection a voice media PDR needs (ADR-0745).

#include "pfcp_core/sdf_filter.hpp"

#include <gtest/gtest.h>

namespace {

using pfcp_core::PacketFiveTuple;

constexpr std::array<std::uint8_t, 4> kUe{10, 45, 0, 7};

PacketFiveTuple udp(std::array<std::uint8_t, 4> src,
                    std::uint16_t sport,
                    std::array<std::uint8_t, 4> dst,
                    std::uint16_t dport) {
    PacketFiveTuple p;
    p.src = src;
    p.dst = dst;
    p.protocol = 17;
    p.src_port = sport;
    p.dst_port = dport;
    return p;
}

} // namespace

TEST(PfcpSdfFilter, FlowDescriptionOnlyIsFlagsSpareThenLengthPrefixedText) {
    pfcp_core::SdfFilter f;
    f.flow_description = "permit out 17 from any to assigned";
    const auto v = pfcp_core::encode_sdf_filter(f);
    ASSERT_GE(v.size(), 4u);
    EXPECT_EQ(v[0], 0x01); // FD only
    EXPECT_EQ(v[1], 0x00); // spare octet 6
    EXPECT_EQ((v[2] << 8) | v[3], static_cast<int>(f.flow_description->size()));
    EXPECT_EQ(std::string(v.begin() + 4, v.end()), *f.flow_description);
}

TEST(PfcpSdfFilter, EveryOptionalFieldRoundTripsInFigureOrder) {
    pfcp_core::SdfFilter f;
    f.flow_description = "permit out 17 from 192.0.2.10 5004 to assigned 49152-65535";
    f.tos_traffic_class = std::array<std::uint8_t, 2>{0xB8, 0xFC};
    f.security_parameter_index = 0x01020304;
    f.flow_label = std::array<std::uint8_t, 3>{0x0A, 0xBC, 0xDE};
    f.sdf_filter_id = 7;
    const auto v = pfcp_core::encode_sdf_filter(f);
    EXPECT_EQ(v[0], 0x1F); // FD, TTC, SPI, FL, BID
    // flags + spare + (2 + FD) + TTC 2 + SPI 4 + FL 3 + ID 4
    EXPECT_EQ(v.size(), 2u + 2u + f.flow_description->size() + 2u + 4u + 3u + 4u);
    const auto d = pfcp_core::decode_sdf_filter(v);
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->flow_description, f.flow_description);
    EXPECT_EQ(d->tos_traffic_class, f.tos_traffic_class);
    EXPECT_EQ(d->security_parameter_index, f.security_parameter_index);
    EXPECT_EQ(d->flow_label, f.flow_label);
    EXPECT_EQ(d->sdf_filter_id, f.sdf_filter_id);
}

TEST(PfcpSdfFilter, TruncatedValuesAndSmmiiAreRefused) {
    pfcp_core::SdfFilter f;
    f.flow_description = "permit out ip from any to assigned";
    auto v = pfcp_core::encode_sdf_filter(f);
    v.pop_back();
    EXPECT_FALSE(pfcp_core::decode_sdf_filter(v).has_value());
    EXPECT_FALSE(pfcp_core::decode_sdf_filter({0x01}).has_value());
    EXPECT_FALSE(pfcp_core::decode_sdf_filter({0x20, 0x00, 0x01}).has_value()); // SMMII
}

TEST(PfcpIpFilterRule, ParsesProtocolAddressesMasksAndPortRanges) {
    const auto r =
        pfcp_core::parse_ip_filter_rule("permit out 17 from 192.0.2.0/24 5004,6000-6010 to "
                                        "assigned 49152-65535");
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->protocol, std::optional<std::uint8_t>(17));
    EXPECT_FALSE(r->source.assigned);
    EXPECT_EQ(r->source.prefix_bits, 24);
    ASSERT_EQ(r->source.ports.size(), 2u);
    EXPECT_EQ(r->source.ports[1], (std::pair<std::uint16_t, std::uint16_t>{6000, 6010}));
    EXPECT_TRUE(r->destination.assigned);
    ASSERT_EQ(r->destination.ports.size(), 1u);
    EXPECT_EQ(r->destination.ports[0], (std::pair<std::uint16_t, std::uint16_t>{49152, 65535}));
    const auto any = pfcp_core::parse_ip_filter_rule("permit out ip from any to assigned");
    ASSERT_TRUE(any.has_value());
    EXPECT_FALSE(any->protocol.has_value());
}

TEST(PfcpIpFilterRule, FormsOutsideTheSupportedSubsetAreRefusedNotGuessed) {
    for (const char* bad : {"deny out 17 from any to assigned",
                            "permit in 17 from any to assigned",
                            "permit out 17 from !192.0.2.1 to assigned",
                            "permit out 17 from 2001:db8::1 to 192.0.2.1",
                            "permit out 17 from 2001:db8::/129 to assigned",
                            "permit out 6 from any to assigned established",
                            "permit out 17 from any to assigned 70000",
                            "permit out 17 from any to assigned 10-5",
                            "permit out 17 from 192.0.2.1/33 to assigned",
                            "permit out 300 from any to assigned",
                            "permit out 17 any to assigned",
                            ""}) {
        EXPECT_FALSE(pfcp_core::parse_ip_filter_rule(bad).has_value()) << bad;
    }
}

TEST(PfcpIpFilterRule, AVoiceFilterMatchesRtpBothWaysAndNotOtherTraffic) {
    // Written as for downlink: remote media server port 5004 -> UE ports 49152-65535.
    const auto r = pfcp_core::parse_ip_filter_rule(
        "permit out 17 from 192.0.2.10 5004 to assigned 49152-65535");
    ASSERT_TRUE(r.has_value());
    const std::array<std::uint8_t, 4> server{192, 0, 2, 10};
    EXPECT_TRUE(pfcp_core::matches_downlink(*r, udp(server, 5004, kUe, 50000), kUe));
    EXPECT_TRUE(pfcp_core::matches_uplink(*r, udp(kUe, 50000, server, 5004), kUe));
    // Wrong UE port, wrong server, wrong protocol, another UE, and the uplink packet tested as
    // downlink: none match.
    EXPECT_FALSE(pfcp_core::matches_downlink(*r, udp(server, 5004, kUe, 443), kUe));
    EXPECT_FALSE(pfcp_core::matches_uplink(*r, udp(kUe, 50000, {192, 0, 2, 11}, 5004), kUe));
    auto tcp = udp(kUe, 50000, server, 5004);
    tcp.protocol = 6;
    EXPECT_FALSE(pfcp_core::matches_uplink(*r, tcp, kUe));
    EXPECT_FALSE(pfcp_core::matches_uplink(*r, udp({10, 45, 0, 8}, 50000, server, 5004), kUe));
    EXPECT_FALSE(pfcp_core::matches_downlink(*r, udp(kUe, 50000, server, 5004), kUe));
}

TEST(PfcpIpFilterRule, PrefixMaskAndAnyMatchAsTheyShould) {
    const auto r = pfcp_core::parse_ip_filter_rule("permit out 17 from 192.0.2.0/24 to assigned");
    ASSERT_TRUE(r.has_value());
    EXPECT_TRUE(pfcp_core::matches_uplink(*r, udp(kUe, 1, {192, 0, 2, 200}, 9), kUe));
    EXPECT_FALSE(pfcp_core::matches_uplink(*r, udp(kUe, 1, {192, 0, 3, 1}, 9), kUe));
    const auto any = pfcp_core::parse_ip_filter_rule("permit out ip from any to assigned");
    ASSERT_TRUE(any.has_value());
    auto icmp = udp(kUe, 0, {8, 8, 8, 8}, 0);
    icmp.protocol = 1;
    EXPECT_TRUE(pfcp_core::matches_uplink(*any, icmp, kUe));
}

TEST(PfcpIpFilterRule, Ipv6AddressesAndPrefixesMatchOnlyIpv6) {
    const auto v6 = [](std::uint8_t subnet, std::uint8_t host) {
        std::array<std::uint8_t, 16> a{0x20, 0x01, 0x0d, 0xb8, 0, subnet};
        a[15] = host;
        return a;
    };
    const pfcp_core::UeAddresses ue{kUe, v6(0x45, 0)};
    const auto r =
        pfcp_core::parse_ip_filter_rule("permit out 6 from 2001:db8:5::/47 443 to assigned");
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->source.prefix_bits, 47);
    PacketFiveTuple p;
    p.protocol = 6;
    p.src_port = 443;
    p.dst = v6(0x45, 9); // any address in the UE's /64
    for (const auto& [subnet, matches] : {std::pair{5, true}, {4, true}, {6, false}}) {
        p.src = v6(static_cast<std::uint8_t>(subnet), 1);
        EXPECT_EQ(pfcp_core::matches_downlink(*r, p, ue), matches) << subnet;
    }
    p.src = v6(5, 1);
    p.dst = v6(0x46, 9);
    EXPECT_FALSE(pfcp_core::matches_downlink(*r, p, ue)) << "another UE";
    // "assigned" is either address, 0.0.0.0/0 is IPv4 only and "any" is both.
    const auto any = pfcp_core::parse_ip_filter_rule("permit out ip from any to assigned");
    p.dst = v6(0x45, 9);
    EXPECT_TRUE(pfcp_core::matches_downlink(*any, p, ue));
    EXPECT_TRUE(pfcp_core::matches_downlink(*any, udp({8, 8, 8, 8}, 1, kUe, 2), ue));
    const auto all4 = pfcp_core::parse_ip_filter_rule("permit out ip from 0.0.0.0/0 to assigned");
    EXPECT_FALSE(pfcp_core::matches_downlink(*all4, p, ue));
    EXPECT_TRUE(pfcp_core::matches_downlink(*all4, udp({8, 8, 8, 8}, 1, kUe, 2), ue));
}
