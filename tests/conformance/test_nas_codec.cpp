// Unit tests for nfs/amf/src/nas_codec.{hpp,cpp} -- the hand-rolled minimal NAS-5GS (TS 24.501)
// codec (see docs/DECISIONS.md ADR-0032). Byte layouts here mirror what real interop testing
// against UERANSIM's nr-gnb/nr-ue already confirmed correct (Stage 2/3 of the staged NGAP/NAS
// plan) -- these tests exist to catch regressions in that already-verified behavior
// deterministically, not to establish correctness from scratch (that was done empirically, per
// ADR-0031/ADR-0032's own methodology, real bytes/real peer, not assumed).

#include "aka_crypto/nas_security.hpp"
#include "nas_codec.hpp"

#include <gtest/gtest.h>

namespace {
// TS 24.501's NAS MAC construction prepends the 1-octet NAS sequence number (COUNT's low-order
// byte) to the transmitted bytes before computing the MAC -- confirmed against a real nr-ue build
// (UERANSIM's nas_enc::ComputeMac), see nfs/amf/src/nas_codec.cpp's encode_secured_downlink for
// the full citation. Test helper mirrors that exact construction so these hand-built "genuine
// message" vectors match what amf::nas's own encode/decode functions actually produce/expect.
uint32_t nia2_mac_with_seqno_prefix(const aka_crypto::NasIntKey& key,
                                    uint32_t count,
                                    uint8_t bearer,
                                    uint8_t direction,
                                    const std::vector<uint8_t>& wire_bytes) {
    std::vector<uint8_t> mac_input;
    mac_input.reserve(wire_bytes.size() + 1);
    mac_input.push_back(static_cast<uint8_t>(count & 0xff));
    mac_input.insert(mac_input.end(), wire_bytes.begin(), wire_bytes.end());
    return aka_crypto::nia2_mac(key, count, bearer, direction, mac_input);
}
} // namespace

TEST(NasCodec, DecodesRegistrationRequestNullSchemeSuci) {
    // imsi-999700000000001 (mcc=999, mnc=70, msin=0000000001), null protection scheme,
    // routing indicator "0000" -- same subscriber this project's own UDM/AUSF seed data and
    // simulators/ransim/config/ue.yaml use throughout.
    const std::vector<std::uint8_t> nas_pdu = {0x7e,
                                               0x00,
                                               0x41,
                                               0x00,
                                               0x00,
                                               0x0d,
                                               0x01,
                                               0x99,
                                               0xf9,
                                               0x07,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x00,
                                               0x10};

    const auto info = amf::nas::decode_registration_request(nas_pdu);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->supi, "suci-0-999-70-0000-0-0-0000000001");
}

// TS 24.501 table 9.11.3.4.1: a routing indicator of one to four digits, filled up with "1111".
TEST(NasCodec, TakesARoutingIndicatorOfOneToFourDigits) {
    const auto supi = [](std::uint8_t first, std::uint8_t second) {
        const auto info = amf::nas::decode_registration_request(
            {0x7e, 0x00, 0x41, 0x79, 0x00, 0x0d, 0x01, 0x99, 0xf9, 0x07, first, second,
             0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x2e, 0x02, 0x80, 0x20});
        return info.has_value() ? info->supi : "";
    };
    EXPECT_EQ(supi(0xf0, 0xff), "suci-0-999-70-0-0-0-0000000001");
    EXPECT_EQ(supi(0x21, 0xff), "suci-0-999-70-12-0-0-0000000001");
    EXPECT_EQ(supi(0x21, 0xf3), "suci-0-999-70-123-0-0-0000000001");
    EXPECT_EQ(supi(0x21, 0x43), "suci-0-999-70-1234-0-0-0000000001");
    EXPECT_EQ(supi(0xff, 0xff), "");
    EXPECT_EQ(supi(0xf1, 0xf3), "");
    EXPECT_EQ(supi(0xa1, 0xff), "");
}

TEST(NasCodec, RejectsNonRegistrationRequestMessageType) {
    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x00, 0x56, 0x00}; // AuthenticationRequest, not RR
    EXPECT_FALSE(amf::nas::decode_registration_request(nas_pdu).has_value());
}

TEST(NasCodec, RejectsAConcealedIdentityThatIsTooShort) {
    // Same as the accepted case, but protectionSchemeId=1 instead of 0: five octets are no scheme
    // output of profile A.
    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x00,
                                         0x41,
                                         0x00,
                                         0x00,
                                         0x0d,
                                         0x01,
                                         0x99,
                                         0xf9,
                                         0x07,
                                         0x00,
                                         0x00,
                                         0x01,
                                         0x00,
                                         0x00,
                                         0x00,
                                         0x00,
                                         0x00,
                                         0x10};
    EXPECT_FALSE(amf::nas::decode_registration_request(nas_pdu).has_value());
}

// ADR-1017: profile A and B go to the AUSF as they are (TS 29.571 SupiOrSuci).
TEST(NasCodec, TakesAConcealedIdentity) {
    for (const auto& [scheme, key] : {std::pair{1, 32}, std::pair{2, 33}}) {
        const std::vector<std::uint8_t> output(static_cast<std::size_t>(key + 5 + 8), 0xab);
        std::vector<std::uint8_t> pdu{0x7e, 0x00, 0x41, 0x79, 0x00};
        pdu.push_back(static_cast<std::uint8_t>(8 + output.size()));
        pdu.insert(pdu.end(), {0x01, 0x72, 0x24, 0x10, 0x21, 0xff});
        pdu.push_back(static_cast<std::uint8_t>(scheme));
        pdu.push_back(27);
        pdu.insert(pdu.end(), output.begin(), output.end());
        pdu.insert(pdu.end(), {0x2e, 0x02, 0x80, 0x20});
        const auto info = amf::nas::decode_registration_request(pdu);
        ASSERT_TRUE(info.has_value());
        std::string hex;
        for (std::size_t i = 0; i < output.size(); ++i) {
            hex += "ab";
        }
        EXPECT_EQ(info->supi, "suci-0-274-012-12-" + std::to_string(scheme) + "-27-" + hex);
        EXPECT_EQ(info->ue_security_capability, (std::vector<std::uint8_t>{0x80, 0x20}));
    }
}

TEST(NasCodec, EncodesAuthenticationRequestWithCorrectIeLayout) {
    std::array<std::uint8_t, 16> rand{};
    std::array<std::uint8_t, 16> autn{};
    for (std::size_t i = 0; i < 16; ++i) {
        rand[i] = static_cast<std::uint8_t>(i);
        autn[i] = static_cast<std::uint8_t>(0x10 + i);
    }

    const auto nas_pdu = amf::nas::encode_authentication_request(rand, autn, /*ngksi=*/0);

    // header(3) + ngksi(1) + abba(1+2) + rand IEI+16(no length octet -- Type-3, see ADR-0032) +
    // autn IEI+len+16(Type-4) = 3+1+3+17+18 = 42
    ASSERT_EQ(nas_pdu.size(), 42u);
    EXPECT_EQ(nas_pdu[0], 0x7e); // EPD
    EXPECT_EQ(nas_pdu[1], 0x00); // security header type
    EXPECT_EQ(nas_pdu[2], 0x56); // AUTHENTICATION_REQUEST
    EXPECT_EQ(nas_pdu[3], 0x00); // ngKSI (high nibble spare)
    EXPECT_EQ(nas_pdu[4], 0x02); // ABBA length
    EXPECT_EQ(nas_pdu[5], 0x00);
    EXPECT_EQ(nas_pdu[6], 0x00);
    EXPECT_EQ(nas_pdu[7], 0x21); // RAND IEI
    for (std::size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(nas_pdu[8 + i], rand[i]);
    }
    EXPECT_EQ(nas_pdu[24], 0x20); // AUTN IEI
    EXPECT_EQ(nas_pdu[25], 0x10); // AUTN length = 16
    for (std::size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(nas_pdu[26 + i], autn[i]);
    }
}

TEST(NasCodec, DecodesAuthenticationResponseResStar) {
    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x00, 0x57, 0x2d, 0x10};
    std::array<std::uint8_t, 16> expected_res_star{};
    for (std::size_t i = 0; i < 16; ++i) {
        expected_res_star[i] = static_cast<std::uint8_t>(i);
        nas_pdu.push_back(expected_res_star[i]);
    }

    const auto outcome = amf::nas::decode_authentication_outcome(nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->success);
    EXPECT_EQ(outcome->res_star, expected_res_star);
}

