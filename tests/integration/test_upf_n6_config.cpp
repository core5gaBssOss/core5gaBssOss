// ADR-0854: only checked values reach the UPF's `ip` commands for N6.
#include <nlohmann/json.hpp>

#include "n6_config.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

TEST(UpfN6Config, DefaultsApplyWithoutTheSetting) {
    const auto n6 = upf::parse_n6_config(json::object());
    ASSERT_TRUE(n6.has_value());
    EXPECT_EQ(n6->mtu, 1500);
    EXPECT_TRUE(n6->ue_pools.empty());
}

TEST(UpfN6Config, MtuAndPoolsAreRead) {
    const auto n6 = upf::parse_n6_config(
        {{"n6",
          {{"mtu", 1400}, {"ue_pools", {"10.45.0.0/16", "100.64.0.0/10", "2001:db8:45::/48"}}}}});
    ASSERT_TRUE(n6.has_value()) << n6.error();
    EXPECT_EQ(n6->mtu, 1400);
    EXPECT_EQ(n6->ue_pools.size(), 3u);
}

TEST(UpfN6Config, UnusableValuesAreRefused) {
    for (const int mtu : {1279, 9001}) {
        EXPECT_FALSE(upf::parse_n6_config({{"n6", {{"mtu", mtu}}}}).has_value()) << mtu;
    }
    for (const char* pool : {"10.45.0.0",
                             "10.45.0.1/16",
                             "0.0.0.0/0",
                             "10.45.0.0/33",
                             "10.45.0.0/16 dev eth0",
                             "10.45.0.0/16;id",
                             "$(id)/16",
                             "2001:db8:45::1/48",
                             "2001:db8:45:1::/65",
                             "::/0",
                             ""}) {
        EXPECT_FALSE(upf::parse_n6_config({{"n6", {{"ue_pools", {pool}}}}}).has_value()) << pool;
    }
    EXPECT_FALSE(upf::parse_n6_config({{"n6", {{"mtu", "big"}}}}).has_value());
}

TEST(UpfN6Config, BufferLimitsAreCheckedAndConverted) {
    const auto defaults = upf::parse_buffer_limits(json::object());
    ASSERT_TRUE(defaults.has_value());
    EXPECT_EQ(defaults->packets_per_session, 100u);
    const auto limits = upf::parse_buffer_limits(
        {{"dl_buffering",
          {{"total_megabytes", 2}, {"max_age_seconds", 5}, {"report_again_seconds", 0}}}});
    ASSERT_TRUE(limits.has_value()) << limits.error();
    EXPECT_EQ(limits->total_octets, 2u * 1024 * 1024);
    EXPECT_EQ(limits->max_age_ms, 5000u);
    EXPECT_EQ(limits->report_again_ms, 0u);
    EXPECT_FALSE(upf::parse_buffer_limits({{"dl_buffering", {{"packets_per_session", 0}}}}));
    EXPECT_FALSE(upf::parse_buffer_limits({{"dl_buffering", {{"max_age_seconds", -1}}}}));
    EXPECT_FALSE(upf::parse_buffer_limits({{"dl_buffering", {{"max_age_seconds", "x"}}}}));
}

TEST(UpfN6Config, TheN3ReceiveBufferIsCheckedAndHasADefault) {
    EXPECT_EQ(upf::parse_n3_receive_buffer(json::object()).value_or(0), 8192);
    EXPECT_EQ(upf::parse_n3_receive_buffer({{"n3_receive_buffer_kilobytes", 512}}).value_or(0),
              512);
    EXPECT_FALSE(upf::parse_n3_receive_buffer({{"n3_receive_buffer_kilobytes", 0}}));
    EXPECT_FALSE(upf::parse_n3_receive_buffer({{"n3_receive_buffer_kilobytes", 1048577}}));
    EXPECT_FALSE(upf::parse_n3_receive_buffer({{"n3_receive_buffer_kilobytes", "big"}}));
}

TEST(UpfN6Config, N3BindsToTheAdvertisedAddressUnlessAnotherIsSet) {
    constexpr std::array<std::uint8_t, 4> kAdvertised{192, 0, 2, 1};
    using Address = std::array<std::uint8_t, 4>;
    EXPECT_EQ(upf::parse_n3_bind_address(json::object(), kAdvertised).value_or(Address{}),
              kAdvertised);
    EXPECT_EQ(
        upf::parse_n3_bind_address({{"n3_bind_address", ""}}, kAdvertised).value_or(Address{}),
        kAdvertised);
    EXPECT_EQ(upf::parse_n3_bind_address({{"n3_bind_address", "10.0.0.7"}}, kAdvertised)
                  .value_or(Address{}),
              (Address{10, 0, 0, 7}));
    EXPECT_FALSE(upf::parse_n3_bind_address({{"n3_bind_address", "upf.example"}}, kAdvertised));
    EXPECT_FALSE(upf::parse_n3_bind_address({{"n3_bind_address", 7}}, kAdvertised));
}

} // namespace
