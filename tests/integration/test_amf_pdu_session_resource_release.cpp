// ADR-0872: the AMF's PDU Session Resource Release codec
// (nfs/amf/src/pdu_session_resource_release.*), TS 38.413 8.2.2 / 9.2.1.3-9.2.1.4. Reference bytes
// from an independent encoder (pycrate).

#include <string>

#include "pdu_session_resource_release.hpp"

#include <gtest/gtest.h>

namespace {

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

const char* const kCommand =
    "001c0021000004000a0002000700550002000300264005042e0500d3004f00050000050110";

} // namespace

TEST(AmfPduSessionResourceRelease, CommandMatchesReferenceBytes) {
    amf::ngap::ReleaseCommandInput in;
    in.amf_ue_id = 7;
    in.ran_ue_id = 3;
    in.pdu_session_id = 5;
    in.nas_pdu = {0x2E, 0x05, 0x00, 0xD3};
    in.release_command_transfer = amf::ngap::normal_release_transfer();
    EXPECT_EQ(in.release_command_transfer, from_hex("10"));
    EXPECT_EQ(amf::ngap::encode_release_command(in), from_hex(kCommand));
}

TEST(AmfPduSessionResourceRelease, ResponseNamesTheReleasedSessions) {
    const auto response = amf::ngap::decode_release_response(
        from_hex("201c0018000003000a40020007005540020003004640050000050100"));
    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->amf_ue_id, 7);
    EXPECT_EQ(response->ran_ue_id, 3);
    ASSERT_EQ(response->released.size(), 1U);
    EXPECT_EQ(response->released[0].pdu_session_id, 5);
    EXPECT_EQ(response->released[0].transfer, (std::vector<std::uint8_t>{0x00}));
    EXPECT_FALSE(amf::ngap::decode_release_response(from_hex(kCommand)).has_value());
    EXPECT_FALSE(amf::ngap::decode_release_response({0xFF, 0x00}).has_value());
}