TEST(NasCodec, DecodesAuthenticationFailureWithAutsForSyncFailure) {
    // Same shape (mmCause=0x15 SYNCH_FAILURE, with AUTS) real UERANSIM nr-ue actually sends
    // against this project's currently-seeded test subscriber -- see docs/DECISIONS.md ADR-0032.
    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x00, 0x59, 0x15, 0x30, 0x0e};
    std::array<std::uint8_t, 14> expected_auts{};
    for (std::size_t i = 0; i < 14; ++i) {
        expected_auts[i] = static_cast<std::uint8_t>(0x50 + i);
        nas_pdu.push_back(expected_auts[i]);
    }

    const auto outcome = amf::nas::decode_authentication_outcome(nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->success);
    EXPECT_EQ(outcome->mm_cause, 0x15);
    ASSERT_TRUE(outcome->auts.has_value());
    EXPECT_EQ(*outcome->auts, expected_auts);
}

TEST(NasCodec, DecodesAuthenticationFailureWithoutAuts) {
    // mmCause=0x14 MAC_FAILURE has no AUTS (TS 24.501 -- AUTS only accompanies SYNCH_FAILURE).
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x00, 0x59, 0x14};

    const auto outcome = amf::nas::decode_authentication_outcome(nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->success);
    EXPECT_EQ(outcome->mm_cause, 0x14);
    EXPECT_FALSE(outcome->auts.has_value());
}

TEST(NasCodec, RejectsTruncatedAuthenticationResponse) {
    // Claims a 16-octet RES* but only provides 4 -- must be rejected, not read out of bounds.
    const std::vector<std::uint8_t> nas_pdu = {
        0x7e, 0x00, 0x57, 0x2d, 0x10, 0x01, 0x02, 0x03, 0x04};
    EXPECT_FALSE(amf::nas::decode_authentication_outcome(nas_pdu).has_value());
}

TEST(NasCodec, EncodesSecurityModeCommandWithCorrectEnvelopeAndInnerLayout) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x77);
    const std::vector<std::uint8_t> ue_sec_cap = {0xe0, 0x00}; // minimal 2-octet capability value

    const auto nas_pdu =
        amf::nas::encode_security_mode_command(knas_int, {}, ue_sec_cap, /*downlink_count=*/0);

    // outer(7: epd+sht+mac4+seqno) + inner(epd+sht+msgtype+algs+ngksi+caplen+2 = 8) = 15
    ASSERT_EQ(nas_pdu.size(), 15u);
    EXPECT_EQ(nas_pdu[0], 0x7e);
    EXPECT_EQ(nas_pdu[1], 0x03); // INTEGRITY_PROTECTED_WITH_NEW_SECURITY_CONTEXT
    EXPECT_EQ(nas_pdu[6], 0x00); // sequence number == downlink_count
    // Inner plaintext message starts at offset 7.
    EXPECT_EQ(nas_pdu[7], 0x7e);
    EXPECT_EQ(nas_pdu[8], 0x00);  // inner SHT: NOT_PROTECTED
    EXPECT_EQ(nas_pdu[9], 0x5d);  // SECURITY_MODE_COMMAND
    EXPECT_EQ(nas_pdu[10], 0x22); // (NEA2<<4)|NIA2 == 0x22
    EXPECT_EQ(nas_pdu[11], 0x00); // ngKSI: native, ksi=0
    EXPECT_EQ(nas_pdu[12], 0x02); // replayed UE security capability length
    EXPECT_EQ(nas_pdu[13], 0xe0);
    EXPECT_EQ(nas_pdu[14], 0x00);
}

TEST(NasCodec, DecodeSecurityModeCompleteAcceptsGenuineMessage) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x88);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x99);

    // Build a genuine SecurityModeComplete the way a real UE would: minimal inner plaintext (no
    // optional IEs), ciphered with 128-NEA2, MAC computed over the ciphertext with 128-NIA2 --
    // same construction amf::nas::decode_security_mode_complete is meant to accept.
    const std::vector<std::uint8_t> plain_inner = {0x7e, 0x00, 0x5e};
    const auto ciphered =
        aka_crypto::nea2_apply(knas_enc, /*count=*/0, /*bearer=*/1, /*direction=*/0, plain_inner);
    const auto mac =
        nia2_mac_with_seqno_prefix(knas_int, /*count=*/0, /*bearer=*/1, /*direction=*/0, ciphered);

    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x04,
                                         static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                         static_cast<std::uint8_t>(mac & 0xff),
                                         0x00};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    const auto outcome =
        amf::nas::decode_security_mode_complete(knas_int, knas_enc, /*uplink_count=*/0, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->mac_valid);
}

// TS 33.501 6.4.2.2, 6.4.3.1: the connection identifier is the BEARER, 2 for non-3GPP access.
TEST(NasCodec, AMessageOfTheOtherNasConnectionDoesNotVerify) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x88);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x99);
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, 0, /*bearer=*/2, 0, {0x7e, 0x00, 0x5e});
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, 0, /*bearer=*/2, 0, ciphered);
    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x04};
    for (int shift = 24; shift >= 0; shift -= 8) {
        nas_pdu.push_back(static_cast<std::uint8_t>(mac >> shift));
    }
    nas_pdu.push_back(0x00);
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    EXPECT_FALSE(
        amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, nas_pdu)->mac_valid);
    knas_int.nas_connection = knas_enc.nas_connection = 2;
    EXPECT_TRUE(amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, nas_pdu)->mac_valid);
}

TEST(NasCodec, DecodeSecurityModeCompleteRejectsTamperedMac) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0xaa);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0xbb);

    const std::vector<std::uint8_t> plain_inner = {0x7e, 0x00, 0x5e};
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, 0, 1, 0, plain_inner);

    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x04, 0xde, 0xad, 0xbe, 0xef, 0x00};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    const auto outcome = amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->mac_valid);
}

TEST(NasCodec, DecodeSecurityModeCompleteRejectsWrongSecurityHeaderType) {
    aka_crypto::NasIntKey knas_int{};
    aka_crypto::NasEncKey knas_enc{};
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x02, 0, 0, 0, 0, 0, 0xaa};
    EXPECT_FALSE(
        amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, nas_pdu).has_value());
}

TEST(NasCodec, DecodeSecurityModeCompleteRejectsTooShortMessage) {
    aka_crypto::NasIntKey knas_int{};
    aka_crypto::NasEncKey knas_enc{};
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x04, 0, 0, 0};
    EXPECT_FALSE(
        amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, nas_pdu).has_value());
}

TEST(NasCodec, EncodesRegistrationAcceptWithCorrectEnvelopeAndDecryptsToExpectedInner) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0xcc);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0xdd);

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real 5G-GUTI IE now
    // included -- real byte counts below were independently cross-checked against a genuine
    // UERANSIM interop run this same pass (AMF's own log: "RegistrationAccept (26 bytes,
    // tmsi=00000001)"), not just derived from this test's own math.
    const auto nas_pdu = amf::nas::encode_registration_accept(knas_int,
                                                              knas_enc,
                                                              /*downlink_count=*/1,
                                                              /*tmsi=*/0x00000001,
                                                              /*amf_region_id=*/0,
                                                              /*amf_set_id=*/0,
                                                              /*amf_pointer=*/0);

    // outer(7) + inner(epd+sht+msgtype+regResult-len+regResult-value=5 +
    // gutiIei+gutiLen(2)+gutiValue(11)=14) = 7+19 = 26.
    ASSERT_EQ(nas_pdu.size(), 26u);
    EXPECT_EQ(nas_pdu[0], 0x7e);
    EXPECT_EQ(nas_pdu[1], 0x02); // INTEGRITY_PROTECTED_AND_CIPHERED
    EXPECT_EQ(nas_pdu[6], 0x01); // sequence number == downlink_count

    const std::vector<std::uint8_t> ciphered(nas_pdu.begin() + 7, nas_pdu.end());
    const auto plain =
        aka_crypto::nea2_apply(knas_enc, /*count=*/1, /*bearer=*/1, /*direction=*/1, ciphered);
    ASSERT_EQ(plain.size(), 19u);
    EXPECT_EQ(plain[0], 0x7e);
    EXPECT_EQ(plain[1], 0x00);
    EXPECT_EQ(plain[2], 0x42); // REGISTRATION_ACCEPT
    EXPECT_EQ(plain[3], 0x01); // registrationResult IE length
    EXPECT_EQ(plain[4], 0x01); // smsOverNasAllowed=0 | registrationResult=THREEGPP_ACCESS(1)
    EXPECT_EQ(plain[5], 0x77); // GUTI IEI
    EXPECT_EQ(plain[6], 0x00); // length high byte
    EXPECT_EQ(plain[7], 0x0b); // length low byte = 11
    EXPECT_EQ(plain[8], 0xf2); // 5G-GUTI identity-type byte
    // plain[9..11] = PLMN (999/70), plain[12]=amfRegionId, plain[13..14]=amfSetId|amfPointer,
    // plain[15..18] = tmsi big-endian.
    EXPECT_EQ(plain[12], 0x00); // amf_region_id
    EXPECT_EQ(plain[15], 0x00);
    EXPECT_EQ(plain[16], 0x00);
    EXPECT_EQ(plain[17], 0x00);
    EXPECT_EQ(plain[18], 0x01); // tmsi = 1
}

