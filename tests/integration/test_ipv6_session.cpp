// ADR-0881: a PDU session with IPv6 (TS 23.501 5.8.2.2.3): the rules the SMF sends, read by the
// UPF's own code, and the Router Advertisements over N4-u.
#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <netinet/in.h>
#include <optional>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "downlink.hpp"
#include "downlink_rule.hpp"
#include "n4u.hpp"
#include "n9.hpp"
#include "neighbor_discovery.hpp"
#include "pfcp_core/gtpu.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

#include <gtest/gtest.h>

namespace {

using Bytes = std::vector<std::uint8_t>;
using Ipv4 = std::array<std::uint8_t, 4>;
using Ipv6 = std::array<std::uint8_t, 16>;
using pfcp_core::IeType;
using upf::downlink::Outcome;

constexpr std::uint32_t kTeid = 0x11;
constexpr std::uint32_t kGnbTeid = 0x99;
constexpr Ipv4 kGnb{10, 0, 0, 9};
constexpr Ipv4 kUe4{10, 45, 0, 7};
constexpr Ipv6 kPrefix{0x20, 0x01, 0x0d, 0xb8, 0, 0x45, 0, 1};

Ipv6 address(const char* text) {
    Ipv6 out{};
    EXPECT_EQ(inet_pton(AF_INET6, text, out.data()), 1) << text;
    return out;
}

const pfcp_core::UeAddresses kUe{kUe4, kPrefix};

Bytes ipv6(const char* from, const char* to, std::uint8_t next_header, const Bytes& payload) {
    Bytes p{0x60, 0, 0, 0, 0, static_cast<std::uint8_t>(payload.size()), next_header, 64};
    const auto src = address(from);
    const auto dst = address(to);
    p.insert(p.end(), src.begin(), src.end());
    p.insert(p.end(), dst.begin(), dst.end());
    p.insert(p.end(), payload.begin(), payload.end());
    return p;
}

const Bytes kUdp{0x13, 0x8c, 0xc3, 0x50, 0, 8, 0, 0}; // 5004 to 50000

// As a UE sends it: hop limit 255 and a correct checksum.
Bytes solicitation(std::uint8_t type, const char* from, const char* to, const Bytes& rest) {
    Bytes message{type, 0, 0, 0};
    message.insert(message.end(), rest.begin(), rest.end());
    auto p = ipv6(from, to, 58, message);
    p[7] = 255;
    std::uint32_t sum = static_cast<std::uint32_t>(message.size()) + 58;
    for (std::size_t i = 8; i < p.size(); i += 2) {
        sum += static_cast<std::uint32_t>((p[i] << 8) | p[i + 1]);
    }
    sum = (sum & 0xFFFF) + (sum >> 16);
    sum = ~((sum & 0xFFFF) + (sum >> 16)) & 0xFFFF;
    p[42] = static_cast<std::uint8_t>(sum >> 8);
    p[43] = static_cast<std::uint8_t>(sum & 0xFF);
    return p;
}

Bytes router_solicitation() {
    return solicitation(133, "fe80::1", "ff02::2", Bytes(4, 0));
}

Bytes neighbor_solicitation(const char* from, const Ipv6& target) {
    Bytes rest(4, 0);
    rest.insert(rest.end(), target.begin(), target.end());
    return solicitation(135, from, "ff02::1:ff00:1", rest);
}

} // namespace

TEST(Ipv6Session, BothAddressesLeadToTheSameSession) {
    upf::downlink::RuleTable rules;
    rules.set_target(kTeid, kUe, kGnbTeid, kGnb);
    std::optional<upf::downlink::Forward> to;
    Bytes v4(20, 0);
    v4[0] = 0x45;
    std::copy(kUe4.begin(), kUe4.end(), v4.begin() + 16);
    ASSERT_EQ(rules.route(v4, to), Outcome::Forwarded);
    EXPECT_EQ(to->session_teid, kTeid);
    // The UE chooses the second half of its address itself.
    for (const char* own : {"2001:db8:45:1::7", "2001:db8:45:1:abcd:1:2:3"}) {
        ASSERT_EQ(rules.route(ipv6("2001:db8::5", own, 17, kUdp), to), Outcome::Forwarded) << own;
        EXPECT_EQ(to->session_teid, kTeid);
    }
    EXPECT_EQ(rules.route(ipv6("2001:db8::5", "2001:db8:45:2::7", 17, kUdp), to), Outcome::NoRule);
    rules.remove(kTeid);
    EXPECT_EQ(rules.route(ipv6("2001:db8::5", "2001:db8:45:1::7", 17, kUdp), to), Outcome::NoRule);
}

