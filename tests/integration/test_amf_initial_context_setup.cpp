// ADR-0665: the AMF's Initial Context Setup codec (nfs/amf/src/initial_context_setup.cpp, TS 38.413
// V19.4.0 9.2.2.1-9.2.2.3) against the test gNB's own parser and builders
// (tests/integration/ngap_test_gnb.cpp), in both directions, with no NF running.

#include <array>
#include <cstdint>
#include <vector>

#include "initial_context_setup.hpp"
#include "ngap_test_gnb.hpp"

#include <gtest/gtest.h>

using nf_test::NgapTestGnb;

// TS 38.413 9.3.1.86: the first NGAP bit is algorithm 1 and the fourth to seventh bits come from
// bits 4 to 1 of the TS 24.501 9.11.3.54 octet, so the NGAP octet is the NAS octet shifted left
// by one and algorithm 0 (NAS bit 8) has no position.
TEST(AmfInitialContextSetup, SecurityCapabilitiesAreTheNasOctetsShiftedByOneBit) {
    // EA0-EA3 / IA1-IA3 / EEA0+EEA2 / EIA2+EIA7.
    const auto caps = amf::ngap::ngap_security_capabilities({0xF0, 0x70, 0xA0, 0x21});
    ASSERT_TRUE(caps.has_value());
    EXPECT_EQ(caps->nr_encryption, (std::array<std::uint8_t, 2>{0xE0, 0x00}));
    EXPECT_EQ(caps->nr_integrity, (std::array<std::uint8_t, 2>{0xE0, 0x00}));
    EXPECT_EQ(caps->eutra_encryption, (std::array<std::uint8_t, 2>{0x40, 0x00}));
    EXPECT_EQ(caps->eutra_integrity, (std::array<std::uint8_t, 2>{0x42, 0x00}));

    // 5G-EA4 (NAS octet 3 bit 4) is the fourth NGAP bit.
    EXPECT_EQ(amf::ngap::ngap_security_capabilities({0x08, 0x00})->nr_encryption,
              (std::array<std::uint8_t, 2>{0x10, 0x00}));
    // Only algorithm 0: "all bits equal to 0". No E-UTRA octets: all zero.
    const auto null_only = amf::ngap::ngap_security_capabilities({0x80, 0x80});
    ASSERT_TRUE(null_only.has_value());
    EXPECT_EQ(null_only->nr_encryption, (std::array<std::uint8_t, 2>{0x00, 0x00}));
    EXPECT_EQ(null_only->eutra_integrity, (std::array<std::uint8_t, 2>{0x00, 0x00}));
    // The two NAS octets 3-4 are mandatory.
    EXPECT_FALSE(amf::ngap::ngap_security_capabilities({0xE0}).has_value());
}

