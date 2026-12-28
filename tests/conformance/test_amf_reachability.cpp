// ADR-0960: phones that have fallen silent (TS 24.501 V19.8.0 5.3.7).
#include "../../nfs/amf/src/reachability.hpp"

#include <gtest/gtest.h>

using amf::Access;
using amf::IdlePhones;
using nlohmann::json;
using namespace std::chrono_literals;

TEST(AmfReachability, TheOctetOfAGprsTimer3) {
    // TS 24.008 V19.5.0 table 10.5.163a: bits 6 to 8 are the unit.
    EXPECT_EQ(amf::gprs_timer_3(1h), 0b000'00110); // 6 x 10 minutes
    EXPECT_EQ(amf::gprs_timer_3(2s), 0b011'00001);
    EXPECT_EQ(amf::gprs_timer_3(62s), 0b011'11111);
    EXPECT_EQ(amf::gprs_timer_3(90s), 0b100'00011);
    EXPECT_EQ(amf::gprs_timer_3(31min), 0b101'11111);
    EXPECT_EQ(amf::gprs_timer_3(7h), 0b001'00111);
    EXPECT_EQ(amf::gprs_timer_3(320h), 0b110'00001);
    EXPECT_FALSE(amf::gprs_timer_3(54min).has_value());
    EXPECT_FALSE(amf::gprs_timer_3(1s).has_value());
    EXPECT_FALSE(amf::gprs_timer_3(0s).has_value());
}

TEST(AmfReachability, TheSetting) {
    EXPECT_FALSE(amf::parse_reachability(json::object())->enabled);
    const auto good = amf::parse_reachability({{"enabled", true}, {"t3512_s", 600}});
    ASSERT_TRUE(good.has_value());
    // 5.3.7: both timers are by default 4 minutes greater than T3512.
    EXPECT_EQ(good->silence(Access::ThreeGpp), 14min + 14min);
    EXPECT_EQ(good->silence(Access::NonThreeGpp), 58min);
    for (const auto& wrong : {json{{"enabled", true}, {"t3512_s", 3240}},
                              json{{"t3512_s", 0}},
                              json{{"t3512_s", "600"}},
                              json{{"mobile_reachable_extra_s", 0}},
                              json{{"t3512", 600}},
                              json::array()}) {
        EXPECT_FALSE(amf::parse_reachability(wrong).has_value()) << wrong;
    }
}

TEST(AmfReachability, OnlyPhonesThatStayAwayAreSilent) {
    amf::ReachabilitySettings settings;
    settings.t3512 = 10s;
    settings.mobile_reachable_extra = 2s;
    settings.implicit_deregistration = 3s;
    settings.non_3gpp_implicit_deregistration = 5s;
    IdlePhones phones(settings);
    const auto start = IdlePhones::Clock::now();
    using Names = std::vector<std::string>;

    phones.lost_connection("a", Access::ThreeGpp, start);
    phones.lost_connection("b", Access::ThreeGpp, start);
    phones.lost_connection("c", Access::ThreeGpp, start + 1s);
    phones.lost_connection("wifi", Access::NonThreeGpp, start + 2s);
    phones.has_connection("b");
    phones.has_connection("never seen");
    EXPECT_EQ(phones.silent(start + 6s, 10), Names{});
    EXPECT_EQ(phones.silent(start + 7s, 10), Names{"wifi"});
    EXPECT_EQ(phones.silent(start + 14s, 10), Names{});
    // "a" was here again: its time starts anew.
    phones.lost_connection("a", Access::ThreeGpp, start + 14s);
    EXPECT_EQ(phones.silent(start + 16s, 10), Names{"c"});
    EXPECT_EQ(phones.size(), 1U);
    phones.lost_connection("d", Access::ThreeGpp, start + 15s);
    EXPECT_EQ(phones.silent(start + 60s, 1), Names{"a"});
    EXPECT_EQ(phones.silent(start + 60s, 1), Names{"d"});
    EXPECT_EQ(phones.size(), 0U);
}