TEST(NasCodec, DecodeRegistrationCompleteAcceptsGenuineMessage) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0xee);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0xff);

    const std::vector<std::uint8_t> plain_inner = {
        0x7e, 0x00, 0x43}; // REGISTRATION_COMPLETE, no IEs
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, /*count=*/1, 1, 0, plain_inner);
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, /*count=*/1, 1, 0, ciphered);

    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x02,
                                         static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                         static_cast<std::uint8_t>(mac & 0xff),
                                         0x01};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    const auto outcome =
        amf::nas::decode_registration_complete(knas_int, knas_enc, /*uplink_count=*/1, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->mac_valid);
}

TEST(NasCodec, DecodeRegistrationCompleteRejectsTamperedMac) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x12);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x34);

    const std::vector<std::uint8_t> plain_inner = {0x7e, 0x00, 0x43};
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, 1, 1, 0, plain_inner);

    std::vector<std::uint8_t> nas_pdu = {0x7e, 0x02, 0xba, 0xad, 0xf0, 0x0d, 0x01};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    const auto outcome = amf::nas::decode_registration_complete(knas_int, knas_enc, 1, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->mac_valid);
}

TEST(NasCodec, DecodeRegistrationCompleteRejectsWrongSecurityHeaderType) {
    aka_crypto::NasIntKey knas_int{};
    aka_crypto::NasEncKey knas_enc{};
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x03, 0, 0, 0, 0, 0, 0xaa};
    EXPECT_FALSE(
        amf::nas::decode_registration_complete(knas_int, knas_enc, 1, nas_pdu).has_value());
}

namespace {

// Builds a genuine secured UlNasTransport the way a real UE establishing a PDU session would --
// same construction pattern as DecodeSecurityModeCompleteAcceptsGenuineMessage/
// DecodeRegistrationCompleteAcceptsGenuineMessage, but with UlNasTransport's own inner layout
// (payloadContainerType, an opaque payloadContainer standing in for the real 5GSM message this
// project deliberately never decodes, then pduSessionId/requestType/sNssai/dnn -- the exact IE
// order simulators/ransim/vendor/UERANSIM/src/ue/nas/sm/transport.cpp sends).
std::vector<std::uint8_t> build_ul_nas_transport(const aka_crypto::NasIntKey& knas_int,
                                                 const aka_crypto::NasEncKey& knas_enc,
                                                 std::uint32_t uplink_count) {
    std::vector<std::uint8_t> plain_inner = {
        0x7e, 0x00, 0x67,                   // EPD, inner SHT=NOT_PROTECTED, UL_NAS_TRANSPORT
        0x01,                               // payloadContainerType: N1_SM_INFORMATION
        0x00, 0x03, 0xaa, 0xbb, 0xcc,       // payloadContainer: opaque 3-byte stand-in 5GSM message
        0x12, 0x01,                         // pduSessionId IEI + value=1
        0x81,                               // requestType: IEI nibble 0x8 | INITIAL_REQUEST(1)
        0x22, 0x04, 0x01, 0x00, 0x00, 0x01, // sNssai IEI + len=4 + sst=1 + sd=000001
        0x25, 0x09, 0x08, 'i',  'n',  't',
        'e',  'r',  'n',  'e',  't', // dnn IEI + len + label("internet")
    };

    const auto ciphered = aka_crypto::nea2_apply(knas_enc, uplink_count, 1, 0, plain_inner);
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, uplink_count, 1, 0, ciphered);

    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x02,
                                         static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                         static_cast<std::uint8_t>(mac & 0xff),
                                         static_cast<std::uint8_t>(uplink_count & 0xff)};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());
    return nas_pdu;
}

} // namespace

TEST(NasCodec, DecodeUlNasTransportExtractsPduSessionIdSnssaiAndDnn) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x21);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x43);

    const auto nas_pdu = build_ul_nas_transport(knas_int, knas_enc, /*uplink_count=*/2);

    const auto outcome = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 2, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->mac_valid);
    EXPECT_EQ(outcome->pdu_session_id, 1);
    ASSERT_TRUE(outcome->dnn.has_value());
    EXPECT_EQ(*outcome->dnn, "internet");
    ASSERT_TRUE(outcome->snssai_sst.has_value());
    EXPECT_EQ(*outcome->snssai_sst, 1);
    ASSERT_TRUE(outcome->snssai_sd.has_value());
    const std::array<std::uint8_t, 3> expected_sd{0x00, 0x00, 0x01};
    EXPECT_EQ(*outcome->snssai_sd, expected_sd);
    // ADR-0038: the opaque payload container bytes are now captured verbatim, not just skipped.
    const std::vector<std::uint8_t> expected_container = {0xaa, 0xbb, 0xcc};
    EXPECT_EQ(outcome->payload_container, expected_container);
}

TEST(NasCodec, DecodeUlNasTransportRejectsTamperedMac) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x55);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x66);

    auto nas_pdu = build_ul_nas_transport(knas_int, knas_enc, 2);
    nas_pdu[2] ^= 0xff; // flip a MAC byte

    const auto outcome = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 2, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->mac_valid);
}

// ADR-0749, TS 24.501 V19.8.0 4.4.3.1: the sequence number part of the estimated COUNT is the
// received one; the overflow counter keeps the estimate at or above the next expected COUNT.
TEST(NasCodec, EstimatedUplinkCountTakesTheReceivedSequenceNumber) {
    EXPECT_EQ(amf::nas::estimate_uplink_count(2, 2), 2U);
    EXPECT_EQ(amf::nas::estimate_uplink_count(2, 7), 7U);            // the UE is 5 messages ahead
    EXPECT_EQ(amf::nas::estimate_uplink_count(0x1fe, 0x03), 0x203U); // wrap: overflow + 1
    EXPECT_EQ(amf::nas::estimate_uplink_count(5, 4), 0x104U); // never below the next expected
}

// The failure the 2026-12-06 end-to-end run hit: the UE sent messages the AMF never counted (its
// PDU session retries), so the next message carries a higher sequence number than the AMF's
// counter. It verifies against the estimated COUNT, and the outcome reports that COUNT.
TEST(NasCodec, DecodeUlNasTransportVerifiesAMessageAheadOfTheStoredCount) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x21);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x43);
    const auto nas_pdu = build_ul_nas_transport(knas_int, knas_enc, /*uplink_count=*/9);
    const auto outcome = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 3, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->mac_valid);
    EXPECT_EQ(outcome->uplink_count, 9U);
    ASSERT_TRUE(outcome->dnn.has_value());
    EXPECT_EQ(*outcome->dnn, "internet"); // deciphered with the estimated COUNT too
}

// TS 24.501 4.4.3.2: a COUNT is accepted at most once. Once COUNT 9 was accepted (next expected
// 10), the same message replayed is estimated at 0x109 and its MAC no longer verifies.
TEST(NasCodec, DecodeUlNasTransportRejectsAReplayedMessage) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x21);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x43);
    const auto nas_pdu = build_ul_nas_transport(knas_int, knas_enc, 9);
    const auto outcome = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 10, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->mac_valid);
}

