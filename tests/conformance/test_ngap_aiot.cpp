// ADR-0980: the Ambient IoT messages of NGAP and the transfers in them (TS 38.413 V19.4.0 9.2.19,
// 9.3.6). The octets were made by an independent encoder (asn1tools 0.169, Aligned PER) from the
// same ASN.1.

#include <cstdint>
#include <ngap_core/aiot.hpp>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace ngap::aiot;

Bytes octets(const std::string& hex) {
    Bytes out;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

const GnbId kGnb{{"999", "70"}, 0x100, 32};
constexpr const char* kAiotf = "6c9e5f3a-1d2b-4c8e-9a10-00000000a107";

struct Vector {
    Kind kind;
    Transfer value;
    const char* hex;
};
const std::vector<Vector> kVectors{
    {Kind::InventoryRequest,
     InventoryRequest{7,
                      {Identification::kGroup, octets("13333ee0"), 27},
                      {{kGnb, 1}, {kGnb, 300}},
                      {{{"999", "70"}, 5}},
                      42,
                      1000,
                      20,
                      true,
                      octets("101112131415161718191a1b1c1d1e1f")},
     "00000601d2000300000701d4000740001a13333ee001d500236000010099f9075000000100000000009"
     "9f907500000010000012b000099f90700000501d6000760290003e7001301d700010001f000110010111213141516"
     "1718191a1b1c1d1e1f"},
    {Kind::InventoryReport,
     InventoryReport{7, kGnb, {{1, {{{1, 2, 3}, 70000}, {{4}, std::nullopt}}}}, true},
     "6000070099f90750000001000000000000000140030102038001117000010400"},
    {Kind::CommandRequest,
     CommandRequest{7, 70000, {1, 2, 3}, 256},
     "00000401d2000300000701d800048001117001da00040301020301d9000200ff"},
    {Kind::CommandResponse,
     CommandResponse{65535, 4294967295, {1, 2, 3}},
     "00ffffc0ffffffff03010203"},
    {Kind::CommandFailure, Because{7, 5, {Cause::kMisc, 5}}, "00000700058a"},
    {Kind::InventoryResponse, Done{7}, "000007"},
    {Kind::SessionReleaseComplete, Done{7}, "000007"},
    {Kind::InventoryFailure, Because{7, std::nullopt, {Cause::kRadioNetwork, 0}}, "0000070000"},
    {Kind::SessionReleaseCommand,
     Because{7, std::nullopt, {Cause::kMisc, 5}},
     "00000201d20003000007000f40018a"},
};

TEST(NgapAiot, TransfersAsAnIndependentEncoderWritesThem) {
    for (const auto& [kind, value, hex] : kVectors) {
        EXPECT_EQ(encode_transfer(kind, value), octets(hex)) << name_of(kind);
        const auto back = read_transfer(kind, octets(hex));
        ASSERT_TRUE(back.has_value()) << name_of(kind);
        EXPECT_EQ(*back, value) << name_of(kind);
    }
    const Transfer request = Because{7, std::nullopt, {Cause::kNas, 1}};
    EXPECT_EQ(read_transfer(Kind::SessionReleaseRequest,
                            encode_transfer(Kind::SessionReleaseRequest, request)),
              request);
    // All devices, and nothing that is optional.
    const Transfer all = InventoryRequest{
        .correlation = 0, .whom = {}, .readers = {{kGnb, 1}}, .areas = {}, .rand_n = Bytes(16, 1)};
    EXPECT_EQ(read_transfer(Kind::InventoryRequest, encode_transfer(Kind::InventoryRequest, all)),
              all);
}

TEST(NgapAiot, MessagesAsAnIndependentEncoderWritesThem) {
    const std::vector<std::pair<Message, const char*>> vectors{
        {{Kind::InventoryReport, kAiotf, 7, {}, {}, octets(kVectors[1].hex)},
         "0053005800000301d300255036633965356633612d316432622d346338652d396131302d30303030303030306"
         "1313"
         "03701d2000300000701cb0021206000070099f907500000010000000000000001400301020380011170000"
         "10400"},
        {{Kind::CommandFailure, kAiotf, 7, 5, Cause{Cause::kMisc, 5}, octets(kVectors[4].hex)},
         "4054004900000501d340255036633965356633612d316432622d346338652d396131302d30303030303030306"
         "1313"
         "03701d2400300000701d84002000501ce40070600000700058a000f40018a"}};
    for (const auto& [message, hex] : vectors) {
        EXPECT_EQ(encode(message), octets(hex)) << name_of(message.kind);
        EXPECT_EQ(read(octets(hex)), message) << name_of(message.kind);
    }
}

TEST(NgapAiot, EveryMessageIsReadBack) {
    for (int i = 0; i <= static_cast<int>(Kind::SessionReleaseRequest); ++i) {
        const auto kind = static_cast<Kind>(i);
        Message message{kind, kAiotf, 65535, {}, {}, {1, 2, 3}};
        if (kind == Kind::CommandRequest || kind == Kind::CommandResponse ||
            kind == Kind::CommandFailure) {
            EXPECT_TRUE(encode(message).empty()) << "a command is to one device";
            message.device = 4294967295;
        }
        if (kind == Kind::InventoryFailure || kind == Kind::CommandFailure) {
            message.cause = Cause{Cause::kRadioNetwork, 3};
        }
        EXPECT_EQ(read(encode(message)), message) << name_of(kind);
        EXPECT_EQ(kind_of(name_of(kind)), kind);
    }
    EXPECT_FALSE(read({}).has_value());
    EXPECT_FALSE(read(octets("0015003300")).has_value());
}

TEST(NgapAiot, WhatCannotBeCodedIsRefused) {
    InventoryRequest request{
        .whom = {}, .readers = {{kGnb, 1}}, .areas = {}, .rand_n = Bytes(16, 1)};
    const auto coded = [&] { return !encode_transfer(Kind::InventoryRequest, request).empty(); };
    ASSERT_TRUE(coded());
    request.rand_n.pop_back();
    EXPECT_FALSE(coded());
    request.rand_n.push_back(1);
    request.readers[0].gnb.bits = 21;
    EXPECT_FALSE(coded());
    request.readers[0].gnb = {{"999", "70"}, 1U << 24, 24};
    EXPECT_FALSE(coded());
    request.readers[0] = {kGnb, 0};
    EXPECT_FALSE(coded());
    request.readers = {{kGnb, 1}};
    request.areas = {{{"999", "70"}, 0x1000000}};
    EXPECT_FALSE(coded());
    request.areas.clear();
    request.whom = {Identification::kSingle, {1, 2}, 8};
    EXPECT_FALSE(coded());
    EXPECT_TRUE(encode_transfer(Kind::InventoryRequest, Done{1}).empty()) << "of another message";
}

} // namespace
