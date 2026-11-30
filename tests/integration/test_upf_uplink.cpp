// ADR-0647: the userspace N3 uplink's pure logic (nfs/upf/src/uplink.hpp) -- GTP-U header and
// extension-header parsing, the uplink PDR match on the TEID, the QER's UL gate, and the Echo
// Response -- without a socket, a TUN device or CAP_NET_ADMIN. Pure logic, no ports.

#include <cstdint>
#include <vector>

#include "downlink.hpp"
#include "uplink.hpp"

#include <gtest/gtest.h>

namespace {

using upf::uplink::Outcome;

constexpr std::uint32_t kTeid = 0x00000011;
const std::vector<std::uint8_t> kTpdu = {0x45, 0x00, 0x00, 0x14, 0xDE, 0xAD};

// A G-PDU as a gNB sends it (TS 29.281 V19.2.0 Figure 5.1-1, E = 1): the PDU Session Container
// (0x85, Figure 5.2.2.7-1, length 1) with UL PDU SESSION INFORMATION (TS 38.415 V19.1.0 Figure
// 5.5.2.2-1: PDU Type 1, QFI `qfi`), then the T-PDU.
std::vector<std::uint8_t> gnb_gpdu(std::uint32_t teid, std::uint8_t qfi) {
    const std::size_t length = 4 + 4 + kTpdu.size();
    std::vector<std::uint8_t> g = {0x34,
                                   0xFF,
                                   static_cast<std::uint8_t>(length >> 8),
                                   static_cast<std::uint8_t>(length & 0xFF),
                                   static_cast<std::uint8_t>(teid >> 24),
                                   static_cast<std::uint8_t>(teid >> 16),
                                   static_cast<std::uint8_t>(teid >> 8),
                                   static_cast<std::uint8_t>(teid),
                                   0x00,
                                   0x00,
                                   0x00,
                                   0x85,
                                   0x01,
                                   0x10, // PDU Type 1
                                   qfi,
                                   0x00};
    g.insert(g.end(), kTpdu.begin(), kTpdu.end());
    return g;
}

} // namespace

TEST(UpfUplink, ParsesAGnbGpduWithThePduSessionContainer) {
    upf::uplink::Message m;
    ASSERT_EQ(upf::uplink::parse(gnb_gpdu(kTeid, 9), m), upf::uplink::Parse::Ok);
    EXPECT_EQ(m.type, upf::uplink::kGpdu);
    EXPECT_EQ(m.teid, kTeid);
    EXPECT_EQ(m.qfi, std::optional<std::uint8_t>(9));
    EXPECT_FALSE(m.sequence.has_value()); // S = 0: not interpreted
    EXPECT_EQ(m.payload_offset, 16u);
    EXPECT_EQ(m.end, 16u + kTpdu.size());
}

TEST(UpfUplink, ParsesTheMinimalHeaderAndIgnoresOctetsAfterTheLength) {
    // E = S = PN = 0: the T-PDU follows the 8 mandatory octets. A trailing octet beyond Length is
    // not part of the GTP-U message.
    std::vector<std::uint8_t> g = {
        0x30, 0xFF, 0x00, static_cast<std::uint8_t>(kTpdu.size()), 0x00, 0x00, 0x00, 0x11};
    g.insert(g.end(), kTpdu.begin(), kTpdu.end());
    g.push_back(0xEE);
    upf::uplink::Message m;
    ASSERT_EQ(upf::uplink::parse(g, m), upf::uplink::Parse::Ok);
    EXPECT_EQ(m.payload_offset, 8u);
    EXPECT_EQ(m.end, 8u + kTpdu.size());
    // Our own downlink encapsulation parses back to the same TEID and payload.
    const auto dl = upf::downlink::encapsulate(0xA1B2C3D4, 5, kTpdu);
    ASSERT_EQ(upf::uplink::parse(dl, m), upf::uplink::Parse::Ok);
    EXPECT_EQ(m.teid, 0xA1B2C3D4u);
    EXPECT_FALSE(m.qfi.has_value()); // PDU Type 0 (DL) is not UL PDU SESSION INFORMATION
    EXPECT_EQ(std::vector<std::uint8_t>(dl.begin() + m.payload_offset, dl.begin() + m.end), kTpdu);
}

TEST(UpfUplink, SkipsAnUnknownExtensionHeaderNotRequiringComprehension) {
    // Figure 5.2.1-2: bit 8 = 0, comprehension not required -- read its Next Extension Header
    // Type and go on (0x40 is UDP Port, unknown to the UPF; length 1, then the container).
    auto g = gnb_gpdu(kTeid, 3);
    g[11] = 0x40;
    const std::vector<std::uint8_t> udp_port = {0x01, 0x12, 0x34, 0x85};
    g.insert(g.begin() + 12, udp_port.begin(), udp_port.end());
    g[3] = static_cast<std::uint8_t>(g[3] + 4);
    upf::uplink::Message m;
    ASSERT_EQ(upf::uplink::parse(g, m), upf::uplink::Parse::Ok);
    EXPECT_EQ(m.qfi, std::optional<std::uint8_t>(3));
    EXPECT_EQ(m.payload_offset, 20u);
}

