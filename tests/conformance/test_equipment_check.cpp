// ADR-0894, N17: the IMEISV of the phone (TS 24.501 8.2.25.2, 8.2.26.2, 9.11.3.4), the answer of
// the 5G-EIR (TS 29.511), and the operator's lists.

#include "../../nfs/eir/src/equipment_lists.hpp"
#include "aka_crypto/nas_security.hpp"
#include "equipment_check.hpp"
#include "nas_codec.hpp"
#include "peer_uris.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

std::optional<std::string> pei_of(const Bytes& optional_ies) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x88);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x99);
    Bytes plain{0x7e, 0x00, 0x5e};
    plain.insert(plain.end(), optional_ies.begin(), optional_ies.end());
    const auto ciphered = aka_crypto::nas_cipher(knas_enc, 0, 1, 0, plain);
    Bytes mac_input{0x00};
    mac_input.insert(mac_input.end(), ciphered.begin(), ciphered.end());
    const auto mac = aka_crypto::nas_mac(knas_int, 0, 1, 0, mac_input);
    Bytes pdu{0x7e, 0x04};
    for (int shift = 24; shift >= 0; shift -= 8) {
        pdu.push_back(static_cast<std::uint8_t>(mac >> shift));
    }
    pdu.push_back(0x00);
    pdu.insert(pdu.end(), ciphered.begin(), ciphered.end());
    const auto outcome = amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, pdu);
    EXPECT_TRUE(outcome.has_value() && outcome->mac_valid);
    return outcome->pei;
}

// 4370816125816151, the IMEISV of UERANSIM's example phone.
const Bytes kImeisv{0x77, 0x00, 0x09, 0x45, 0x73, 0x80, 0x61, 0x21, 0x85, 0x61, 0x51, 0xF1};

} // namespace

TEST(EquipmentCheck, TheImeisvIsAskedForOnlyWhenWanted) {
    const Bytes capability{0xe0, 0x00};
    const auto without = amf::nas::encode_security_mode_command({}, {}, capability, 0);
    const auto with = amf::nas::encode_security_mode_command({}, {}, capability, 0, true);
    ASSERT_EQ(with.size(), without.size() + 1);
    EXPECT_EQ(with.back(), 0xE1);
}

TEST(EquipmentCheck, ReadsTheImeisv) {
    EXPECT_EQ(pei_of(kImeisv), "imeisv-4370816125816151");
    EXPECT_EQ(pei_of({}), std::nullopt);
    // After the NAS message container, as a phone without a security context sends it.
    Bytes after{0x71, 0x00, 0x01, 0xAA};
    after.insert(after.end(), kImeisv.begin(), kImeisv.end());
    EXPECT_EQ(pei_of(after), "imeisv-4370816125816151");
}

TEST(EquipmentCheck, WhatIsNoImeisvIsNotRead) {
    for (const auto& [at, value] :
         std::vector<std::pair<std::size_t, std::uint8_t>>{{3, 0x43},    // an IMEI
                                                           {5, 0xA0},    // no digit
                                                           {11, 0x01},   // no end mark
                                                           {2, 0x08},    // too short
                                                           {2, 0x7F}}) { // longer than the message
        auto broken = kImeisv;
        broken[at] = value;
        EXPECT_EQ(pei_of(broken), std::nullopt) << at;
    }
}

TEST(EquipmentCheck, AnswersOfThe5gEir) {
    using enum amf::EquipmentAnswer;
    EXPECT_EQ(amf::read_equipment_answer(200, R"({"status":"WHITELISTED"})"), Permitted);
    EXPECT_EQ(amf::read_equipment_answer(200, R"({"status":"BLACKLISTED"})"), Prohibited);
    EXPECT_EQ(amf::read_equipment_answer(200, R"({"status":"GREYLISTED"})"), Tracked);
    EXPECT_EQ(amf::read_equipment_answer(404, R"({"cause":"ERROR_EQUIPMENT_UNKNOWN"})"), Unknown);
    EXPECT_EQ(amf::read_equipment_answer(404, R"({"cause":"RESOURCE_URI_STRUCTURE_NOT_FOUND"})"),
              Unanswered);
    EXPECT_EQ(amf::read_equipment_answer(200, R"({"status":"SOMETHING"})"), Unanswered);
    EXPECT_EQ(amf::read_equipment_answer(200, R"({"status":7})"), Unanswered);
    EXPECT_EQ(amf::read_equipment_answer(503, "{}"), Unanswered);
    EXPECT_EQ(amf::read_equipment_answer(200, "no json"), Unanswered);
}