TEST(NasCodec, DecodeUlNasTransportRejectsNonN1SmPayloadContainerType) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x77);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x88);

    std::vector<std::uint8_t> plain_inner = {
        0x7e, 0x00, 0x67, 0x03 /* LPP: neither N1 SM nor (ADR-0486) SMS */, 0x00, 0x00};
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, 2, 1, 0, plain_inner);
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, 2, 1, 0, ciphered);
    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x02,
                                         static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                         static_cast<std::uint8_t>(mac & 0xff),
                                         0x02};
    nas_pdu.insert(nas_pdu.end(), ciphered.begin(), ciphered.end());

    const auto outcome = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 2, nas_pdu);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_FALSE(outcome->mac_valid);
}

TEST(NasCodec, DecodeUlNasTransportRejectsWrongSecurityHeaderType) {
    aka_crypto::NasIntKey knas_int{};
    aka_crypto::NasEncKey knas_enc{};
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x03, 0, 0, 0, 0, 0x02, 0xaa};
    EXPECT_FALSE(amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 2, nas_pdu).has_value());
}

// ADR-0038: encode_dl_nas_transport is AMF's delivery vehicle for SMF's real PDU Session
// Establishment Accept (Namf_Communication N1N2MessageTransfer). Verified end-to-end against a
// real nr-ue (docs/DECISIONS.md ADR-0038); this test locks the byte layout down deterministically.
TEST(NasCodec, EncodesDlNasTransportWithCorrectEnvelopeAndDecryptsToExpectedInner) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x55);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x66);

    const std::vector<std::uint8_t> n1_sm_container = {0xde, 0xad, 0xbe, 0xef};
    const auto nas_pdu = amf::nas::encode_dl_nas_transport(knas_int,
                                                           knas_enc,
                                                           /*downlink_count=*/2,
                                                           /*pdu_session_id=*/1,
                                                           n1_sm_container);

    // outer(7) + inner(epd+sht+msgtype+payloadContainerType+containerLen(2)+container(4)+
    // pduSessionIdIEI+pduSessionId = 3+1+2+4+2 = 12) = 19
    ASSERT_EQ(nas_pdu.size(), 19u);
    EXPECT_EQ(nas_pdu[0], 0x7e);
    EXPECT_EQ(nas_pdu[1], 0x02); // INTEGRITY_PROTECTED_AND_CIPHERED
    EXPECT_EQ(nas_pdu[6], 0x02); // sequence number == downlink_count

    const std::vector<std::uint8_t> ciphered(nas_pdu.begin() + 7, nas_pdu.end());
    const auto plain =
        aka_crypto::nea2_apply(knas_enc, /*count=*/2, /*bearer=*/1, /*direction=*/1, ciphered);
    ASSERT_EQ(plain.size(), 12u);
    EXPECT_EQ(plain[0], 0x7e);
    EXPECT_EQ(plain[1], 0x00);
    EXPECT_EQ(plain[2], 0x68); // DL_NAS_TRANSPORT
    EXPECT_EQ(plain[3], 0x01); // payloadContainerType: N1_SM_INFORMATION
    EXPECT_EQ(plain[4], 0x00);
    EXPECT_EQ(plain[5], 0x04); // payloadContainer length = 4
    const std::vector<std::uint8_t> container(plain.begin() + 6, plain.begin() + 10);
    EXPECT_EQ(container, n1_sm_container);
    EXPECT_EQ(plain[10], 0x12); // pduSessionId IEI
    EXPECT_EQ(plain[11], 0x01); // pduSessionId value
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real ServiceRequest/
// ServiceAccept/ServiceReject coverage. The core registration flow this whole file already
// tests (RegistrationAccept-with-GUTI, RegistrationComplete's own new uplink_count=1 slot) was
// separately verified against a real interoperating UERANSIM nr-ue this same pass (real log:
// "Sending Registration Complete" / AMF's own "RegistrationComplete verified OK") -- these tests
// cover the ServiceRequest-specific codec paths that same interop run could not naturally
// exercise (UERANSIM has no CLI trigger for a real idle-UE-initiated ServiceRequest without also
// implementing NGAP UEContextRelease, a separate, already-tracked gap).

// Hand-builds a genuine ServiceRequest wire PDU the same way a real UE's
// simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's own ServiceRequest::onBuild would --
// mirrors this file's own established "build a real message by hand, assert the codec accepts
// it" convention (see DecodeRegistrationCompleteAcceptsGenuineMessage above).
std::vector<std::uint8_t>
build_genuine_service_request(const aka_crypto::NasIntKey& knas_int,
                              uint32_t uplink_count,
                              uint8_t service_type,
                              uint8_t ngksi,
                              uint32_t tmsi,
                              std::optional<uint16_t> uplink_data_status) {
    std::vector<std::uint8_t> plain_inner = {0x7e, 0x00, 0x4c}; // SERVICE_REQUEST
    plain_inner.push_back(static_cast<std::uint8_t>((service_type << 4) | (ngksi & 0x0F)));
    plain_inner.push_back(0x00);
    plain_inner.push_back(0x07); // TMSI IE length (real bug found via this test: 7 bytes, not 6)
    plain_inner.push_back(0xF4); // identity type: TMSI
    plain_inner.push_back(0x00); // amfSetId>>2
    plain_inner.push_back(0x00); // amfSetId&3<<6 | amfPointer
    plain_inner.push_back(static_cast<std::uint8_t>((tmsi >> 24) & 0xFF));
    plain_inner.push_back(static_cast<std::uint8_t>((tmsi >> 16) & 0xFF));
    plain_inner.push_back(static_cast<std::uint8_t>((tmsi >> 8) & 0xFF));
    plain_inner.push_back(static_cast<std::uint8_t>(tmsi & 0xFF));
    if (uplink_data_status.has_value()) {
        plain_inner.push_back(0x40); // uplinkDataStatus IEI
        plain_inner.push_back(0x02); // length
        plain_inner.push_back(static_cast<std::uint8_t>(*uplink_data_status & 0xFF));
        plain_inner.push_back(static_cast<std::uint8_t>((*uplink_data_status >> 8) & 0xFF));
    }

    // ServiceRequest is integrity-protected but NEVER ciphered (TS 24.501 §4.4.4.3) -- wire_inner
    // == plain_inner, matching decode_service_request's own real, load-bearing assumption.
    const auto mac = nia2_mac_with_seqno_prefix(
        knas_int, uplink_count, /*bearer=*/1, /*direction=*/0, plain_inner);
    std::vector<std::uint8_t> nas_pdu = {0x7e,
                                         0x01, // INTEGRITY_PROTECTED (never ciphered)
                                         static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                         static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                         static_cast<std::uint8_t>(mac & 0xff),
                                         static_cast<std::uint8_t>(uplink_count & 0xff)};
    nas_pdu.insert(nas_pdu.end(), plain_inner.begin(), plain_inner.end());
    return nas_pdu;
}

TEST(NasCodec, PeekServiceRequestTmsiExtractsTmsiWithoutAnyKey) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x11);
    const auto nas_pdu = build_genuine_service_request(knas_int,
                                                       /*uplink_count=*/0,
                                                       /*service_type=*/1,
                                                       /*ngksi=*/0,
                                                       /*tmsi=*/0x12345678,
                                                       std::nullopt);

    // Real, load-bearing property under test: no key is needed to read the TMSI, since
    // ServiceRequest is never ciphered.
    const auto tmsi = amf::nas::peek_service_request_tmsi(nas_pdu);
    ASSERT_TRUE(tmsi.has_value());
    EXPECT_EQ(*tmsi, 0x12345678u);
}

TEST(NasCodec, PeekServiceRequestTmsiRejectsWrongSecurityHeaderType) {
    const std::vector<std::uint8_t> nas_pdu = {0x7e, 0x02, 0, 0, 0, 0, 0x00, 0x7e, 0x00, 0x4c};
    EXPECT_FALSE(amf::nas::peek_service_request_tmsi(nas_pdu).has_value());
}

TEST(NasCodec, DecodeServiceRequestAcceptsGenuineMessageAndExtractsFields) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x22);
    const auto nas_pdu = build_genuine_service_request(knas_int,
                                                       /*uplink_count=*/3,
                                                       /*service_type=*/1 /* DATA */,
                                                       /*ngksi=*/0,
                                                       /*tmsi=*/0x00000001,
                                                       /*uplink_data_status=*/0x0002);

    const auto info = amf::nas::decode_service_request(knas_int, {}, /*uplink_count=*/3, nas_pdu);
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->mac_valid);
    EXPECT_EQ(info->service_type, 1);
    EXPECT_EQ(info->ngksi, 0);
    ASSERT_TRUE(info->uplink_data_status.has_value());
    EXPECT_EQ(*info->uplink_data_status, 0x0002);
    EXPECT_FALSE(info->pdu_session_status.has_value());
}