TEST(UpfUplink, RejectsAnUnknownExtensionHeaderRequiringComprehension) {
    auto g = gnb_gpdu(kTeid, 3);
    g[11] = 0x84; // NR RAN Container: bits 8-7 = 10, required by the endpoint receiver
    upf::uplink::Message m;
    EXPECT_EQ(upf::uplink::parse(g, m), upf::uplink::Parse::ComprehensionRequired);
}

TEST(UpfUplink, RejectsMalformedHeaders) {
    upf::uplink::Message m;
    EXPECT_EQ(upf::uplink::parse(std::vector<std::uint8_t>(7, 0x30), m),
              upf::uplink::Parse::NotGtpU);
    auto v2 = gnb_gpdu(kTeid, 1);
    v2[0] = 0x54; // version 2
    EXPECT_EQ(upf::uplink::parse(v2, m), upf::uplink::Parse::NotGtpU);
    auto gtp_prime = gnb_gpdu(kTeid, 1);
    gtp_prime[0] = 0x24; // PT = 0
    EXPECT_EQ(upf::uplink::parse(gtp_prime, m), upf::uplink::Parse::NotGtpU);
    auto long_length = gnb_gpdu(kTeid, 1);
    long_length[3] = static_cast<std::uint8_t>(long_length[3] + 1);
    EXPECT_EQ(upf::uplink::parse(long_length, m), upf::uplink::Parse::Malformed);
    auto zero_ext = gnb_gpdu(kTeid, 1);
    zero_ext[12] = 0x00; // extension header length 0
    EXPECT_EQ(upf::uplink::parse(zero_ext, m), upf::uplink::Parse::Malformed);
    auto runaway_ext = gnb_gpdu(kTeid, 1);
    runaway_ext[12] = 0x7F; // longer than the message
    EXPECT_EQ(upf::uplink::parse(runaway_ext, m), upf::uplink::Parse::Malformed);
}

TEST(UpfUplink, AnEchoRequestGetsAnEchoResponseWithTheSequenceCopied) {
    // TS 29.281 7.2.1 (Echo Request, S = 1, TEID 0) and 7.2.2 / 8.2 (Recovery, restart counter
    // 0). This request carries no IE (Recovery Time Stamp is optional): just the header.
    const std::vector<std::uint8_t> req = {
        0x32, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0xBE, 0xEF, 0x00, 0x00};
    upf::uplink::SessionTable table;
    upf::uplink::Message m;
    ASSERT_EQ(table.route(req, m), Outcome::EchoRequest);
    ASSERT_TRUE(m.sequence.has_value());
    EXPECT_EQ(
        upf::uplink::echo_response(*m.sequence),
        (std::vector<std::uint8_t>{
            0x32, 0x02, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0xBE, 0xEF, 0x00, 0x00, 0x0E, 0x00}));
    // Without S = 1 there is no sequence to copy.
    auto no_s = req;
    no_s[0] = 0x30;
    no_s[3] = 0x00;
    no_s.resize(8);
    EXPECT_EQ(table.route(no_s, m), Outcome::Malformed);
}

TEST(UpfUplink, OnlyARegisteredTeidWithAnOpenGateIsForwarded) {
    upf::uplink::SessionTable table;
    upf::uplink::Message m;
    EXPECT_EQ(table.route(gnb_gpdu(kTeid, 1), m), Outcome::UnknownTeid);
    table.add(kTeid);
    EXPECT_EQ(table.route(gnb_gpdu(kTeid, 1), m), Outcome::Forwarded);
    EXPECT_EQ(table.route(gnb_gpdu(kTeid + 1, 1), m), Outcome::UnknownTeid);
    // TS 29.244 8.2.7: a closed UL gate stops the uplink; opening it resumes it.
    table.set_gate_closed(kTeid, true);
    EXPECT_EQ(table.route(gnb_gpdu(kTeid, 1), m), Outcome::GateClosed);
    table.set_gate_closed(kTeid, false);
    EXPECT_EQ(table.route(gnb_gpdu(kTeid, 1), m), Outcome::Forwarded);
    // Another message type on a known TEID (End Marker, 254) is not a G-PDU.
    auto end_marker = gnb_gpdu(kTeid, 1);
    end_marker[1] = 254;
    EXPECT_EQ(table.route(end_marker, m), Outcome::NotGpdu);
    // A G-PDU with nothing after the headers carries no T-PDU.
    auto empty = gnb_gpdu(kTeid, 1);
    empty.resize(16);
    empty[3] = 8;
    EXPECT_EQ(table.route(empty, m), Outcome::Empty);
    table.remove(kTeid);
    EXPECT_EQ(table.route(gnb_gpdu(kTeid, 1), m), Outcome::UnknownTeid);
    EXPECT_EQ(table.sessions(), 0u);
}

TEST(UpfUplink, AGateSetBeforeTheTeidIsRegisteredIsIgnored) {
    // Session Establishment registers the TEID before the QER (nfs/upf/src/main.cpp); a gate
    // for an unknown TEID does not create a session.
    upf::uplink::SessionTable table;
    table.set_gate_closed(kTeid, true);
    EXPECT_EQ(table.sessions(), 0u);
}
