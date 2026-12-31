// ADR-1050: the parameters of 5GS NAS messages by their names in TS 24.501, for a price.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "nas_json/nas_json.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

namespace {

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// 8.3.1.1.1: session 5, PTI 1; 64 kbit/s and full rate; type IPv4 (IEI 9-), SSC mode 1 (A-);
// extended options (7B) that carry a password.
const Bytes kEstablishment{0x2E, 5, 1, 0xC1, 0x00, 0xFF, 0x91, 0xA1, 0x7B, 0x00, 0x02, 0xC0, 0x23};

} // namespace

TEST(NasJson, ARegistrationRequest) {
    // Type: initial, follow-on (9); ngKSI 7; a 5GS mobile identity of four octets.
    const Bytes start{0x7E, 0x00, 0x41, 0x79, 0x00, 0x04, 1, 2, 3, 4};
    const auto all = nas_json::messages(
        start + Bytes{0x10, 1, 0x03} +                // 5GMM capability
        Bytes{0x2F, 7, 4, 1, 0, 0, 0x0A, 1, 2} +      // requested NSSAI: 1/00000a, then 2
        Bytes{0x52, 0x99, 0xF9, 0x07, 0, 0, 1} +      // last visited TAI
        Bytes{0xB1} +                                 // MICO indication
        Bytes{0xE5} + Bytes{0x3E, 2, 9, 9} +          // not known: skipped by their IEI
        Bytes{0x79, 0, 1, 9} + Bytes{0x18, 1, 0x01}); // UE's usage setting
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].name, "REGISTRATION-REQUEST");
    EXPECT_EQ(
        all[0].elements,
        (json{{"5GS-registration-type", 9},
              {"ngKSI", 7},
              {"5GS-mobile-identity", "01020304"},
              {"5GMM-capability", 3},
              {"Requested-NSSAI", {{"sst", 1}, {"sd", "00000a"}}},
              {"Last-visited-registered-TAI", {{"mcc", "999"}, {"mnc", "70"}, {"tac", "000001"}}},
              {"MICO-indication", 1},
              {"UE-s-usage-setting", 1}}));
}

TEST(NasJson, ASessionRequestInItsTransport) {
    const Bytes transport{
        0x7E, 0x00, 0x67, 0x01, 0x00, static_cast<std::uint8_t>(kEstablishment.size())};
    const auto all =
        nas_json::messages(transport + kEstablishment + Bytes{0x12, 5} + Bytes{0x22, 1, 1} +
                           Bytes{0x25, 9, 8, 'i', 'n', 't', 'e', 'r', 'n', 'e', 't'});
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].name, "UL-NAS-TRANSPORT");
    EXPECT_EQ(all[0].elements,
              (json{{"Payload-container-type", 1},
                    {"PDU-session-ID", 5},
                    {"S-NSSAI", {{"sst", 1}}},
                    {"DNN", "internet"}}));
    EXPECT_EQ(all[1].name, "PDU-SESSION-ESTABLISHMENT-REQUEST");
    EXPECT_EQ(all[1].elements,
              (json{{"PDU-session-ID", 5},
                    {"PTI", 1},
                    {"Integrity-protection-maximum-data-rate", "00ff"},
                    {"PDU-session-type", 1},
                    {"SSC-mode", 1}}))
        << "the options may hold a password and are not told";
}

TEST(NasJson, ASessionAmbrInKilobits) {
    // 8.3.2.1.1: type and SSC mode, QoS rules (LV-E), then 100 Mbit/s down (6: 1 Mbit/s units) and
    // 3 x 4 Mbit/s up (7).
    const auto all =
        nas_json::messages({0x2E, 5, 1, 0xC2, 0x11, 0x00, 0x01, 0x09, 6, 6, 0, 100, 7, 0, 3});
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].elements.at("Session-AMBR"),
              (json{{"downlink", 100'000}, {"uplink", 12'000}}));
    EXPECT_EQ(all[0].elements.at("Selected-PDU-session-type"), 1);
    EXPECT_EQ(all[0].elements.at("Selected-SSC-mode"), 1);
}

TEST(NasJson, WhatIsInACipheredContainerIsNotGuessed) {
    const Bytes request{0x7E, 0x00, 0x41, 0x01, 0x00, 0x01, 0x04};
    const Bytes inner{0x7E, 0x00, 0x41, 0x02, 0x00, 0x01, 0x04};
    const Bytes container{0x71, 0x00, static_cast<std::uint8_t>(inner.size())};
    EXPECT_FALSE(nas_json::has_ciphered_part(request));
    EXPECT_FALSE(nas_json::has_ciphered_part(request + container + inner));
    EXPECT_EQ(nas_json::messages(request + container + inner).size(), 2u);
    const auto ciphered = request + container + Bytes{0x31, 0x55, 9, 9, 9, 9, 9};
    EXPECT_TRUE(nas_json::has_ciphered_part(ciphered));
    EXPECT_EQ(nas_json::messages(ciphered).size(), 1u);
}

// What comes from a phone is not trusted: every cut of a message is read without harm.
TEST(NasJson, ACutMessageSaysWhatItHas) {
    const Bytes whole = Bytes{0x7E, 0x00, 0x67, 0x01, 0x00, 13} + kEstablishment +
                        Bytes{0x12, 5, 0x22, 4, 1, 0, 0, 1};
    for (std::size_t length = 0; length <= whole.size(); ++length) {
        const auto all = nas_json::messages(
            Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)));
        EXPECT_EQ(all.empty(), length < 3) << length;
    }
    EXPECT_TRUE(nas_json::messages({0x7E, 0x02, 1, 2, 3, 4, 5, 6}).empty()) << "ciphered";
    EXPECT_TRUE(nas_json::messages({0x7E, 0x00, 0xC1, 0}).empty()) << "of the other protocol";
}

TEST(NasJson, ARuleThatCanNeverMatchIsRefused) {
    const auto wrong = [](const char* message, const char* pointer) {
        return nas_json::unknown_parameter(message, pointer).value_or("");
    };
    EXPECT_EQ(wrong("REGISTRATION-REQUEST", "/5GMM-capability"), "");
    EXPECT_EQ(wrong("REGISTRATION-REQUEST", "/Requested-NSSAI/sst"), "");
    EXPECT_EQ(wrong("PDU-SESSION-RELEASE-REQUEST", "/PDU-session-ID"), "");
    EXPECT_EQ(wrong("DEREGISTRATION-REQUEST-UE-ORIGINATING", "/De-registration-type"), "");
    EXPECT_NE(wrong("DEREGISTRATION-REQUEST", "/De-registration-type"), "");
    EXPECT_NE(wrong("REGISTRATION-REQUEST", "/PTI"), "");
    EXPECT_NE(wrong("REGISTRATION-REQUEST", "/Colour"), "");
    EXPECT_NE(wrong("REGISTRATION-REQUEST", "/Requested-NSSAI/tac"), "");
    EXPECT_NE(wrong("REGISTRATION-REQUEST", "/5GMM-capability/x"), "");
    EXPECT_NE(wrong("PDU-SESSION-ESTABLISHMENT-ACCEPT", "/Session-AMBR"), "") << "name a part";
    for (const char* secret :
         {"/ABBA", "/EAP-message", "/Authentication-parameter-RAND-5G-authentication-challenge"}) {
        EXPECT_NE(wrong("AUTHENTICATION-REQUEST", secret).find("secret"), std::string::npos)
            << secret;
    }
}