TEST(EquipmentCheck, TheOperatorDecidesAboutUnknownPhonesAndAMissingAnswer) {
    using enum amf::EquipmentAnswer;
    const auto lenient = amf::parse_equipment_check(json{{"enabled", true}});
    const auto strict = amf::parse_equipment_check(
        json{{"enabled", true}, {"unknown_equipment", "reject"}, {"no_answer", "reject"}});
    ASSERT_TRUE(lenient && strict);
    for (const auto& settings : {*lenient, *strict}) {
        EXPECT_TRUE(amf::may_register(settings, Permitted));
        EXPECT_TRUE(amf::may_register(settings, Tracked));
        EXPECT_FALSE(amf::may_register(settings, Prohibited));
    }
    EXPECT_TRUE(amf::may_register(*lenient, Unknown));
    EXPECT_TRUE(amf::may_register(*lenient, Unanswered));
    EXPECT_FALSE(amf::may_register(*strict, Unknown));
    EXPECT_FALSE(amf::may_register(*strict, Unanswered));

    EXPECT_FALSE(amf::parse_equipment_check(json::object())->enabled);
    EXPECT_FALSE(amf::parse_equipment_check(json{{"unknown_equipment", "refuse"}}));
    EXPECT_FALSE(amf::parse_equipment_check(json{{"no_answer", true}}));
    EXPECT_FALSE(amf::parse_equipment_check(json{{"enabled", "yes"}}));
    EXPECT_FALSE(amf::parse_equipment_check(json("on")));
}

TEST(EquipmentCheck, TheRequestNamesPhoneAndSubscriber) {
    EXPECT_EQ(amf::peer_uris::eir_equipment_status("https://eir:7792", "imeisv-1&x=2", "imsi-1"),
              "https://eir:7792/n5g-eir-eic/v1/equipment-status?pei=imeisv-1%26x%3D2&supi=imsi-1");
}

TEST(EquipmentLists, TheLongestEntryDecides) {
    const auto lists =
        eir::EquipmentLists::parse(json{{"permitted", {"43708161"}},
                                        {"prohibited", {"43708161258161", "11111111"}},
                                        {"tracked", {"4370816125"}}});
    ASSERT_TRUE(lists.has_value()) << lists.error();
    EXPECT_EQ(lists->status_of("imeisv-4370816125816151"), "BLACKLISTED");
    EXPECT_EQ(lists->status_of("imei-437081612581617"), "BLACKLISTED"); // the same phone
    EXPECT_EQ(lists->status_of("imeisv-4370816125999951"), "GREYLISTED");
    EXPECT_EQ(lists->status_of("imeisv-4370816199999951"), "WHITELISTED");
    EXPECT_EQ(lists->status_of("imeisv-2222222299999951"), std::nullopt);
    EXPECT_EQ(lists->status_of("imeisv-43708161"), std::nullopt);
    EXPECT_EQ(lists->status_of("mac-00-00-5E-00-53-00"), std::nullopt);
}

TEST(EquipmentLists, AWrongListIsRefused) {
    EXPECT_TRUE(eir::EquipmentLists::parse(json::object()).has_value());
    for (const auto& wrong : {json{{"permitted", {"1234567"}}},
                              json{{"permitted", {"123456789012345"}}},
                              json{{"permitted", {"1234567x"}}},
                              json{{"permitted", {12345678}}},
                              json{{"permitted", "12345678"}},
                              json{{"permitted", {"12345678"}}, {"prohibited", {"12345678"}}}}) {
        EXPECT_FALSE(eir::EquipmentLists::parse(wrong).has_value()) << wrong.dump();
    }
}