TEST(NasCodec, DecodeServiceRequestRejectsTamperedMac) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x33);
    auto nas_pdu = build_genuine_service_request(knas_int, 0, 1, 0, 0x00000001, std::nullopt);
    nas_pdu[2] ^= 0xFF; // tamper the MAC

    const auto info = amf::nas::decode_service_request(knas_int, {}, 0, nas_pdu);
    ASSERT_TRUE(info.has_value());
    EXPECT_FALSE(info->mac_valid);
}

TEST(NasCodec, EncodesServiceAcceptWithCorrectEnvelopeAndDecryptsToExpectedInner) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x44);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x55);

    const auto nas_pdu = amf::nas::encode_service_accept(
        knas_int, knas_enc, /*downlink_count=*/5, /*pdu_session_status=*/0x0002);

    // outer(7) + inner(epd+sht+msgtype=3 + pduSessionStatusIei+len+2bytes=4) = 7+7 = 14
    ASSERT_EQ(nas_pdu.size(), 14u);
    EXPECT_EQ(nas_pdu[0], 0x7e);
    EXPECT_EQ(nas_pdu[1], 0x02); // INTEGRITY_PROTECTED_AND_CIPHERED
    EXPECT_EQ(nas_pdu[6], 0x05); // sequence number == downlink_count

    const std::vector<std::uint8_t> ciphered(nas_pdu.begin() + 7, nas_pdu.end());
    const auto plain =
        aka_crypto::nea2_apply(knas_enc, /*count=*/5, /*bearer=*/1, /*direction=*/1, ciphered);
    ASSERT_EQ(plain.size(), 7u);
    EXPECT_EQ(plain[0], 0x7e);
    EXPECT_EQ(plain[1], 0x00);
    EXPECT_EQ(plain[2], 0x4e); // SERVICE_ACCEPT
    EXPECT_EQ(plain[3], 0x50); // pduSessionStatus IEI
    EXPECT_EQ(plain[4], 0x02); // length
    EXPECT_EQ(plain[5], 0x02); // bitmap low byte
    EXPECT_EQ(plain[6], 0x00); // bitmap high byte
}

// ADR-0755, TS 24.501 V19.8.0 4.4.6 b) 1) and 8.2.16.5: a UE with a security context sends the
// non-cleartext Uplink data status and PDU session status inside the NAS message container, whose
// value part (the entire SERVICE REQUEST) is ciphered with this message's NAS COUNT.
TEST(NasCodecServiceRequest, DecodeDeciphersTheNasMessageContainerWithTheMessagesCount) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x61);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x62);
    constexpr std::uint32_t kCount = 4;
    // Cleartext part: header, service type DATA (1) | ngKSI 0, 5G-S-TMSI (9.11.3.4, length 7).
    const std::vector<std::uint8_t> cleartext{
        0x7e, 0x00, 0x4c, 0x10, 0x00, 0x07, 0xF4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
    auto whole = cleartext;
    whole.insert(whole.end(), {0x40, 0x02, 0x20, 0x00, 0x50, 0x02, 0x20, 0x00}); // PSI 5 in each
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, kCount, 1, 0, whole);
    auto inner = cleartext;
    inner.push_back(0x71);
    inner.push_back(static_cast<std::uint8_t>(ciphered.size() >> 8));
    inner.push_back(static_cast<std::uint8_t>(ciphered.size()));
    inner.insert(inner.end(), ciphered.begin(), ciphered.end());
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, kCount, 1, 0, inner);
    std::vector<std::uint8_t> pdu{0x7e,
                                  0x01,
                                  static_cast<std::uint8_t>(mac >> 24),
                                  static_cast<std::uint8_t>(mac >> 16),
                                  static_cast<std::uint8_t>(mac >> 8),
                                  static_cast<std::uint8_t>(mac),
                                  static_cast<std::uint8_t>(kCount)};
    pdu.insert(pdu.end(), inner.begin(), inner.end());

    EXPECT_EQ(amf::nas::peek_service_request_tmsi(pdu), std::optional<std::uint32_t>{1u});
    const auto info = amf::nas::decode_service_request(knas_int, knas_enc, kCount, pdu);
    ASSERT_TRUE(info.has_value());
    ASSERT_TRUE(info->mac_valid);
    EXPECT_TRUE(info->nas_message_container_present);
    EXPECT_EQ(info->service_type, 1);
    EXPECT_EQ(info->uplink_data_status, std::optional<std::uint16_t>{0x0020});
    EXPECT_EQ(info->pdu_session_status, std::optional<std::uint16_t>{0x0020});

    // Deciphered with the wrong key the container is no SERVICE REQUEST: refused.
    aka_crypto::NasEncKey wrong{};
    wrong.fill(0x63);
    const auto bad = amf::nas::decode_service_request(knas_int, wrong, kCount, pdu);
    ASSERT_TRUE(bad.has_value());
    EXPECT_FALSE(bad->mac_valid);
}

// ADR-0755, TS 24.501 V19.8.0 8.2.17.3 and table 8.2.17.1.1: PDU session reactivation result
// (IEI 0x26) after the PDU session status; a 1 bit is a session not re-established (9.11.3.42).
TEST(NasCodecServiceRequest, ServiceAcceptCarriesTheReactivationResultAfterTheStatus) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x64);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x65);
    const auto nas_pdu = amf::nas::encode_service_accept(knas_int,
                                                         knas_enc,
                                                         /*downlink_count=*/6,
                                                         /*pdu_session_status=*/0x0060,
                                                         /*reactivation_result=*/0x0040);
    ASSERT_EQ(nas_pdu.size(), 18u);
    const std::vector<std::uint8_t> ciphered(nas_pdu.begin() + 7, nas_pdu.end());
    const auto plain = aka_crypto::nea2_apply(knas_enc, 6, 1, 1, ciphered);
    EXPECT_EQ(plain,
              (std::vector<std::uint8_t>{
                  0x7e, 0x00, 0x4e, 0x50, 0x02, 0x60, 0x00, 0x26, 0x02, 0x40, 0x00}));
}

TEST(NasCodec, EncodesServiceRejectPlainWithCorrectEnvelope) {
    const auto nas_pdu = amf::nas::encode_service_reject_plain(0x09);
    ASSERT_EQ(nas_pdu.size(), 4u);
    EXPECT_EQ(nas_pdu[0], 0x7e);
    EXPECT_EQ(nas_pdu[1], 0x00); // plain, unprotected
    EXPECT_EQ(nas_pdu[2], 0x4d); // SERVICE_REJECT
    EXPECT_EQ(nas_pdu[3], 0x09); // mmCause
}

// ADR-0486: TS 24.501 §8.2.6 / §9.11.3.9A -- "SMS requested" (5GS update type, IEI 0x53, octet 3
// bit 1) is found past the UE security capability and past Type-1, TV-7 and TLV-E optional IEs.
TEST(NasCodec, DecodesSmsRequestedPastMixedFormatOptionalIes) {
    std::vector<std::uint8_t> base = {0x7e,
                                      0x00,
                                      0x41,
                                      0x00,
                                      0x00,
                                      0x0d,
                                      0x01,
                                      0x99,
                                      0xf9,
                                      0x07,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x00,
                                      0x10};
    auto with = [&](std::vector<std::uint8_t> tail) {
        auto p = base;
        p.insert(p.end(), tail.begin(), tail.end());
        return amf::nas::decode_registration_request(p);
    };
    const auto none = with({});
    ASSERT_TRUE(none.has_value());
    EXPECT_FALSE(none->sms_requested); // IE absent: not requested

    const auto requested = with({
        0x2E, 0x02, 0xF0, 0xF0,                   // UE security capability (TLV)
        0x52, 0x99, 0xF9, 0x07, 0x00, 0x00, 0x01, // Last visited registered TAI (TV, 7)
        0xB1,                                     // MICO indication (Type-1)
        0x77, 0x00, 0x02, 0xF2, 0x00,             // Additional GUTI (TLV-E, shortened)
        0x53, 0x01, 0x01,                         // 5GS update type: SMS requested
    });
    ASSERT_TRUE(requested.has_value());
    EXPECT_TRUE(requested->sms_requested);
    EXPECT_EQ(requested->ue_security_capability, (std::vector<std::uint8_t>{0xF0, 0xF0}));

    const auto not_supported = with({0x53, 0x01, 0x02}); // NG-RAN-RCU only, SMS bit 0
    ASSERT_TRUE(not_supported.has_value());
    EXPECT_FALSE(not_supported->sms_requested);
}

