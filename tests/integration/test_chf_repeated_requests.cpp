// TS 29.500 5.2.8, ADR-0880: a request that comes again is answered, put off or done, by what
// became of the first one. Against a real Valkey.
#include "sbi_core/uuid.hpp"

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include "repeated_requests.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

nf_config::RedisRouter router() {
    const char* url = std::getenv("CHF_REDIS_URL");
    return nf_config::RedisRouter(
        std::make_shared<sw::redis::Redis>(url != nullptr ? url : "tcp://127.0.0.1:6379"));
}

chf::RepeatedRequests::Settings quick() {
    return {.remember = 60s, .poll = 10ms, .wait = 200ms, .claim = 1000ms};
}

TEST(ChfRepeatedRequests, ARepeatGetsTheWholeFirstAnswer) {
    chf::RepeatedRequests requests(router(), quick());
    const auto key = sbi_core::generate_uuid_v4();
    auto first = requests.arrive(key);
    ASSERT_TRUE(first.claim);
    first.claim->answered({.status = 201,
                           .location = "/chargingdata/chg-1",
                           .content_type = "application/json",
                           .body = R"({"granted":"\"100\""})"});
    first.claim.reset();
    const auto again = requests.arrive(key);
    EXPECT_FALSE(again.claim);
    ASSERT_TRUE(again.answer);
    EXPECT_EQ(again.answer->status, 201);
    EXPECT_EQ(again.answer->location, "/chargingdata/chg-1");
    EXPECT_EQ(again.answer->content_type, "application/json");
    EXPECT_EQ(again.answer->body, R"({"granted":"\"100\""})");
}

TEST(ChfRepeatedRequests, ARepeatIsPutOffAsLongAsTheFirstIsWorkedOn) {
    chf::RepeatedRequests requests(router(), quick());
    chf::RepeatedRequests other_chf(router(), quick());
    const auto key = sbi_core::generate_uuid_v4();
    const auto first = requests.arrive(key);
    ASSERT_TRUE(first.claim);
    // Longer than the claim lives without being renewed.
    const auto end = std::chrono::steady_clock::now() + 2500ms;
    while (std::chrono::steady_clock::now() < end) {
        const auto again = other_chf.arrive(key);
        ASSERT_FALSE(again.claim) << "the request would be done twice";
        ASSERT_FALSE(again.answer);
    }
}

TEST(ChfRepeatedRequests, ARepeatIsDoneWhenTheFirstEndedWithoutAnAnswer) {
    chf::RepeatedRequests requests(router(), quick());
    const auto key = sbi_core::generate_uuid_v4();
    auto first = requests.arrive(key);
    ASSERT_TRUE(first.claim);
    first.claim.reset();
    EXPECT_TRUE(requests.arrive(key).claim);
}

TEST(ChfRepeatedRequests, ARepeatIsDoneWhenTheChfOfTheFirstDied) {
    const auto key = sbi_core::generate_uuid_v4();
    // What a killed CHF leaves: a claim that nobody renews.
    router().with([&](auto& r) { r.set("chf:request:" + router().tag(key), "working:x", 1000ms); });
    auto patient = quick();
    patient.wait = 3000ms;
    chf::RepeatedRequests requests(router(), patient);
    EXPECT_TRUE(requests.arrive(key).claim);
}

TEST(ChfRepeatedRequests, WithoutAKeyOrWhenSwitchedOffEachRequestIsDone) {
    chf::RepeatedRequests requests(router(), quick());
    const auto a = requests.arrive("");
    EXPECT_TRUE(a.claim);
    EXPECT_TRUE(requests.arrive("").claim);
    auto off = quick();
    off.remember = 0s;
    chf::RepeatedRequests none(router(), off);
    const auto key = sbi_core::generate_uuid_v4();
    const auto first = none.arrive(key);
    EXPECT_TRUE(first.claim);
    EXPECT_TRUE(none.arrive(key).claim);
}

} // namespace
