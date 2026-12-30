// ADR-0979: the keys, identifiers and messages of Ambient IoT. The expected octets of the keys and
// of the protected messages were computed with another implementation (Python's hmac and
// cryptography) from TS 33.369 Annexes A and B, TS 24.369 4.2 and TS 33.401 Annex B.

#include <numeric>

#include "aiot/identity.hpp"
#include "aiot/keys.hpp"
#include "aiot/nas.hpp"
#include "aka_crypto/hex.hpp"

#include <gtest/gtest.h>

namespace {

using aiot::Bytes;
using aka_crypto::to_hex;
namespace nas = aiot::nas;

Bytes hex(const std::string& text) {
    return aka_crypto::from_hex(text).value();
}
template <std::size_t N> std::array<std::uint8_t, N> counted(std::uint8_t from) {
    std::array<std::uint8_t, N> out{};
    std::iota(out.begin(), out.end(), from);
    return out;
}
Bytes root_key() {
    const auto all = counted<16>(0);
    return {all.begin(), all.end()};
}
const auto kRandN = counted<16>(0x10);
const auto kRandD = counted<16>(0x20);
// ID Type 1 0 1 01 000: with a PLMN ID (999-70) and a Third Party Identifier, 32 bits unstructured.
const Bytes kDevice = hex("a8999f700a0b0c00000001");

nas::Protected taken(const Bytes& octets, nas::Direction way) {
    const auto out = nas::unprotect(
        octets, aiot::command_keys(aiot::session_key(root_key(), kRandN, kRandD)), way);
    EXPECT_TRUE(out.has_value()) << out.error().why;
    return out.has_value() ? out->message : nas::Protected{};
}

TEST(AiotKeys, AreThoseOfTheSpecification) {
    EXPECT_EQ(to_hex(aiot::response(root_key(), kRandN, kRandD, kDevice)), "86771fcb20d8bf48");
    const auto key = aiot::session_key(root_key(), kRandN, kRandD);
    EXPECT_EQ(to_hex(key), "61774e70e295aa4161ba6b5cec8edbd9");
    const auto keys = aiot::command_keys(key);
    EXPECT_EQ(to_hex<16>(keys.encryption), "04b87c956c2776820ec23a8ed608d3e5");
    EXPECT_EQ(to_hex<16>(keys.integrity), "cac92c26c8c172b219902cd9f8b35f1a");
    EXPECT_EQ(to_hex(aiot::temporary_id(root_key(), kDevice, kRandN)),
              "a80845838ad2d5e6d48ad526e066228a");
    EXPECT_THROW(aiot::session_key(Bytes(15), kRandN, kRandD), std::invalid_argument);
}

TEST(AiotIdentity, ADeviceIdentifierHasTheLengthOfItsType) {
    const auto layout = aiot::parse_device_id(kDevice);
    ASSERT_TRUE(layout) << layout.error();
    EXPECT_EQ(layout->plmn, 8U);
    EXPECT_FALSE(layout->nid);
    EXPECT_EQ(layout->third_party, 32U);
    EXPECT_EQ(layout->information, 56U);
    EXPECT_EQ(layout->bits, 88U);
    // With a NID, of 44 bits: four bits of padding at the end.
    EXPECT_TRUE(aiot::parse_device_id(hex("48123456789ab000000010")));
    for (const auto* bad : {"",
                            "a8999f700a0b0c000000",      // too short
                            "a8999f700a0b0c0000000100",  // too long
                            "1000000001",                // a spare type of information
                            "0600000001",                // a reserved length
                            "48123456789ab000000011"}) { // padding that is not zero
        EXPECT_FALSE(aiot::parse_device_id(hex(bad))) << bad;
    }
}

TEST(AiotIdentity, AFilterChoosesDevices) {
    const auto chooses = [](const char* filter, const Bytes& device) {
        const auto read = aiot::parse_filter(hex(filter));
        EXPECT_TRUE(read) << filter << ": " << read.error();
        return read && aiot::matches(*read, device);
    };
    const auto without_plmn = hex("0800000001");
    EXPECT_TRUE(chooses("13333ee0", kDevice)) << "PLMN ID 999-70";
    EXPECT_FALSE(chooses("13333ee0", without_plmn));
    EXPECT_TRUE(chooses("23333ee0c282c300", kDevice)) << "and Third Party Identifier 0a0b0c";
    EXPECT_FALSE(chooses("23333ee0c282c300", hex("a8999f700a0b0d00000001")));
    // Bits 24 to 31 of the Identification Information are 00000001.
    EXPECT_TRUE(chooses("1818038080", kDevice));
    EXPECT_TRUE(chooses("1818038080", without_plmn));
    EXPECT_FALSE(chooses("1818038080", hex("0800000002")));
    EXPECT_FALSE(chooses("1818038080", hex("08000000"))) << "no identifier";
    // The two bits after the first of the ID Type are 01: no NID, but a Third Party Identifier.
    EXPECT_TRUE(chooses("104a", kDevice));
    EXPECT_FALSE(chooses("104a", without_plmn));
    for (const auto* bad : {"",
                            "03",                  // no element
                            "13333e",              // too short
                            "1a00",                // a reserved type
                            "13333ee0ff",          // something follows
                            "11ca",                // beyond the ID Type
                            "23333ee06667dc00"}) { // the PLMN ID twice
        EXPECT_FALSE(aiot::parse_filter(hex(bad))) << bad;
    }
}

TEST(AiotIdentity, WhatIsPagedIsReadAsItWasWritten) {
    const aiot::TemporaryId stored{
        .concealed = false, .update_with_command = true, .id = counted<16>(1)};
    const aiot::TemporaryId concealed{.concealed = true, .id = counted<16>(1)};
    for (const aiot::Identification& one : {aiot::Identification{aiot::PermanentId{kDevice}},
                                            aiot::Identification{aiot::Filter{hex("13333ee0")}},
                                            aiot::Identification{stored},
                                            aiot::Identification{concealed}}) {
        const auto bits = aiot::encode_identification(one);
        const auto back = aiot::decode_identification(bits);
        ASSERT_TRUE(back) << back.error();
        EXPECT_TRUE(*back == one) << one.index();
    }
    // 10 01 and the T-ID: 132 bits.
    const auto bits = aiot::encode_identification(concealed);
    EXPECT_EQ(bits.count, 132U);
    EXPECT_EQ(to_hex(bits.octets), "90102030405060708090a0b0c0d0e0f100");
    // 01 and the identifier: 90 bits.
    EXPECT_EQ(aiot::encode_identification(aiot::PermanentId{kDevice}).count, 90U);
    EXPECT_THROW((void)aiot::encode_identification(aiot::PermanentId{hex("06")}),
                 std::invalid_argument);
    EXPECT_FALSE(aiot::decode_identification({.octets = hex("ff"), .count = 8}));
    EXPECT_FALSE(aiot::decode_identification({.octets = hex("90"), .count = 9}));
}

TEST(AiotNas, AnInventoryReportIsRead) {
    const nas::InventoryReport report{.rand_d = kRandD, .res = counted<8>(1), .device_id = kDevice};
    const auto octets = nas::encode(report);
    EXPECT_EQ(to_hex(octets),
              "0001202122232425262728292a2b2c2d2e2f0102030405060708110ba8999f700a0b0c00000001");
    const auto back = nas::decode_report(octets);
    ASSERT_TRUE(back) << back.error();
    EXPECT_EQ(back->rand_d, report.rand_d);
    EXPECT_EQ(back->res, report.res);
    EXPECT_EQ(back->device_id, report.device_id);
    for (std::size_t length = 0; length < 26; ++length) {
        EXPECT_FALSE(nas::decode_report({octets.begin(), octets.begin() + length})) << length;
    }
    // An identity cut short is as if it was not there (6.6.2).
    const auto without = nas::decode_report({octets.begin(), octets.end() - 1});
    ASSERT_TRUE(without);
    EXPECT_FALSE(without->device_id);
}

TEST(AiotNas, CommandsAreProtectedAsTheSpecificationSays) {
    const auto keys = aiot::command_keys(aiot::session_key(root_key(), kRandN, kRandD));
    const nas::ReadCommand read{.offset = 16, .length = 4, .t_id = {}};
    const auto to_device = nas::Direction::ToDevice;
    const auto from_device = nas::Direction::FromDevice;
    EXPECT_EQ(to_hex(nas::protect(read, keys, true, to_device)), "02b34c472e161ba506");
    EXPECT_EQ(to_hex(nas::protect(read, keys, false, to_device)), "011a81012402001004");
    const nas::ReadComplete done{.data = hex("deadbeef"), .t_id_updated = {}};
    EXPECT_EQ(to_hex(nas::protect(done, keys, true, from_device)), "020bbe3474ada0248f66fa");
    EXPECT_EQ(to_hex(nas::protect(done, keys, false, from_device)), "010adc09110304deadbeef");
    EXPECT_EQ(to_hex(nas::protect(nas::DisableCommand{}, keys, true, to_device)), "024454faad1c");

    const auto command = taken(hex("02b34c472e161ba506"), to_device);
    ASSERT_TRUE(std::holds_alternative<nas::ReadCommand>(command));
    EXPECT_EQ(std::get<nas::ReadCommand>(command).offset, 16);
    EXPECT_EQ(std::get<nas::ReadCommand>(command).length, 4);
    const auto answer = taken(hex("020bbe3474ada0248f66fa"), from_device);
    ASSERT_TRUE(std::holds_alternative<nas::ReadComplete>(answer));
    EXPECT_EQ(std::get<nas::ReadComplete>(answer).data, hex("deadbeef"));

    // With a new T-ID, and what a device says of it.
    const nas::WriteCommand write{.offset = 258, .data = hex("01"), .t_id = counted<16>(7)};
    const auto written = taken(nas::protect(write, keys, true, to_device), to_device);
    EXPECT_EQ(std::get<nas::WriteCommand>(written).offset, 258);
    EXPECT_EQ(std::get<nas::WriteCommand>(written).t_id, counted<16>(7));
    const nas::WriteReject reject{.cause = nas::Cause::LowEnergy, .t_id_updated = true};
    const auto rejected = taken(nas::protect(reject, keys, false, from_device), from_device);
    EXPECT_EQ(std::get<nas::WriteReject>(rejected).cause, nas::Cause::LowEnergy);
    EXPECT_EQ(std::get<nas::WriteReject>(rejected).t_id_updated, true);
    EXPECT_THROW((void)nas::protect(nas::ReadComplete{}, keys, true, from_device),
                 std::invalid_argument);
    EXPECT_THROW(
        (void)nas::protect(
            nas::WriteCommand{.offset = 0, .data = Bytes(85), .t_id = {}}, keys, true, to_device),
        std::invalid_argument);
}

TEST(AiotNas, WhatWasChangedIsNotTaken) {
    const auto keys = aiot::command_keys(aiot::session_key(root_key(), kRandN, kRandD));
    const auto to_device = nas::Direction::ToDevice;
    const auto good = hex("02b34c472e161ba506");
    for (std::size_t i = 0; i < good.size() * 8; ++i) {
        auto changed = good;
        changed[i / 8] ^= static_cast<std::uint8_t>(1U << i % 8);
        const auto got = nas::unprotect(changed, keys, to_device);
        ASSERT_FALSE(got) << i;
        EXPECT_FALSE(got.error().cause) << "nothing is answered to it";
    }
    EXPECT_FALSE(nas::unprotect(good, keys, nas::Direction::FromDevice)) << "sent back";
    EXPECT_FALSE(nas::unprotect(hex("0001"), keys, to_device));
    const auto others = aiot::command_keys(aiot::session_key(root_key(), kRandN, kRandN));
    EXPECT_FALSE(nas::unprotect(good, others, to_device)) << "another session";
    // Protected well, but no command: the device says so (6.3).
    const auto status =
        nas::unprotect(nas::protect(nas::Status{}, keys, true, to_device), keys, to_device);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().cause, nas::Cause::MessageTypeNotImplemented);
}

} // namespace
