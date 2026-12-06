// ADR-0745 phase 2: the AMF's PDU Session Resource Modify codec (nfs/amf/src/
// pdu_session_resource_modify.*), TS 38.413 8.2.3 / 9.2.1.5-9.2.1.6. Reference bytes from an
// independent ASN.1 APER encoder (pycrate 0.8.1, NGAP module, script in the ADR).

#include <string>

#include "pdu_session_resource_modify.hpp"

#include <gtest/gtest.h>

namespace {

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

} // namespace

TEST(AmfPduSessionResourceModify, RequestMatchesReferenceBytes) {
    amf::ngap::ModifyRequestInput in;
    in.amf_ue_id = 7;
    in.ran_ue_id = 3;
    in.pdu_session_id = 5;
    in.nas_pdu = {0x2E, 0x05, 0x00, 0xCB};
    in.modify_request_transfer = {0x00, 0x11};
    EXPECT_EQ(amf::ngap::encode_modify_request(in),
              from_hex("001a001e000003000a000200070055000200030040000b004005042e0500cb020011"));
}

TEST(AmfPduSessionResourceModify, ResponseSplitsModifiedAndFailedSessions) {
    const auto response = amf::ngap::decode_modify_response(
        from_hex("201a0023000004000a400200070055400200030041400600000502002200364006000006020033"));
    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->amf_ue_id, 7);
    EXPECT_EQ(response->ran_ue_id, 3);
    ASSERT_EQ(response->modified.size(), 1U);
    EXPECT_EQ(response->modified[0].pdu_session_id, 5);
    EXPECT_EQ(response->modified[0].transfer, (std::vector<std::uint8_t>{0x00, 0x22}));
    ASSERT_EQ(response->failed.size(), 1U);
    EXPECT_EQ(response->failed[0].pdu_session_id, 6);
    EXPECT_EQ(response->failed[0].transfer, (std::vector<std::uint8_t>{0x00, 0x33}));
}

TEST(AmfPduSessionResourceModify, OtherPdusAreNotAModifyResponse) {
    // The request itself (an initiatingMessage) is not a response.
    EXPECT_FALSE(
        amf::ngap::decode_modify_response(
            from_hex("001a001e000003000a000200070055000200030040000b004005042e0500cb020011"))
            .has_value());
    EXPECT_FALSE(amf::ngap::decode_modify_response({0xFF, 0x00}).has_value());
}