TEST(AmfInitialContextSetup, RequestCarriesTheMandatoryIesAndTheNasPdu) {
    amf::ngap::InitialContextSetupInput in;
    in.amf_ue_id = 7;
    in.ran_ue_id = 3;
    in.plmn = {0x99, 0xF9, 0x07};
    in.amf_region_id = 0xCA;
    in.amf_set_id = 0x3FF; // all 10 bits set
    in.amf_pointer = 0x21;
    in.allowed_s_nssai.sst = 1;
    in.allowed_s_nssai.sd = std::array<std::uint8_t, 3>{0x00, 0x00, 0x01};
    in.security_capabilities = *amf::ngap::ngap_security_capabilities({0xE0, 0xE0});
    for (std::size_t i = 0; i < in.kgnb.size(); ++i) {
        in.kgnb[i] = static_cast<std::uint8_t>(i);
    }
    in.nas_pdu = {0x7E, 0x02, 0x11, 0x22, 0x33, 0x44, 0x01, 0x42};
    const auto bytes = amf::ngap::encode_initial_context_setup_request(in);
    ASSERT_FALSE(bytes.empty());

    const auto summary = NgapTestGnb::summarize(bytes);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Initiating);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcInitialContextSetup);

    NgapTestGnb::InitialContextSetupRequestInfo out;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(bytes, out));
    EXPECT_EQ(out.amf_ue_id, 7u);
    EXPECT_EQ(out.ran_ue_id, 3u);
    EXPECT_EQ(out.plmn, (std::vector<std::uint8_t>{0x99, 0xF9, 0x07}));
    EXPECT_EQ(out.amf_region_id, (std::vector<std::uint8_t>{0xCA}));
    // BIT STRING (SIZE(10)) and (SIZE(6)): the value left-aligned in its octets.
    EXPECT_EQ(out.amf_set_id, (std::vector<std::uint8_t>{0xFF, 0xC0}));
    EXPECT_EQ(out.amf_pointer, (std::vector<std::uint8_t>{0x84}));
    EXPECT_EQ(out.sst, 1);
    ASSERT_TRUE(out.sd.has_value());
    EXPECT_EQ(*out.sd, (std::array<std::uint8_t, 3>{0x00, 0x00, 0x01}));
    EXPECT_EQ(out.nr_encryption, (std::vector<std::uint8_t>{0xC0, 0x00}));
    EXPECT_EQ(out.nr_integrity, (std::vector<std::uint8_t>{0xC0, 0x00}));
    EXPECT_EQ(out.security_key, std::vector<std::uint8_t>(in.kgnb.begin(), in.kgnb.end()));
    EXPECT_EQ(out.nas_pdu, in.nas_pdu);
    EXPECT_FALSE(out.has_ue_ambr);
    EXPECT_FALSE(out.has_pdu_session_list);

    // What the UE sees: the gNB passes the NAS-PDU through (8.3.1.2).
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(bytes, dl));
    EXPECT_TRUE(dl.from_initial_context_setup);
    EXPECT_FALSE(dl.from_pdu_session_resource_setup);
    EXPECT_EQ(dl.amf_ue_id, 7u);
    EXPECT_EQ(dl.nas_pdu, in.nas_pdu);
}

TEST(AmfInitialContextSetup, ResponseAndFailureAreDecodedWithTheirIdsAndCause) {
    const auto ok = amf::ngap::decode_initial_context_setup_outcome(
        NgapTestGnb::build_initial_context_setup_response(9, 4));
    ASSERT_TRUE(ok.has_value());
    EXPECT_TRUE(ok->success);
    EXPECT_EQ(ok->amf_ue_id, 9);
    EXPECT_EQ(ok->ran_ue_id, 4);
    EXPECT_TRUE(ok->cause.empty());

    const auto failed = amf::ngap::decode_initial_context_setup_outcome(
        NgapTestGnb::build_initial_context_setup_failure(9, 4, /*radio_network_cause=*/0));
    ASSERT_TRUE(failed.has_value());
    EXPECT_FALSE(failed->success);
    EXPECT_EQ(failed->amf_ue_id, 9);
    EXPECT_EQ(failed->ran_ue_id, 4);
    EXPECT_EQ(failed->cause, "radioNetwork/0");

    // An initiating message of procedure code 14 (the REQUEST itself) is not an outcome.
    amf::ngap::InitialContextSetupInput in;
    in.security_capabilities = *amf::ngap::ngap_security_capabilities({0xE0, 0xE0});
    EXPECT_FALSE(amf::ngap::decode_initial_context_setup_outcome(
                     amf::ngap::encode_initial_context_setup_request(in))
                     .has_value());
}