TEST(Ipv6Session, AFlowIsRecognisedBehindExtensionHeaders) {
    upf::sdf::Classifier classifier;
    classifier.set_ue(kTeid, kUe);
    upf::sdf::Rule rule;
    rule.pdr_id = 10;
    rule.uplink = false;
    rule.filters = {*pfcp_core::parse_ip_filter_rule(
        "permit out 17 from 2001:db8:5::/48 5004 to assigned 50000")};
    classifier.add_rule(kTeid, rule);
    const auto matches = [&](std::uint8_t next_header, Bytes before) {
        before.insert(before.end(), kUdp.begin(), kUdp.end());
        return classifier
            .classify(kTeid, ipv6("2001:db8:5::1", "2001:db8:45:1::7", next_header, before), false)
            .has_value();
    };
    EXPECT_TRUE(matches(17, {}));
    EXPECT_TRUE(matches(0, {60, 0, 0, 0, 0, 0, 0, 0, 17, 0, 0, 0, 0, 0, 0, 0}));
    EXPECT_TRUE(matches(44, {17, 0, 0, 1, 0, 0, 0, 1})) << "the first fragment";
    EXPECT_FALSE(matches(44, {17, 0, 0, 9, 0, 0, 0, 1})) << "a later one has no ports";
    EXPECT_FALSE(matches(6, {}));
    const auto cut = ipv6("2001:db8:5::1", "2001:db8:45:1::7", 0, {60, 200});
    EXPECT_FALSE(classifier.classify(kTeid, cut, false).has_value());
    EXPECT_FALSE(
        classifier.classify(kTeid, ipv6("2001:db8:6::1", "2001:db8:45:1::7", 17, kUdp), false));
}

TEST(Ipv6Session, OnlyPacketsFromTheUesOwnAddressesArePartOfTheSession) {
    upf::sdf::Classifier classifier;
    EXPECT_TRUE(classifier.from_ue(kTeid, ipv6("2001:db8:9::1", "2001:db8::5", 17, kUdp)))
        << "a rule without addresses matches all";
    classifier.set_ue(kTeid, kUe);
    EXPECT_TRUE(classifier.from_ue(kTeid, ipv6("2001:db8:45:1::7", "2001:db8::5", 17, kUdp)));
    EXPECT_FALSE(classifier.from_ue(kTeid, ipv6("2001:db8:45:2::7", "2001:db8::5", 17, kUdp)));
    EXPECT_FALSE(classifier.from_ue(kTeid, ipv6("fe80::1", "ff02::16", 17, kUdp)));
}

TEST(Ipv6Session, TheUpfSendsTheUesSolicitationsToTheSmfAndNothingElse) {
    Bytes rules;
    smf::n4u::append_from_ue_rules(rules, {0x77, {10, 0, 0, 3}});
    const auto smf = upf::n9::smf_tunnel_from(rules);
    ASSERT_TRUE(smf.has_value());
    EXPECT_EQ(smf->teid, 0x77u);
    EXPECT_EQ(smf->ipv4, (Ipv4{10, 0, 0, 3}));
    const auto ies = pfcp_core::decode_ies(rules).value();
    const auto pdrs = upf::sdf::find_all(ies, IeType::CreatePdr);
    ASSERT_EQ(pdrs.size(), 1u);
    const auto pdr = upf::sdf::parse_create_pdr(pdrs[0]->value).value();
    EXPECT_FALSE(pdr.urr_id.has_value()) << "on nobody's bill";
    upf::sdf::Classifier classifier;
    classifier.set_default_precedence(kTeid, 100);
    classifier.set_ue(kTeid, kUe);
    classifier.add_rule(kTeid, upf::sdf::rule_from(pdr).value());
    const auto far_of = [&](const Bytes& p) {
        const auto match = classifier.classify(kTeid, p, /*uplink=*/true);
        return match.has_value() ? match->far_id : std::nullopt;
    };
    EXPECT_EQ(far_of(router_solicitation()), smf->far_id);
    EXPECT_EQ(far_of(neighbor_solicitation("fe80::1", smf::nd::kSmfLinkLocal)), smf->far_id);
    // The user's own ping, and other multicast.
    EXPECT_FALSE(far_of(ipv6("2001:db8:45:1::7", "2001:db8::5", 58, Bytes(8, 0))).has_value());
    EXPECT_FALSE(far_of(ipv6("fe80::1", "ff02::fb", 17, kUdp)).has_value());
}

