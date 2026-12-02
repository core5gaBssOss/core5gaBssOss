// ADR-0655: SMF PDU session types IPv6 and IPv4v6 -- the requested type in the PDU SESSION
// ESTABLISHMENT REQUEST (TS 24.501 V19.8.0 8.3.1.1, 9.11.4.11), the selection on the DNN's pools
// (TS 23.501 V19.8.0 5.8.2.2.1, TS 24.501 6.4.1.3), the /64 prefix pool, and the Accept's Selected
// PDU session type, 5GSM cause and PDU address IE (TS 24.501 8.3.2.1, 9.11.4.10).

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "nas_5gsm_codec.hpp"
#include "pdu_session_type.hpp"
#include "ue_ip_pool.hpp"

#include <gtest/gtest.h>

namespace {

namespace nas = smf::nas5gsm;

std::vector<std::uint8_t> request_with(std::optional<std::uint8_t> type) {
    std::vector<std::uint8_t> p = {0x2e, 0x01, 0x07, 0xc1, 0xff, 0xff};
    if (type.has_value()) {
        p.push_back(static_cast<std::uint8_t>(0x90 | *type)); // IEI 9-, TV 1
    }
    p.push_back(0xa1); // SSC mode IE (IEI A-), SSC mode 1
    return p;
}

TEST(SmfPduSessionType, TheRequestedTypeIsDecodedFromTheFirstOptionalIe) {
    EXPECT_EQ(nas::decode_establishment_request(request_with(nas::kPduSessionTypeIpv4v6))
                  ->pdu_session_type,
              std::optional<std::uint8_t>(nas::kPduSessionTypeIpv4v6));
    EXPECT_EQ(
        nas::decode_establishment_request(request_with(nas::kPduSessionTypeIpv6))->pdu_session_type,
        std::optional<std::uint8_t>(nas::kPduSessionTypeIpv6));
    EXPECT_FALSE(
        nas::decode_establishment_request(request_with(std::nullopt))->pdu_session_type.has_value())
        << "an SSC mode IE (A-) is not a PDU session type";
}

TEST(SmfPduSessionType, Ipv4v6IsNarrowedToWhatTheDnnServesWithCause50Or51) {
    auto s = smf::select_pdu_session_type(nas::kPduSessionTypeIpv4v6, true, true);
    EXPECT_EQ(s.selected, nas::kPduSessionTypeIpv4v6);
    EXPECT_FALSE(s.accept_cause.has_value());
    s = smf::select_pdu_session_type(nas::kPduSessionTypeIpv4v6, true, false);
    EXPECT_EQ(s.selected, nas::kPduSessionTypeIpv4);
    EXPECT_EQ(s.accept_cause, std::optional<std::uint8_t>(50));
    s = smf::select_pdu_session_type(nas::kPduSessionTypeIpv4v6, false, true);
    EXPECT_EQ(s.selected, nas::kPduSessionTypeIpv6);
    EXPECT_EQ(s.accept_cause, std::optional<std::uint8_t>(51));
    EXPECT_FALSE(s.reject_cause.has_value());
}

TEST(SmfPduSessionType, ASingleVersionTheDnnDoesNotServeIsRejected) {
    EXPECT_EQ(smf::select_pdu_session_type(nas::kPduSessionTypeIpv6, true, false).reject_cause,
              std::optional<std::uint8_t>(50));
    EXPECT_EQ(smf::select_pdu_session_type(nas::kPduSessionTypeIpv4, false, true).reject_cause,
              std::optional<std::uint8_t>(51));
    EXPECT_FALSE(smf::select_pdu_session_type(nas::kPduSessionTypeIpv6, true, true)
                     .reject_cause.has_value());
    EXPECT_EQ(smf::select_pdu_session_type(0b101, true, true).reject_cause,
              std::optional<std::uint8_t>(28))
        << "Ethernet is not built: #28 unknown PDU session type";
    EXPECT_EQ(smf::select_pdu_session_type(std::nullopt, false, true).selected,
              nas::kPduSessionTypeIpv6);
    EXPECT_EQ(smf::select_pdu_session_type(std::nullopt, true, true).selected,
              nas::kPduSessionTypeIpv4);
}

TEST(SmfPduSessionType, ThePrefixPoolHandsOutSlash64sWithANonZeroInterfaceId) {
    smf::UeIpPool pool({}, {{"internet", "2001:db8:1::/63"}}); // two /64s
    EXPECT_TRUE(pool.has_ipv6("internet"));
    EXPECT_FALSE(pool.has_ipv4("internet"));
    const auto a = pool.allocate_ipv6("internet");
    const auto b = pool.allocate_ipv6("internet");
    ASSERT_TRUE(a.has_value() && b.has_value());
    EXPECT_EQ(smf::UeIpPool::ipv6_prefix_to_string(a->prefix), "2001:db8:1::/64");
    EXPECT_EQ(smf::UeIpPool::ipv6_prefix_to_string(b->prefix), "2001:db8:1:1::/64");
    EXPECT_EQ(a->interface_id, (std::array<std::uint8_t, 8>{0, 0, 0, 0, 0, 0, 0, 1}));
    EXPECT_FALSE(pool.allocate_ipv6("internet").has_value());
    pool.release_ipv6("internet", a->prefix);
    EXPECT_EQ(pool.allocate_ipv6("internet")->prefix, a->prefix);
    EXPECT_EQ(smf::UeIpPool::parse_ipv6_prefix("2001:db8:1:1::/64"), b->prefix);
    EXPECT_FALSE(smf::UeIpPool::parse_ipv6_prefix("2001:db8:1:1::/48").has_value());
    EXPECT_THROW(smf::UeIpPool({}, {{"internet", "2001:db8::/65"}}), std::invalid_argument);
    EXPECT_THROW(smf::UeIpPool({}, {{"internet", "not-a-prefix/48"}}), std::invalid_argument);
}

TEST(SmfPduSessionType, TheAcceptCarriesTheSelectedTypeCauseAndPduAddress) {
    const std::array<std::uint8_t, 8> iid{0, 0, 0, 0, 0, 0, 0, 1};
    nas::PduAddress v4v6;
    v4v6.pdu_session_type = nas::kPduSessionTypeIpv4v6;
    v4v6.ipv4 = std::array<std::uint8_t, 4>{10, 45, 0, 1};
    v4v6.ipv6_interface_id = iid;
    const auto accept =
        nas::encode_establishment_accept(5, 1, "100 Mbps", "100 Mbps", 9, v4v6, std::nullopt);
    EXPECT_EQ(accept.at(4), 0x13) << "SSC mode 1 | Selected PDU session type IPv4v6";
    // IEI 0x29, length 13, type 011, the interface identifier, then the IPv4 address.
    EXPECT_EQ(std::vector<std::uint8_t>(accept.end() - 15, accept.end()),
              (std::vector<std::uint8_t>{0x29, 13, 0x03, 0, 0, 0, 0, 0, 0, 0, 1, 10, 45, 0, 1}));

    nas::PduAddress v6;
    v6.pdu_session_type = nas::kPduSessionTypeIpv6;
    v6.ipv6_interface_id = iid;
    const auto narrowed = nas::encode_establishment_accept(5, 1, "100 Mbps", "100 Mbps", 9, v6, 51);
    EXPECT_EQ(narrowed.at(4), 0x12);
    // 5GSM cause (IEI 0x59, TV 2) comes before the PDU address (IEI 0x29, length 9, type 010).
    EXPECT_EQ(std::vector<std::uint8_t>(narrowed.end() - 13, narrowed.end()),
              (std::vector<std::uint8_t>{0x59, 51, 0x29, 9, 0x02, 0, 0, 0, 0, 0, 0, 0, 1}));
}

} // namespace
