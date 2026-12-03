// ADR-0654: the UPF's TS 28.552 V19.9.0 N3/N6 counting rules (nfs/upf/src/measurements.hpp), with
// the uplink's real route() outcomes: which datagrams are GTP data PDUs (5.4.1.1 a) "accepted and
// processed by the GTP-U protocol entity") and the octets counted for them (the GTP-U message,
// header to the end of the T-PDU).

#include <cstdint>
#include <vector>

#include "measurements.hpp"
#include "uplink.hpp"

#include <gtest/gtest.h>

namespace {

using upf::uplink::Outcome;

constexpr std::uint32_t kTeid = 0x00000021;
const std::vector<std::uint8_t> kTpdu = {0x45, 0x00, 0x00, 0x14, 0xDE, 0xAD};

// A minimal G-PDU (TS 29.281 Figure 5.1-1, E = S = PN = 0) and one trailing octet past its Length.
std::vector<std::uint8_t> gpdu(std::uint32_t teid, const std::vector<std::uint8_t>& tpdu) {
    std::vector<std::uint8_t> g = {0x30,
                                   0xFF,
                                   0x00,
                                   static_cast<std::uint8_t>(tpdu.size()),
                                   static_cast<std::uint8_t>(teid >> 24),
                                   static_cast<std::uint8_t>(teid >> 16),
                                   static_cast<std::uint8_t>(teid >> 8),
                                   static_cast<std::uint8_t>(teid)};
    g.insert(g.end(), tpdu.begin(), tpdu.end());
    g.push_back(0xEE);
    return g;
}

} // namespace

TEST(UpfMeasurements, AcceptedGpdusCountAsN3DataPdusWhateverTheForwardingDecision) {
    upf::uplink::SessionTable table;
    upf::uplink::Message msg;
    upf::meas::Counters counters;

    EXPECT_EQ(table.route(gpdu(kTeid, kTpdu), msg), Outcome::UnknownTeid);
    EXPECT_TRUE(upf::meas::counts_as_n3_data_pdu(Outcome::UnknownTeid));
    table.add(kTeid);
    EXPECT_EQ(table.route(gpdu(kTeid, kTpdu), msg), Outcome::Forwarded);
    ASSERT_TRUE(upf::meas::counts_as_n3_data_pdu(Outcome::Forwarded));
    counters.n3_received(msg.end);
    table.set_gate_closed(kTeid, true);
    EXPECT_EQ(table.route(gpdu(kTeid, kTpdu), msg), Outcome::GateClosed);
    EXPECT_TRUE(upf::meas::counts_as_n3_data_pdu(Outcome::GateClosed));
    EXPECT_TRUE(upf::meas::counts_as_n3_data_pdu(Outcome::Empty));

    const auto s = counters.snapshot();
    EXPECT_EQ(s.n3_in_pkts, 1u);
    EXPECT_EQ(s.n3_in_octets, 8u + kTpdu.size())
        << "the octet past the GTP-U Length is not counted";
}

TEST(UpfMeasurements, SignallingAndUndecodableDatagramsAreNotDataPdus) {
    for (const auto o : {Outcome::EchoRequest,
                         Outcome::NotGtpU,
                         Outcome::Malformed,
                         Outcome::ComprehensionRequired,
                         Outcome::NotGpdu}) {
        EXPECT_FALSE(upf::meas::counts_as_n3_data_pdu(o)) << static_cast<int>(o);
    }
}

TEST(UpfMeasurements, EachDirectionAccumulatesItsOwnCounters) {
    upf::meas::Counters c;
    c.n3_sent(30);
    c.n3_sent(40);
    c.n6_received(20);
    c.n6_sent(12);
    c.n6_sent(13);
    const auto s = c.snapshot();
    EXPECT_EQ(s.n3_in_pkts, 0u);
    EXPECT_EQ(s.n3_out_pkts, 2u);
    EXPECT_EQ(s.n3_out_octets, 70u);
    EXPECT_EQ(s.n6_in_octets, 20u);
    EXPECT_EQ(s.n6_out_octets, 25u);
}