TEST(Ipv6Session, WhatTheSmfSendsReachesAnIdleUeToo) {
    Bytes rule;
    smf::n4u::append_to_ue_rule(rule);
    const auto ies = pfcp_core::decode_ies(rule).value();
    const auto pdr = upf::sdf::parse_create_pdr(ies.at(0).value).value();
    EXPECT_EQ(pdr.source_interface, pfcp_core::InterfaceValue::CpFunction);
    EXPECT_TRUE(pdr.f_teid_choose);
    EXPECT_EQ(pdr.far_id, smf::kDlFarId);

    upf::downlink::RuleTable rules;
    rules.set_target(kTeid, kUe, kGnbTeid, kGnb);
    rules.set_rule_ids(kTeid, 2, smf::kDlFarId);
    const auto advertisement = smf::nd::router_advertisement({kPrefix, 1358, 64800});
    std::optional<upf::downlink::Forward> to;
    EXPECT_EQ(rules.route(advertisement, to), Outcome::NoRule) << "ff02::1 is nobody's address";
    ASSERT_EQ(rules.route_session(kTeid, advertisement, to), Outcome::Forwarded);
    EXPECT_EQ(to->gnb_teid, kGnbTeid);
    rules.set_action(kTeid, smf::kDlFarId, upf::downlink::Action::Buffer, /*notify=*/true);
    ASSERT_EQ(rules.route_session(kTeid, advertisement, to), Outcome::Buffering);
    EXPECT_EQ(rules.buffer(kTeid, advertisement, 0, std::nullopt, /*from_smf=*/true), 2);
    rules.set_action(kTeid, smf::kDlFarId, upf::downlink::Action::Forward, false);
    Bytes released;
    upf::downlink::Forward next;
    ASSERT_TRUE(rules.next_released(released, next, 1));
    EXPECT_EQ(released, advertisement);
    EXPECT_TRUE(next.from_smf) << "or the subscriber pays for it";
}

TEST(NeighborDiscovery, ARouterAdvertisementIsWhatRfc4861Describes) {
    const auto p = smf::nd::router_advertisement({kPrefix, 1358, 64800});
    ASSERT_EQ(p.size(), 40u + 16 + 32 + 8);
    EXPECT_EQ(p[6], 58);
    EXPECT_EQ(p[7], 255);
    EXPECT_TRUE(std::equal(p.begin() + 8, p.begin() + 24, smf::nd::kSmfLinkLocal.begin()));
    EXPECT_EQ(p[40], 134);
    EXPECT_EQ((p[46] << 8) | p[47], 64800);
    EXPECT_EQ((Bytes{p[56], p[57], p[58], p[59]}), (Bytes{3, 4, 64, 0x40})); // A, not L
    EXPECT_TRUE(std::equal(kPrefix.begin(), kPrefix.end(), p.begin() + 72));
    EXPECT_EQ((Bytes{p.end() - 8, p.end()}), (Bytes{5, 1, 0, 0, 0, 0, 0x05, 0x4e}));
    // The one's complement sum over pseudo-header and message, computed here on its own.
    std::uint32_t sum = 56 + 58;
    for (std::size_t i = 8; i < p.size(); i += 2) {
        sum += static_cast<std::uint32_t>((p[i] << 8) | p[i + 1]);
    }
    while (sum > 0xFFFF) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    EXPECT_EQ(sum, 0xFFFFu);
}

TEST(NeighborDiscovery, OnlyValidSolicitationsAreAnswered) {
    using smf::nd::Request;
    const auto rs = router_solicitation();
    ASSERT_TRUE(smf::nd::parse(rs).has_value());
    EXPECT_EQ(smf::nd::parse(rs)->request, Request::RouterSolicitation);
    const auto ns = neighbor_solicitation("fe80::1", smf::nd::kSmfLinkLocal);
    ASSERT_TRUE(smf::nd::parse(ns).has_value());
    EXPECT_EQ(smf::nd::parse(ns)->request, Request::NeighborSolicitation);
    EXPECT_FALSE(smf::nd::parse(neighbor_solicitation("fe80::1", address("fe80::7"))));
    for (const std::size_t octet : {std::size_t{7}, std::size_t{42}, std::size_t{41}}) {
        auto bad = rs; // hop limit, checksum, code
        bad[octet] ^= 0x01;
        EXPECT_FALSE(smf::nd::parse(bad).has_value()) << octet;
    }
    EXPECT_FALSE(smf::nd::parse(
                     solicitation(133, "fe80::1", "ff02::2", {0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0}))
                     .has_value())
        << "an option of length 0";
    for (std::size_t cut = 0; cut < rs.size(); ++cut) {
        EXPECT_FALSE(smf::nd::parse(std::span(rs).first(cut)).has_value()) << cut;
    }
    const auto answer = smf::nd::neighbor_advertisement(address("fe80::1"));
    EXPECT_EQ(answer[40], 136);
    EXPECT_EQ(answer[44], 0xC0); // router, solicited
    EXPECT_EQ(answer[39], 1);    // to fe80::1
    EXPECT_EQ(smf::nd::neighbor_advertisement({})[44], 0x80);
}

