// ADR-1096: the broadcast session messages of NGAP and the transfers in them (TS 38.413 V19.4.0
// 9.2.16, 9.3.5). The octets were made by an independent encoder (pycrate 0.8.1, Aligned PER) on
// 2027-01-02.

#include <cstdint>
#include <ngap_core/broadcast.hpp>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace ngap::broadcast;

Bytes octets(const std::string& hex) {
    Bytes out;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

const Plmn kPlmn{"999", "70"};
const Bytes kStation{127, 0, 0, 20};

const Wanted kTelevision{.flows = {{.id = 1,
                                    .five_qi = 4,
                                    .priority = 9,
                                    .most = 12'000'000,
                                    .guaranteed = 5'000'000,
                                    .window_ms = 2000}}};
constexpr const char* kTelevisionOctets =
    "0000010129001600028080040007d0204040b71b000000204c4b400000";

TEST(NgapBroadcast, TheTransferOfTheMbSmfIsThatOfAnotherEncoder) {
    const Wanted all{
        .flows = {{.id = 1,
                   .five_qi = 2,
                   .priority = 8,
                   .may_preempt = true,
                   .preemptable = false,
                   .most = 384'000,
                   .guaranteed = 128'000},
                  {.id = 2, .five_qi = 9, .priority = 12}},
        .multicast = {{.group = {232, 1, 1, 1}, .source = {127, 0, 0, 8}, .teid = 258}},
        .frequency_areas = {1, 0xABCDEF}};
    const auto hex = octets(
        "0000030160001000f8e80101010f807f000008000001020129001904028000021d004005dc0000002001f4"
        "000000010000092c400165400704000001abcdef");
    EXPECT_EQ(encode(kTelevision), octets(kTelevisionOctets));
    EXPECT_EQ(read_wanted(octets(kTelevisionOctets)), kTelevision);
    EXPECT_EQ(encode(all), hex);
    EXPECT_EQ(read_wanted(hex), all);
}

TEST(NgapBroadcast, TheTunnelsOfABaseStation) {
    const std::vector<Tunnel> one{{.address = kStation, .teid = 7}};
    const std::vector<Tunnel> two{{.session = 1, .address = kStation, .teid = 7},
                                  {.session = 300, .address = kStation, .teid = 8}};
    EXPECT_EQ(encode_tunnels(one), octets("400f807f00001400000007"));
    EXPECT_EQ(read_tunnels(octets("400f807f00001400000007")), one);
    const auto by_area = octets("480140000101f07f0000140000000740012c01f07f00001400000008");
    EXPECT_EQ(encode_tunnels(two), by_area);
    EXPECT_EQ(read_tunnels(by_area), two);
    EXPECT_EQ(encode_tunnels({}), octets("00"));
    EXPECT_EQ(read_tunnels(octets("00")), std::vector<Tunnel>{}) << "it takes the multicast";
}

TEST(NgapBroadcast, TheMessagesAreThoseOfAnotherEncoder) {
    const SessionId session{.plmn = kPlmn, .service = 42};
    const SessionId in_private{.plmn = kPlmn, .service = 42, .nid = 0x123456789AB};
    const Slice slice{.sst = 1, .sd = 1};
    const auto transfer = octets(kTelevisionOctets);
    const struct {
        Message message;
        const char* hex;
    } all[] = {
        {{.procedure = kSetup,
          .session = session,
          .slice = slice,
          .areas = {{.tais = {{kPlmn, 1}, {kPlmn, 2}}, .cells = {{kPlmn, 0x96001}}}},
          .transfer = transfer},
         "00440059000004012b00070000002a99f907009400054020000001012a001c1800000099f907000096001000"
         "010099f9070000010099f907000002013b001e1d0000010129001600028080040007d0204040b71b00000020"
         "4c4b400000"},
        {{.procedure = kSetup,
          .session = in_private,
          .slice = slice,
          .areas = {{.session = 1, .tais = {{kPlmn, 1}}}, {.session = 2, .tais = {{kPlmn, 2}}}},
          .transfer = transfer},
         "0044005f000004012b000d4000002a99f907123456789ab0009400054020000001012a001c40010000012000"
         "000099f9070000010000022000000099f907000002013b001e1d0000010129001600028080040007d0204040"
         "b71b000000204c4b400000"},
        {{.procedure = kSetup,
          .kind = Kind::Done,
          .session = session,
          .transfer = octets("400f807f00001400000007")},
         "2044001e000002012b00070000002a99f907013c000c0b400f807f00001400000007"},
        {{.procedure = kSetup, .kind = Kind::Failed, .session = session, .radio_cause = 22},
         "40440014000002012b00070000002a99f907000f40020580"},
        {{.procedure = kModification,
          .session = session,
          .areas = {{.tais = {{kPlmn, 1}}}},
          .transfer = transfer},
         "0042003e000003012b00070000002a99f907012a000a0800000099f907000001015d001e1d00000101290016"
         "00028080040007d0204040b71b000000204c4b400000"},
        {{.procedure = kRelease, .session = session, .radio_cause = 0},
         "00430014000002012b00070000002a99f907000f40020000"},
        {{.procedure = kRelease, .kind = Kind::Done, .session = session},
         "2043000e000001012b00070000002a99f907"},
        {{.procedure = kReleaseRequired, .session = session, .radio_cause = 22},
         "004b0014000002012b00070000002a99f907000f40020580"},
    };
    for (const auto& one : all) {
        EXPECT_EQ(encode(one.message), octets(one.hex)) << one.hex;
        EXPECT_EQ(read(octets(one.hex)), one.message) << one.hex;
    }
}

TEST(NgapBroadcast, WhatCannotBeWrittenIsNot) {
    auto wrong = kTelevision;
    wrong.flows[0].guaranteed = 13'000'000;
    EXPECT_TRUE(encode(wrong).empty()) << "more than the most";
    EXPECT_TRUE(encode(Wanted{}).empty()) << "no flow";
    EXPECT_TRUE(encode_tunnels({{.address = {1, 2, 3}, .teid = 1}}).empty());
    const SessionId session{.plmn = kPlmn, .service = 42};
    EXPECT_TRUE(encode(Message{.procedure = kSetup, .session = session}).empty());
    EXPECT_TRUE(encode(Message{.procedure = 1, .session = session}).empty());
    EXPECT_TRUE(encode(Message{.procedure = kRelease, .session = {.plmn = {"99", "70"}}}).empty());
    EXPECT_FALSE(read({}).has_value());
    EXPECT_FALSE(read(octets("0015000000")).has_value()) << "another procedure";
}

} // namespace