// TS 24.501 §9.11.3.6: SMS allowed is octet 3 bit 4.
TEST(NasCodec, RegistrationAcceptCarriesSmsAllowedOnlyWhenAsked) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0xcc);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0xdd);
    for (const bool allowed : {false, true}) {
        const auto nas_pdu =
            amf::nas::encode_registration_accept(knas_int, knas_enc, 1, 1, 0, 0, 0, allowed);
        const std::vector<std::uint8_t> ciphered(nas_pdu.begin() + 7, nas_pdu.end());
        const auto plain = aka_crypto::nea2_apply(knas_enc, 1, 1, 1, ciphered);
        EXPECT_EQ(plain[4], allowed ? 0x09 : 0x01);
    }
}

// ADR-0818: 5GS network feature support (TS 24.501 V19.8.0 9.11.3.5, IEI 0x21) with IMS-VoPS-3GPP
// (octet 3, bit 1), between the TAI list and the PDU session status (table 8.2.7.1.1). Absent when
// the operator does not offer IMS voice: 8.2.7.8 reads that as all bits zero.
TEST(NasCodec, RegistrationAcceptCarriesImsVoiceOverPsOnlyWhenSupported) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x31);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x32);
    const auto tail = [&](bool vops) {
        amf::nas::RegistrationAcceptExtras extras;
        extras.ims_vops_3gpp = vops;
        extras.pdu_session_status = 0x0020;
        const auto pdu =
            amf::nas::encode_registration_accept(knas_int, knas_enc, 1, 1, 0, 0, 0, false, extras);
        const std::vector<std::uint8_t> ciphered(pdu.begin() + 7, pdu.end());
        const auto plain = aka_crypto::nea2_apply(knas_enc, 1, 1, 1, ciphered);
        return std::vector<std::uint8_t>(plain.begin() + 19, plain.end());
    };
    EXPECT_EQ(tail(true), (std::vector<std::uint8_t>{0x21, 0x01, 0x01, 0x50, 0x02, 0x20, 0x00}));
    EXPECT_EQ(tail(false), (std::vector<std::uint8_t>{0x50, 0x02, 0x20, 0x00}));
}

// ADR-0486: payload container type SMS (TS 24.501 §9.11.3.40, value 2) is decoded and reported;
// a DL NAS TRANSPORT built for SMS carries type 2 and no PDU session ID IE.
TEST(NasCodec, UlNasTransportSmsDecodesAndDlNasTransportSmsEncodes) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x21);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x43);
    const std::vector<std::uint8_t> inner = {0x7e, 0x00, 0x67, 0x02, 0x00, 0x02, 0x89, 0x04};
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, 5, 1, 0, inner);
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, 5, 1, 0, ciphered);
    std::vector<std::uint8_t> pdu = {0x7e,
                                     0x02,
                                     static_cast<std::uint8_t>((mac >> 24) & 0xff),
                                     static_cast<std::uint8_t>((mac >> 16) & 0xff),
                                     static_cast<std::uint8_t>((mac >> 8) & 0xff),
                                     static_cast<std::uint8_t>(mac & 0xff),
                                     0x05};
    pdu.insert(pdu.end(), ciphered.begin(), ciphered.end());
    const auto ul = amf::nas::decode_ul_nas_transport(knas_int, knas_enc, 5, pdu);
    ASSERT_TRUE(ul.has_value());
    EXPECT_TRUE(ul->mac_valid);
    EXPECT_EQ(ul->payload_container_type, 0x02);
    EXPECT_EQ(ul->payload_container, (std::vector<std::uint8_t>{0x89, 0x04}));

    const auto dl = amf::nas::encode_dl_nas_transport_sms(knas_int, knas_enc, 4, {0xB9, 0x04});
    const std::vector<std::uint8_t> dl_ciphered(dl.begin() + 7, dl.end());
    const auto plain = aka_crypto::nea2_apply(knas_enc, 4, 1, 1, dl_ciphered);
    EXPECT_EQ(plain, (std::vector<std::uint8_t>{0x7e, 0x00, 0x68, 0x02, 0x00, 0x02, 0xB9, 0x04}));
}

// ADR-0754: the mobility and periodic registration update's REGISTRATION REQUEST (TS 24.501
// V19.8.0 8.2.6, 4.4.6 b)): integrity protected (security header type 1), not ciphered, identified
// by 5G-GUTI. Built by hand from the spec layout, independently of the codec.
namespace {

constexpr std::array<std::uint8_t, 3> kLabPlmn{0x99, 0xF9, 0x07}; // MCC 999, MNC 70

std::vector<std::uint8_t> guti_registration_cleartext(std::uint8_t registration_type,
                                                      std::uint8_t ngksi,
                                                      std::uint32_t tmsi) {
    std::vector<std::uint8_t> m{
        0x7e, 0x00, 0x41, static_cast<std::uint8_t>((ngksi << 4) | registration_type)};
    // 5GS mobile identity, 5G-GUTI (9.11.3.4): length 11; 0xF2; PLMN; AMF Region ID 0x02;
    // AMF Set ID 0x005 (10 bits) | AMF Pointer 0x03 (6 bits) = 0x01 0x43; 5G-TMSI.
    m.insert(m.end(), {0x00, 0x0B, 0xF2, kLabPlmn[0], kLabPlmn[1], kLabPlmn[2], 0x02, 0x01, 0x43});
    m.push_back(static_cast<std::uint8_t>(tmsi >> 24));
    m.push_back(static_cast<std::uint8_t>(tmsi >> 16));
    m.push_back(static_cast<std::uint8_t>(tmsi >> 8));
    m.push_back(static_cast<std::uint8_t>(tmsi));
    m.insert(m.end(), {0x2E, 0x02, 0xE0, 0xE0}); // UE security capability (cleartext)
    return m;
}

std::vector<std::uint8_t> seal_integrity_only(const aka_crypto::NasIntKey& knas_int,
                                              std::uint32_t count,
                                              const std::vector<std::uint8_t>& inner) {
    const auto mac = nia2_mac_with_seqno_prefix(knas_int, count, 1, 0, inner);
    std::vector<std::uint8_t> out{0x7e,
                                  0x01,
                                  static_cast<std::uint8_t>(mac >> 24),
                                  static_cast<std::uint8_t>(mac >> 16),
                                  static_cast<std::uint8_t>(mac >> 8),
                                  static_cast<std::uint8_t>(mac),
                                  static_cast<std::uint8_t>(count & 0xFF)};
    out.insert(out.end(), inner.begin(), inner.end());
    return out;
}

} // namespace

TEST(NasCodecRegistrationUpdate, PeekReadsTypeNgksiAndTheWholeGutiWithoutAKey) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x41);
    const auto pdu =
        seal_integrity_only(knas_int, 4, guti_registration_cleartext(0b010, 0, 0xA1B2C3D4));
    const auto peek = amf::nas::peek_guti_registration_request(pdu);
    ASSERT_TRUE(peek.has_value());
    EXPECT_EQ(peek->registration_type, amf::nas::kRegistrationTypeMobilityUpdating);
    EXPECT_EQ(peek->ngksi, 0);
    EXPECT_EQ(peek->plmn, kLabPlmn);
    EXPECT_EQ(peek->amf_region_id, 0x02);
    EXPECT_EQ(peek->amf_set_id, 0x005);
    EXPECT_EQ(peek->amf_pointer, 0x03);
    EXPECT_EQ(peek->tmsi, 0xA1B2C3D4u);
    // The SUCI decoder still refuses it, so the two paths cannot both claim a message.
    EXPECT_FALSE(amf::nas::decode_registration_request(pdu).has_value());
}

TEST(NasCodecRegistrationUpdate, PeekRefusesASuciRegistrationAndAServiceRequest) {
    // A plain SUCI registration (security header type 0) is not a registration update.
    const std::vector<std::uint8_t> suci_plain{0x7e, 0x00, 0x41, 0x71, 0x00, 0x0d, 0x01};
    EXPECT_FALSE(amf::nas::peek_guti_registration_request(suci_plain).has_value());
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x42);
    const auto service_request =
        build_genuine_service_request(knas_int, 0, 1, 0, 0x00000001, std::nullopt);
    EXPECT_FALSE(amf::nas::peek_guti_registration_request(service_request).has_value());
}