TEST(N4u, SettingsAreChecked) {
    using nlohmann::json;
    EXPECT_EQ(smf::n4u::parse_settings(json::object())->link_mtu, 1358u);
    EXPECT_FALSE(smf::n4u::parse_settings({{"n4u", {{"link_mtu", 1279}}}}));
    EXPECT_FALSE(smf::n4u::parse_settings({{"n4u", {{"advertisement_interval_seconds", 3}}}}));
    EXPECT_FALSE(smf::n4u::parse_settings({{"n4u", {{"advertisement_interval_seconds", 65536}}}}));
    EXPECT_FALSE(smf::n4u::parse_settings({{"n4u", {{"link_mtu", "big"}}}}));
}

namespace {

// The UPF's end of N4-u.
class FakeUpf {
public:
    explicit FakeUpf(const Ipv4& own) {
        sockaddr_in a = endpoint(own);
        EXPECT_EQ(bind(fd_, reinterpret_cast<const sockaddr*>(&a), sizeof(a)), 0);
    }
    ~FakeUpf() { close(fd_); }
    void send(const Ipv4& to, const Bytes& datagram) const {
        const sockaddr_in a = endpoint(to);
        sendto(fd_,
               datagram.data(),
               datagram.size(),
               0,
               reinterpret_cast<const sockaddr*>(&a),
               sizeof(a));
    }
    // The ICMPv6 type of the next packet for the UE, 0 when none comes.
    int next(std::uint32_t teid, int wait_ms) const {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, wait_ms) != 1) {
            return 0;
        }
        Bytes buffer(2000);
        buffer.resize(static_cast<std::size_t>(recv(fd_, buffer.data(), buffer.size(), 0)));
        pfcp_core::gtpu::Message m;
        EXPECT_EQ(pfcp_core::gtpu::parse(buffer, m), pfcp_core::gtpu::Parse::Ok);
        EXPECT_EQ(m.teid, teid);
        return buffer.at(m.payload_offset + 40);
    }

private:
    static sockaddr_in endpoint(const Ipv4& ip) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(2152);
        std::copy(ip.begin(), ip.end(), reinterpret_cast<std::uint8_t*>(&a.sin_addr.s_addr));
        return a;
    }
    int fd_ = socket(AF_INET, SOCK_DGRAM, 0);
};

} // namespace

TEST(N4u, TheUeGetsItsPrefixAndItsQuestionsAreAnswered) {
    constexpr Ipv4 kSmf{127, 0, 0, 91};
    constexpr Ipv4 kUpf{127, 0, 0, 92};
    constexpr int kRouterAdvertisement = 134;
    constexpr int kNeighborAdvertisement = 136;
    const FakeUpf upf(kUpf);
    smf::n4u::Settings settings;
    settings.bind_address = "127.0.0.91";
    settings.advertisement_interval_seconds = 4;
    smf::n4u::Endpoint smf(settings, kSmf);
    const auto own = smf.allocate();
    EXPECT_EQ(own.ipv4, kSmf);
    EXPECT_NE(smf.allocate().teid, own.teid);

    smf.start(own.teid, {{0x55, kUpf}, kPrefix});
    EXPECT_EQ(upf.next(0x55, 1000), kRouterAdvertisement);
    // The PDU Session Container of a real UPF comes with it.
    const auto ask = [&](const Bytes& packet) {
        upf.send(kSmf, upf::downlink::encapsulate(own.teid, 1, packet, /*uplink=*/true));
    };
    ask(neighbor_solicitation("fe80::1", smf::nd::kSmfLinkLocal));
    EXPECT_EQ(upf.next(0x55, 1000), kNeighborAdvertisement);
    // RFC 4861 6.2.6: not two within 3 s, but the UE does get its answer, and earlier than the
    // regular one after 4 s.
    const auto asked = std::chrono::steady_clock::now();
    ask(router_solicitation());
    EXPECT_EQ(upf.next(0x55, 1000), 0);
    EXPECT_EQ(upf.next(0x55, 5000), kRouterAdvertisement);
    EXPECT_LT(std::chrono::steady_clock::now() - asked, std::chrono::milliseconds(3600));
    EXPECT_EQ(upf.next(0x55, 5000), kRouterAdvertisement) << "the regular one";
    smf.stop(own.teid);
    ask(router_solicitation());
    EXPECT_EQ(upf.next(0x55, 4500), 0) << "the session is over";
}
