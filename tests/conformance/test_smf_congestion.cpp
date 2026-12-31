// ADR-0939: session management congestion control at the SMF (TS 23.501 5.19.7.3, 5.19.7.4).

#include "congestion.hpp"
#include "ee_relay.hpp"
#include "nas_5gsm_codec.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using smf::congestion::Control;

const json kSlice{{"sst", 1}, {"sd", "000001"}};

Control control(const json& limits) {
    return Control(*smf::congestion::parse_limits({{"congestion_control", limits}}),
                   [](std::int64_t from, std::int64_t) { return from; });
}

json limit(json what, int sessions, int from = 60, int to = 120) {
    what["sessions_per_minute"] = sessions;
    what["back_off_seconds"] = {{"from", from}, {"to", to}};
    return what;
}

} // namespace

TEST(SmfCongestion, TheBackOffTimeIsAGprsTimer3) {
    const auto octet = [](std::chrono::seconds s) {
        return int{smf::congestion::back_off(s).octet};
    };
    EXPECT_EQ(octet(2s), 0x61);      // 1 x 2 s
    EXPECT_EQ(octet(62s), 0x7F);     // 31 x 2 s
    EXPECT_EQ(octet(63s), 0x83);     // 3 x 30 s
    EXPECT_EQ(octet(1800s), 0xBE);   // 30 x 1 min
    EXPECT_EQ(octet(1h + 1s), 0x07); // 7 x 10 min
    EXPECT_EQ(octet(24h), 0x38);     // 24 x 1 h
    EXPECT_EQ(octet(310h), 0x5F);    // 31 x 10 h
    EXPECT_EQ(smf::congestion::back_off(63s).time, 90s);
    EXPECT_EQ(smf::congestion::back_off(400h).time, 310h);
}

TEST(SmfCongestion, SessionsAboveTheLimitWaitUntilTheNextMinute) {
    auto dnn = control(json::array({limit({{"dnn", "internet"}}, 2)}));
    const auto start = Control::Clock::now();
    EXPECT_FALSE(dnn.ask("internet", kSlice, start));
    EXPECT_FALSE(dnn.ask("internet", kSlice, start + 1s));
    const auto refusal = dnn.ask("internet", kSlice, start + 59s);
    ASSERT_TRUE(refusal);
    EXPECT_EQ(refusal->sm_cause, 26);
    EXPECT_EQ(refusal->back_off.time, 60s);
    EXPECT_STREQ(refusal->error(), "DNN_CONGESTION");
    EXPECT_STREQ(refusal->type(), "DNN_CC");
    EXPECT_FALSE(dnn.ask("ims", kSlice, start + 59s));
    EXPECT_FALSE(dnn.ask("internet", kSlice, start + 60s));
}

// ADR-1036
TEST(SmfCongestion, OtherLimitsAreTakenAndTheMinuteGoesOn) {
    auto dnn = control(json::array({limit({{"dnn", "internet"}}, 5)}));
    const auto start = Control::Clock::now();
    EXPECT_FALSE(dnn.ask("internet", kSlice, start));
    EXPECT_FALSE(dnn.ask("internet", kSlice, start));
    dnn.take(*smf::congestion::parse_limits(
        {{"congestion_control", {limit({{"dnn", "internet"}}, 3), limit({{"dnn", "ims"}}, 0)}}}));
    EXPECT_FALSE(dnn.ask("internet", kSlice, start + 1s));
    EXPECT_TRUE(dnn.ask("internet", kSlice, start + 2s)) << "two of the three were used before";
    EXPECT_TRUE(dnn.ask("ims", kSlice, start + 2s));
    dnn.take({});
    EXPECT_FALSE(dnn.ask("internet", kSlice, start + 3s));
}

TEST(SmfCongestion, ASliceHasItsOwnCauses) {
    const auto now = Control::Clock::now();
    auto slice = control(json::array({limit({{"snssai", kSlice}}, 0)}));
    EXPECT_EQ(slice.ask("ims", kSlice, now)->sm_cause, 69);
    EXPECT_STREQ(slice.ask("ims", kSlice, now)->type(), "SNSSAI_CC");
    EXPECT_FALSE(slice.ask("ims", {{"sst", 2}}, now));
    auto both = control(json::array({limit({{"dnn", "ims"}, {"snssai", kSlice}}, 0)}));
    EXPECT_EQ(both.ask("ims", kSlice, now)->sm_cause, 67);
    EXPECT_FALSE(both.ask("internet", kSlice, now));
}

TEST(SmfCongestion, ARefusedSessionCountsNowhere) {
    auto two = control(json::array({limit({{"snssai", kSlice}}, 1), limit({{"dnn", "ims"}}, 0)}));
    const auto now = Control::Clock::now();
    EXPECT_EQ(two.ask("ims", kSlice, now)->sm_cause, 26);
    EXPECT_FALSE(two.ask("internet", kSlice, now)) << "the slice still has its one session";
    EXPECT_EQ(two.ask("internet", kSlice, now)->sm_cause, 69);
}

TEST(SmfCongestion, WrongSettingsAreRefused) {
    const auto ok = [](const json& one) {
        return smf::congestion::parse_limits({{"congestion_control", json::array({one})}})
            .has_value();
    };
    EXPECT_TRUE(ok(limit({{"dnn", "ims"}}, 0)));
    EXPECT_FALSE(ok(limit(json::object(), 1)));
    EXPECT_FALSE(ok(limit({{"dnn", "ims"}}, -1)));
    EXPECT_FALSE(ok(limit({{"dnn", "ims"}}, 1, 10, 9)));
    EXPECT_FALSE(ok(limit({{"dnn", "ims"}}, 1, 0, 9)));
    EXPECT_FALSE(ok(limit({{"dnn", "ims"}}, 1, 1, 1116001)));
    EXPECT_FALSE(ok({{"dnn", "ims"}}));
    EXPECT_TRUE(smf::congestion::parse_limits(json::object())->empty());
}

TEST(SmfCongestion, TheRejectCarriesTheTimer) {
    using Bytes = std::vector<std::uint8_t>;
    EXPECT_EQ(smf::nas5gsm::encode_establishment_reject(5, 1, 26, 0x82),
              (Bytes{0x2E, 5, 1, 0xC3, 26, 0x37, 1, 0x82}));
    EXPECT_EQ(smf::nas5gsm::encode_establishment_reject(5, 1, 26), (Bytes{0x2E, 5, 1, 0xC3, 26}));
}

TEST(SmfCongestion, TheEventTellsWhatThePhoneWasTold) {
    smf::ee::SessionInfo session;
    session.supi = "imsi-1";
    session.pdu_session_id = 5;
    session.dnn = "internet";
    session.snssai = kSlice;
    session.more = {{"smNasFromSmf", {{"backoffTimer", 60}}}};
    const json sub{{"subId", "s"},
                   {"notifId", "n"},
                   {"notifUri", "https://nwdaf.test/x"},
                   {"anyUeInd", true},
                   {"eventSubs", json::array({{{"event", "SMCC_EXP"}}})}};
    const auto told = smf::ee::session_event_notifications(
        {sub}, smf::ee::kSmccExp, session, "2026-12-27T10:00:00Z");
    ASSERT_EQ(told.size(), 1U);
    const auto& event = told[0].body.at("eventNotifs").at(0);
    EXPECT_EQ(event.at("event"), "SMCC_EXP");
    EXPECT_EQ(event.at("supi"), "imsi-1");
    EXPECT_EQ(event.at("smNasFromSmf").at("backoffTimer"), 60);
}