TEST(NasCodecRegistrationUpdate, DecodeVerifiesTheMacOfAPeriodicUpdateWithoutAContainer) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x43);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x44);
    const auto pdu =
        seal_integrity_only(knas_int, 7, guti_registration_cleartext(0b011, 0, 0x00000009));
    const auto info = amf::nas::decode_guti_registration_request(knas_int, knas_enc, 7, pdu);
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->mac_valid);
    EXPECT_EQ(info->uplink_count, 7u);
    EXPECT_EQ(info->cleartext.registration_type, amf::nas::kRegistrationTypePeriodicUpdating);
    EXPECT_FALSE(info->nas_message_container_present);
    EXPECT_FALSE(info->uplink_data_status.has_value());
    EXPECT_EQ(info->ue_security_capability, (std::vector<std::uint8_t>{0xE0, 0xE0}));
}

TEST(NasCodecRegistrationUpdate, DecodeDeciphersTheNasMessageContainerWithTheMessagesCount) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x45);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x46);
    constexpr std::uint32_t kCount = 3;
    // 4.4.6 b) 1): the entire message, with the non-cleartext Uplink data status (0x40) and PDU
    // session status (0x50) -- PSI 5 in each (octet 3 bit 6 = 0x20) -- in a container whose value
    // part is ciphered with this message's NAS COUNT (4.4.3.4).
    auto whole = guti_registration_cleartext(0b010, 0, 0x00000005);
    whole.insert(whole.end(), {0x40, 0x02, 0x20, 0x00, 0x50, 0x02, 0x20, 0x00});
    const auto ciphered = aka_crypto::nea2_apply(knas_enc, kCount, 1, 0, whole);
    auto inner = guti_registration_cleartext(0b010, 0, 0x00000005);
    inner.push_back(0x71);
    inner.push_back(static_cast<std::uint8_t>(ciphered.size() >> 8));
    inner.push_back(static_cast<std::uint8_t>(ciphered.size()));
    inner.insert(inner.end(), ciphered.begin(), ciphered.end());
    const auto pdu = seal_integrity_only(knas_int, kCount, inner);

    const auto info = amf::nas::decode_guti_registration_request(knas_int, knas_enc, kCount, pdu);
    ASSERT_TRUE(info.has_value());
    ASSERT_TRUE(info->mac_valid);
    EXPECT_TRUE(info->nas_message_container_present);
    ASSERT_TRUE(info->uplink_data_status.has_value());
    EXPECT_EQ(*info->uplink_data_status, 0x0020);
    ASSERT_TRUE(info->pdu_session_status.has_value());
    EXPECT_EQ(*info->pdu_session_status, 0x0020);

    // Deciphered with the wrong key, the container is not a REGISTRATION REQUEST: refused.
    aka_crypto::NasEncKey wrong{};
    wrong.fill(0x47);
    const auto bad = amf::nas::decode_guti_registration_request(knas_int, wrong, kCount, pdu);
    ASSERT_TRUE(bad.has_value());
    EXPECT_FALSE(bad->mac_valid);
}

TEST(NasCodecRegistrationUpdate, DecodeRejectsATamperedMac) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x48);
    auto pdu = seal_integrity_only(knas_int, 2, guti_registration_cleartext(0b010, 0, 1));
    pdu[3] ^= 0x01;
    const auto info = amf::nas::decode_guti_registration_request(knas_int, {}, 2, pdu);
    ASSERT_TRUE(info.has_value());
    EXPECT_FALSE(info->mac_valid);
}

TEST(NasCodecRegistrationUpdate, AcceptCarriesTaiListPduSessionStatusAndReactivationResult) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x49);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x4A);
    amf::nas::RegistrationAcceptExtras extras;
    extras.tai = amf::nas::TrackingAreaIdentity{kLabPlmn, {0x00, 0x00, 0x01}};
    extras.pdu_session_status = 0x0020;
    extras.pdu_session_reactivation_result = 0x0020;
    extras.t3512 = 0x21;
    const auto pdu = amf::nas::encode_registration_accept(
        knas_int, knas_enc, 5, 0x00000002, 0, 0, 0, false, extras);
    const std::vector<std::uint8_t> ciphered(pdu.begin() + 7, pdu.end());
    const auto plain = aka_crypto::nea2_apply(knas_enc, 5, 1, 1, ciphered);
    // 19 octets up to the end of the 5G-GUTI (see the test above), then table 8.2.7.1.1's order.
    const std::vector<std::uint8_t> expected_tail{0x54, 0x07, 0x00, 0x99, 0xF9, 0x07, 0x00, 0x00,
                                                  0x01, // TAI list: type 00, 1 element
                                                  0x50, 0x02, 0x20,
                                                  0x00, // PDU session status: PSI 5
                                                  0x26, 0x02, 0x20,
                                                  0x00, // reactivation result: PSI 5 failed
                                                  0x5E, 0x01, 0x21}; // T3512: once 1 hour
    ASSERT_EQ(plain.size(), 19u + expected_tail.size());
    EXPECT_EQ(std::vector<std::uint8_t>(plain.begin() + 19, plain.end()), expected_tail);
}

TEST(NasCodecRegistrationUpdate, AcceptWithoutExtrasIsUnchanged) {
    aka_crypto::NasIntKey knas_int{};
    aka_crypto::NasEncKey knas_enc{};
    EXPECT_EQ(amf::nas::encode_registration_accept(knas_int, knas_enc, 1, 1, 0, 0, 0).size(), 26u);
}

TEST(NasCodecRegistrationUpdate, PlainRegistrationRejectCarriesTheCause) {
    EXPECT_EQ(amf::nas::encode_registration_reject_plain(0x09),
              (std::vector<std::uint8_t>{0x7e, 0x00, 0x44, 0x09}));
}

// ADR-0871: the requested NSSAI arrives in the SECURITY MODE COMPLETE's NAS message container (TS
// 24.501 4.4.6) in each length of 9.11.2.8, and a malformed one counts as none.
TEST(NasCodec, SecurityModeCompleteCarriesTheRequestedNssai) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x31);
    aka_crypto::NasEncKey knas_enc{};
    knas_enc.fill(0x32);
    const auto requested = [&](const std::vector<std::uint8_t>& nssai) {
        std::vector<std::uint8_t> request{0x7E, 0x00, 0x41, 0x71, 0x00, 0x02, 0x01, 0x02};
        request.insert(request.end(), {0x10, 0x01, 0x00, 0x2F}); // 5GMM capability, then the IE
        request.push_back(static_cast<std::uint8_t>(nssai.size()));
        request.insert(request.end(), nssai.begin(), nssai.end());
        // An IMEISV (0x77, TLV-E) first.
        std::vector<std::uint8_t> inner{0x7E, 0x00, 0x5E, 0x77, 0x00, 0x01, 0xAA, 0x71, 0x00};
        inner.push_back(static_cast<std::uint8_t>(request.size()));
        inner.insert(inner.end(), request.begin(), request.end());
        const auto ciphered = aka_crypto::nea2_apply(knas_enc, 0, 1, 0, inner);
        std::vector<std::uint8_t> covered{0x00};
        covered.insert(covered.end(), ciphered.begin(), ciphered.end());
        const auto mac = aka_crypto::nas_mac(knas_int, 0, 1, 0, covered);
        std::vector<std::uint8_t> pdu{0x7E, 0x04};
        for (const int shift : {24, 16, 8, 0}) {
            pdu.push_back(static_cast<std::uint8_t>(mac >> shift));
        }
        pdu.insert(pdu.end(), covered.begin(), covered.end());
        const auto out = amf::nas::decode_security_mode_complete(knas_int, knas_enc, 0, pdu);
        EXPECT_TRUE(out.has_value() && out->mac_valid);
        return out->requested_nssai;
    };
    using Sd = std::array<std::uint8_t, 3>;
    EXPECT_EQ(
        requested({1, 1, 2, 2, 9, 4, 3, 0, 0, 1, 5, 4, 0, 0, 2, 9, 8, 5, 0, 0, 3, 9, 0, 0, 9}),
        (amf::Nssai{{1, std::nullopt},
                    {2, std::nullopt},
                    {3, Sd{0, 0, 1}},
                    {4, Sd{0, 0, 2}},
                    {5, Sd{0, 0, 3}}}));
    EXPECT_EQ(requested({3, 1, 0, 0}), std::nullopt);
    EXPECT_EQ(requested({4, 1, 0}), std::nullopt);
}