// ADR-0755, TS 38.413 9.2.2.1: an INITIAL CONTEXT SETUP REQUEST that re-activates user planes
// (TS 23.502 V19.9.0 4.2.3.2 step 12) carries the PDU Session Resource Setup Request List (id 71)
// -- per item the PDU session ID, its S-NSSAI and the SMF's transfer unchanged, no PDU Session
// NAS-PDU -- and the UE Aggregate Maximum Bit Rate its presence condition requires.
TEST(AmfInitialContextSetup, ReactivatingRequestCarriesTheSessionListAndTheUeAmbr) {
    amf::ngap::InitialContextSetupInput in;
    in.amf_ue_id = 9;
    in.ran_ue_id = 4;
    in.plmn = {0x99, 0xF9, 0x07};
    in.allowed_s_nssai.sst = 1;
    in.allowed_s_nssai.sd = std::array<std::uint8_t, 3>{0x00, 0x00, 0x01};
    in.security_capabilities = *amf::ngap::ngap_security_capabilities({0xE0, 0xE0});
    in.nas_pdu = {0x7E, 0x02, 0x11, 0x22, 0x33, 0x44, 0x05, 0x4E};

    NgapTestGnb::InitialContextSetupRequestInfo without;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(
        amf::ngap::encode_initial_context_setup_request(in), without));
    EXPECT_FALSE(without.has_ue_ambr);
    EXPECT_FALSE(without.has_pdu_session_list);

    amf::ngap::InitialContextSetupInput::PduSession five;
    five.pdu_session_id = 5;
    five.s_nssai.sst = 1;
    five.s_nssai.sd = std::array<std::uint8_t, 3>{0x00, 0x00, 0x01};
    five.setup_request_transfer = {0xDE, 0xAD, 0xBE, 0xEF, 0x05};
    amf::ngap::InitialContextSetupInput::PduSession seven;
    seven.pdu_session_id = 7;
    seven.s_nssai.sst = 2;
    seven.setup_request_transfer = {0x07};
    in.pdu_sessions = {five, seven};

    NgapTestGnb::InitialContextSetupRequestInfo out;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(
        amf::ngap::encode_initial_context_setup_request(in), out));
    EXPECT_TRUE(out.has_ue_ambr);
    ASSERT_EQ(out.pdu_sessions.size(), 2u);
    EXPECT_EQ(out.pdu_sessions[0].pdu_session_id, 5);
    EXPECT_EQ(out.pdu_sessions[0].sst, 1);
    EXPECT_EQ(out.pdu_sessions[0].sd, five.s_nssai.sd);
    EXPECT_FALSE(out.pdu_sessions[0].has_nas_pdu);
    EXPECT_EQ(out.pdu_sessions[0].setup_request_transfer, five.setup_request_transfer);
    EXPECT_EQ(out.pdu_sessions[1].pdu_session_id, 7);
    EXPECT_EQ(out.pdu_sessions[1].sst, 2);
    EXPECT_FALSE(out.pdu_sessions[1].sd.has_value());
    EXPECT_EQ(out.pdu_sessions[1].setup_request_transfer, seven.setup_request_transfer);
    EXPECT_EQ(out.nas_pdu, in.nas_pdu);
}

// ADR-0755, TS 38.413 9.2.2.2: the RESPONSE's PDU Session Resource Setup Response List (id 72)
// and Failed to Setup List (id 55) reach the AMF with their transfers, to go to the SMF.
TEST(AmfInitialContextSetup, ResponseSessionListsAreDecoded) {
    const auto bytes = NgapTestGnb::build_initial_context_setup_response(
        11, 6, {{5, {0x01, 0x02, 0x03}}}, {{6, {0x0A}}, {7, {0x0B, 0x0C}}});
    const auto outcome = amf::ngap::decode_initial_context_setup_outcome(bytes);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->success);
    ASSERT_EQ(outcome->setup.size(), 1u);
    EXPECT_EQ(outcome->setup[0].pdu_session_id, 5);
    EXPECT_EQ(outcome->setup[0].transfer, (std::vector<std::uint8_t>{0x01, 0x02, 0x03}));
    ASSERT_EQ(outcome->failed.size(), 2u);
    EXPECT_EQ(outcome->failed[0].pdu_session_id, 6);
    EXPECT_EQ(outcome->failed[1].pdu_session_id, 7);
    EXPECT_EQ(outcome->failed[1].transfer, (std::vector<std::uint8_t>{0x0B, 0x0C}));

    // Without the lists nothing is reported.
    const auto plain = amf::ngap::decode_initial_context_setup_outcome(
        NgapTestGnb::build_initial_context_setup_response(11, 6));
    ASSERT_TRUE(plain.has_value());
    EXPECT_TRUE(plain->setup.empty());
    EXPECT_TRUE(plain->failed.empty());
}
