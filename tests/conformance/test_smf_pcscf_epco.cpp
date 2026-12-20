// ADR-0818: P-CSCF address delivery (TS 23.501 V19.8.0 5.16.3.4) in the Extended protocol
// configuration options IE of the PDU SESSION ESTABLISHMENT REQUEST and ACCEPT (TS 24.501 V19.8.0
// 8.3.1.1, 8.3.2.1, 9.11.4.6; TS 24.008 V19.5.0 10.5.6.3, 10.5.6.3A).

#include <nlohmann/json.hpp>

#include <cstdint>
#include <stdexcept>
#include <vector>

#include "epco.hpp"

#include <gtest/gtest.h>

namespace {

using Bytes = std::vector<std::uint8_t>;

// EPD, PDU session ID 1, PTI 7, message type, integrity protection maximum data rate.
Bytes request(const Bytes& optional_ies) {
    Bytes p = {0x2e, 0x01, 0x07, 0xc1, 0xff, 0xff};
    p.insert(p.end(), optional_ies.begin(), optional_ies.end());
    return p;
}

TEST(SmfPcscfEpco, TheRequestIsFoundBehindEveryIeFormat) {
    // Session type (TV 1), SSC mode (TV 1), 5GSM capability (TLV), max packet filters (TV 3),
    // always-on (TV 1), then EPCO: DNS Server IPv4 Address Request, P-CSCF IPv4 Address Request.
    EXPECT_TRUE(smf::epco::requests_pcscf_ipv4(request({0x91,
                                                        0xa1,
                                                        0x28,
                                                        0x01,
                                                        0x00,
                                                        0x55,
                                                        0x00,
                                                        0x20,
                                                        0xb1,
                                                        0x7b,
                                                        0x00,
                                                        0x07,
                                                        0x80,
                                                        0x00,
                                                        0x0d,
                                                        0x00,
                                                        0x00,
                                                        0x0c,
                                                        0x00})));
}

TEST(SmfPcscfEpco, OnlyTheIpv4RequestContainerCounts) {
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(request({0x91, 0xa1})));
    // P-CSCF IPv6 Address Request (0001H) alone.
    EXPECT_FALSE(
        smf::epco::requests_pcscf_ipv4(request({0x7b, 0x00, 0x04, 0x80, 0x00, 0x01, 0x00})));
    // 000CH inside another container's contents is data, not a container.
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(
        request({0x7b, 0x00, 0x07, 0x80, 0x00, 0x02, 0x03, 0x00, 0x0c, 0x00})));
}

TEST(SmfPcscfEpco, TwoOctetLengthContainersAreSkippedWhole) {
    // 0041H, Service-level-AA container: two length octets in the MS to network direction.
    EXPECT_TRUE(smf::epco::requests_pcscf_ipv4(
        request({0x7b, 0x00, 0x0a, 0x80, 0x00, 0x41, 0x00, 0x02, 0xaa, 0xbb, 0x00, 0x0c, 0x00})));
    // 0023H is a support indicator with ONE length octet in this direction.
    EXPECT_TRUE(smf::epco::requests_pcscf_ipv4(
        request({0x7b, 0x00, 0x07, 0x80, 0x00, 0x23, 0x00, 0x00, 0x0c, 0x00})));
}

TEST(SmfPcscfEpco, MalformedOptionalPartsAreNoRequest) {
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4({}));
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(request({0x7b})));
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(request({0x7b, 0x00, 0x40, 0x80, 0x00, 0x0c})));
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(request({0x7b, 0x00, 0x00})));
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(request({0x28, 0xff})));
    // A container that claims more octets than the IE has ends the scan.
    EXPECT_FALSE(smf::epco::requests_pcscf_ipv4(
        request({0x7b, 0x00, 0x07, 0x80, 0x00, 0x0d, 0x40, 0x00, 0x0c, 0x00})));
}

TEST(SmfPcscfEpco, OneContainerPerAddressIsAppended) {
    Bytes accept = {0xde, 0xad};
    smf::epco::append_pcscf_ipv4(accept, {{10, 46, 0, 1}, {10, 46, 0, 2}});
    const Bytes expected = {0xde, 0xad, 0x7b, 0x00, 0x0f, 0x80, 0x00, 0x0c, 0x04, 10,
                            46,   0,    1,    0x00, 0x0c, 0x04, 10,   46,   0,    2};
    EXPECT_EQ(accept, expected);
    Bytes untouched = {0x01};
    smf::epco::append_pcscf_ipv4(untouched, {});
    EXPECT_EQ(untouched, Bytes{0x01});
}

TEST(SmfPcscfEpco, TheConfigurationIsCheckedAtStartup) {
    using nlohmann::json;
    EXPECT_TRUE(smf::epco::parse_config(json::object()).ipv4_addresses.empty());
    const auto ok = smf::epco::parse_config(
        json{{"pcscf", {{"dnn", "ims"}, {"ipv4_addresses", {"10.46.0.1"}}}}});
    EXPECT_EQ(ok.dnn, "ims");
    ASSERT_EQ(ok.ipv4_addresses.size(), 1U);
    EXPECT_THROW(
        smf::epco::parse_config(json{{"pcscf", {{"dnn", "ims"}, {"ipv4_addresses", {"10.46.0"}}}}}),
        std::invalid_argument);
    EXPECT_THROW(smf::epco::parse_config(json{{"pcscf", {{"ipv4_addresses", {"10.46.0.1"}}}}}),
                 std::invalid_argument);
    EXPECT_THROW(
        smf::epco::parse_config(json{
            {"pcscf",
             {{"dnn", "ims"}, {"ipv4_addresses", {"1.1.1.1", "1.1.1.2", "1.1.1.3", "1.1.1.4"}}}}}),
        std::invalid_argument);
}

} // namespace