// ADR-0908: EAP over NAS, and a SUPI that is a NAI (TS 24.501 figure 9.11.3.4.4, TS 23.003 28.7.3).
namespace {

std::vector<std::uint8_t> registration_as(std::uint8_t identity, const std::string& nai) {
    std::vector<std::uint8_t> out{0x7e, 0x00, 0x41, 0x71, 0x00};
    out.push_back(static_cast<std::uint8_t>(nai.size() + 1));
    out.push_back(identity);
    out.insert(out.end(), nai.begin(), nai.end());
    out.insert(out.end(), {0x10, 0x02, 0x00, 0x40, 0x2e, 0x02, 0xe0, 0xe0});
    return out;
}

} // namespace

TEST(NasCodec, ReadsTheSuciOfANai) {
    const auto user = amf::nas::decode_registration_request(
        registration_as(0x11, "type1.rid678.schid0.useriduser17@example.com"));
    ASSERT_TRUE(user.has_value());
    EXPECT_EQ(user->supi, "suci-1-example.com-678-0-0-user17");
    EXPECT_EQ(user->ue_security_capability, (std::vector<std::uint8_t>{0xe0, 0xe0}));
    EXPECT_TRUE(user->slice_authentication);
    // TS 23.003 2.2B: the two forms of an anonymous SUCI.
    const auto anonymous = amf::nas::decode_registration_request(
        registration_as(0x11, "type1.rid678.schid0.useridanonymous@example.com"));
    ASSERT_TRUE(anonymous.has_value());
    EXPECT_EQ(anonymous->supi, "suci-1-example.com-678-0-0-anonymous");
    const auto empty = amf::nas::decode_registration_request(
        registration_as(0x11, "type1.rid678.schid0.userid@example.com"));
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(empty->supi, "suci-1-example.com-678-0-0-");
}

TEST(NasCodec, TakesAConcealedNai) {
    const std::string ecc(64, 'a'), mac(16, 'c');
    const auto info = amf::nas::decode_registration_request(registration_as(
        0x11, "type1.rid678.schid1.hnkey27.ecckey" + ecc + ".cip12ef.mac" + mac + "@example.com"));
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->supi, "suci-1-example.com-678-1-27-" + ecc + "12ef" + mac);
}

TEST(NasCodec, ANaiItCannotReadIsNoRegistration) {
    for (const char* nai : {"type1.rid678.schid1.hnkey27.ecckey00.cip00.mac00@example.com",
                            "type1.rid67890.schid0.useriduser17@example.com",
                            "type1.rid.schid0.useriduser17@example.com",
                            "type1.rid6a.schid0.useriduser17@example.com",
                            "type1.rid678.schid0.useriduser17@",
                            "type1.rid678.schid0.useriduser17",
                            "type1.rid678.schid0.user@example.com",
                            "type1.rid678.schid0.useriduser 17@example.com",
                            "user17@example.com"}) {
        EXPECT_FALSE(amf::nas::decode_registration_request(registration_as(0x11, nai))) << nai;
    }
    // A GCI (SUPI format 2) is not one.
    EXPECT_FALSE(amf::nas::decode_registration_request(
        registration_as(0x21, "type1.rid678.schid0.useriduser17@example.com")));
}

TEST(NasCodec, CarriesEapMessages) {
    const std::vector<std::uint8_t> request{1, 5, 0, 6, 13, 0x20};
    EXPECT_EQ(
        amf::nas::encode_authentication_request(request, 0),
        (std::vector<std::uint8_t>{0x7e, 0, 0x56, 0, 2, 0, 0, 0x78, 0, 6, 1, 5, 0, 6, 13, 0x20}));
    EXPECT_EQ(amf::nas::encode_authentication_reject({4, 5, 0, 4}),
              (std::vector<std::uint8_t>{0x7e, 0, 0x58, 0x78, 0, 4, 4, 5, 0, 4}));
    EXPECT_EQ(amf::nas::encode_authentication_reject({}),
              (std::vector<std::uint8_t>{0x7e, 0, 0x58}));

    const auto answer =
        amf::nas::decode_authentication_outcome({0x7e, 0, 0x57, 0x78, 0, 6, 2, 5, 0, 6, 13, 0});
    ASSERT_TRUE(answer.has_value());
    EXPECT_TRUE(answer->success);
    EXPECT_EQ(answer->eap, (std::vector<std::uint8_t>{2, 5, 0, 6, 13, 0}));
    // Longer than the message, and shorter than an EAP header.
    EXPECT_FALSE(amf::nas::decode_authentication_outcome({0x7e, 0, 0x57, 0x78, 0, 7, 2, 5, 0, 6}));
    EXPECT_FALSE(amf::nas::decode_authentication_outcome({0x7e, 0, 0x57, 0x78, 0, 2, 2, 5}));
    EXPECT_FALSE(amf::nas::decode_authentication_outcome({0x7e, 0, 0x57, 0x78, 0}));
}

TEST(NasCodec, TheEapSuccessGoesWithTheAbbaInTheSecurityModeCommand) {
    aka_crypto::NasIntKey knas_int{};
    knas_int.fill(0x77);
    const auto nas = amf::nas::encode_security_mode_command(
        knas_int, {}, {0xe0, 0xe0}, 0, /*request_imeisv=*/true, {3, 5, 0, 4});
    const std::vector<std::uint8_t> end(nas.begin() + 15, nas.end());
    EXPECT_EQ(end, (std::vector<std::uint8_t>{0xe1, 0x78, 0, 4, 3, 5, 0, 4, 0x38, 2, 0, 0}));
}

// ADR-0960: the message a phone sent after it had signed off, and its identity in place of the
// 5G-GUTI.
TEST(NasCodecRegistration, OneWithA5gGutiGetsTheNameOfTheIdentityResponse) {
    using Bytes = std::vector<std::uint8_t>;
    const Bytes request{0x7e, 0x00, 0x41, 0x79, 0x00, 0x0b, 0xf2, 0x99, 0xf9, 0x07, 0x00, 0x00,
                        0x00, 0x00, 0x00, 0x02, 0xab, 0x2e, 0x04, 0xf0, 0xf0, 0xf0, 0xf0};
    const auto unnamed = amf::nas::peek_unnamed_registration(request);
    ASSERT_TRUE(unnamed.has_value());
    EXPECT_EQ(unnamed->cleartext.tmsi, 0x2abU);
    EXPECT_EQ(unnamed->cleartext.registration_type, amf::nas::kRegistrationTypeInitial);
    EXPECT_FALSE(unnamed->was_protected);
    EXPECT_EQ(amf::nas::encode_identity_request(), (Bytes{0x7e, 0x00, 0x5b, 0x01}));

    // SUCI of imsi-999700000000301, null scheme.
    const Bytes suci{
        0x00, 0x0d, 0x01, 0x99, 0xf9, 0x07, 0xf0, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x10};
    Bytes response{0x7e, 0x00, 0x5c};
    response.insert(response.end(), suci.begin(), suci.end());
    Bytes checked{0x7e, 0x01, 1, 2, 3, 4, 5}; // integrity protected
    checked.insert(checked.end(), response.begin(), response.end());
    for (const auto& answer : {response, checked}) {
        const auto named = amf::nas::name_registration(unnamed->message, answer);
        ASSERT_TRUE(named.has_value());
        const auto info = amf::nas::decode_registration_request(*named);
        ASSERT_TRUE(info.has_value());
        EXPECT_EQ(info->supi, "suci-0-999-70-0-0-0-0000000301");
        EXPECT_EQ(info->ue_security_capability, (Bytes{0xf0, 0xf0, 0xf0, 0xf0}));
    }
    for (std::size_t length = 0; length < response.size(); ++length) {
        EXPECT_FALSE(
            amf::nas::name_registration(
                unnamed->message,
                Bytes(response.begin(), response.begin() + static_cast<std::ptrdiff_t>(length)))
                .has_value());
    }
    EXPECT_FALSE(amf::nas::name_registration(unnamed->message, request).has_value());
}
