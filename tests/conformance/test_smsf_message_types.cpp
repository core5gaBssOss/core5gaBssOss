// ADR-1113: the SMS message types of the operator, and the repeats and priorities of an SMS to a
// phone (TS 24.011 5.3.2.2).

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../nfs/smsf/src/message_types.hpp"
#include "../../nfs/smsf/src/mt_sms.hpp"
#include "sms_core/sms.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using smsf::MessageLimits;
using smsf::MessageTypes;
using smsf::MtFailure;
using smsf::MtOptions;
using smsf::MtTransactions;
using smsf::Priority;
using smsf::SmsFacts;

std::vector<std::uint8_t> joined(std::vector<std::uint8_t> first,
                                 const std::vector<std::uint8_t>& then,
                                 const std::vector<std::uint8_t>& last) {
    first.insert(first.end(), then.begin(), then.end());
    first.insert(first.end(), last.begin(), last.end());
    return first;
}

TEST(SmsFactsOf, ReadsNumberProtocolAndClass) {
    const auto number = sms_core::encode_tp_address("15550100");
    const auto submit = smsf::facts_of(joined({0x01, 0x07}, number, {0x40, 0x10}), true);
    ASSERT_TRUE(submit);
    EXPECT_TRUE(submit->from_phone);
    EXPECT_EQ(submit->other_party, "15550100");
    EXPECT_EQ(submit->protocol, 64);
    EXPECT_EQ(submit->message_class, "0");
    const auto coding = [&number](std::uint8_t dcs) {
        return smsf::facts_of(joined({0x04}, number, {0x00, dcs}), false)->message_class;
    };
    EXPECT_EQ(coding(0x00), "none");
    EXPECT_EQ(coding(0x08), "none"); // UCS2
    EXPECT_EQ(coding(0x12), "2");
    EXPECT_EQ(coding(0xF1), "1");
    EXPECT_EQ(coding(0xC9), "none");                                     // message waiting
    EXPECT_FALSE(smsf::facts_of(joined({0x04}, number, {0x00}), false)); // no TP-DCS
    EXPECT_FALSE(smsf::facts_of(std::vector<std::uint8_t>{0x04}, false));
}

TEST(SmsMessageTypes, TheFirstByPlaceThatFitsDecides) {
    const MessageTypes types({
        {{"name", "the rest to phones"},
         {"place", 90},
         {"direction", "to_phone"},
         {"action", "permit"},
         {"priority", "low"}},
        {{"name", "premium"},
         {"place", 10},
         {"direction", "from_phone"},
         {"number_begins", "1900"},
         {"action", "refuse"},
         {"cause", "8"}},
        {{"name", "silent"},
         {"place", 20},
         {"protocol", 64},
         {"action", "refuse"},
         {"cause", nullptr}},
        {{"name", "flash"},
         {"place", 30},
         {"message_class", "0"},
         {"action", "permit"},
         {"priority", "urgent"},
         {"repeats", 3},
         {"repeat_after_seconds", 4},
         {"report_within_seconds", 20}},
    });
    const auto name = [&types](const SmsFacts& sms) {
        const auto* const type = types.of(sms);
        return type == nullptr ? std::string() : type->name;
    };
    EXPECT_EQ(name({.from_phone = true, .other_party = "19005550100"}), "premium");
    EXPECT_EQ(name({.from_phone = true, .other_party = "15550100"}), "");
    EXPECT_EQ(name({.from_phone = false, .other_party = "19005550100"}), "the rest to phones");
    EXPECT_EQ(name({.from_phone = true, .other_party = "1900", .protocol = 64}), "premium");
    EXPECT_EQ(name({.other_party = "", .protocol = 64}), "silent");
    EXPECT_EQ(types.of({.from_phone = true, .other_party = "1900"})->cause, 8);
    EXPECT_EQ(types.of({.protocol = 64})->cause, 21);
    const auto flash = types.of({.other_party = "1", .message_class = "0"})->delivery();
    EXPECT_EQ(flash.priority, Priority::Urgent);
    EXPECT_EQ(flash.repeats, 3u);
    EXPECT_EQ(flash.repeat_after, 4s);
    EXPECT_EQ(flash.report_within, 20s);
}

TEST(SmsMessageTypes, LimitsOfATypeAndOfASubscriber) {
    const MessageTypes types({{{"name", "a"},
                               {"place", 1},
                               {"action", "permit"},
                               {"per_second", 3},
                               {"per_subscriber_minute", 2}}});
    const auto& type = *types.of({});
    MessageLimits limits;
    const MessageLimits::Clock::time_point start{1000min};
    EXPECT_TRUE(limits.take(type, "one", start));
    EXPECT_TRUE(limits.take(type, "one", start));
    EXPECT_FALSE(limits.take(type, "one", start)); // two each minute
    EXPECT_TRUE(limits.take(type, "two", start));
    EXPECT_FALSE(limits.take(type, "two", start)); // three each second; not counted
    EXPECT_TRUE(limits.take(type, "two", start + 1s));
    EXPECT_FALSE(limits.take(type, "one", start + 59s));
    EXPECT_TRUE(limits.take(type, "one", start + 60s));
}

struct Phone {
    std::mutex mutex;
    std::vector<std::uint8_t> got; // the TIs, as they came
    std::size_t count() {
        const std::scoped_lock lock(mutex);
        return got.size();
    }
    std::function<void(std::uint8_t)> take() {
        return [this](std::uint8_t ti) {
            const std::scoped_lock lock(mutex);
            got.push_back(ti);
        };
    }
};

sms_core::CpMessage uplink(sms_core::CpMessageType type, std::uint8_t ti) {
    sms_core::CpMessage out;
    out.ti_flag = true;
    out.ti_value = ti;
    out.type = type;
    return out;
}

void report(MtTransactions& mt, std::uint8_t ti) {
    sms_core::RpMessage ack;
    ack.mti = sms_core::RpMti::AckMsToNetwork;
    EXPECT_TRUE(mt.on_uplink("ue", uplink(sms_core::CpMessageType::Data, ti), ack));
}

TEST(SmsRepeats, AnSmsWithoutAnAnswerIsSentAgainWithTheSameNumber) {
    MtTransactions mt({.tr1n = 400ms, .max_concurrent = 4, .repeats = 2, .repeat_after = 50ms});
    Phone phone;
    const auto result = mt.run("ue", phone.take());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), MtFailure::Timeout);
    EXPECT_EQ(phone.got, (std::vector<std::uint8_t>{0, 0, 0}));
}

TEST(SmsRepeats, AfterACpAckItIsNotSentAgain) {
    MtTransactions mt({.tr1n = 300ms, .max_concurrent = 4, .repeats = 3, .repeat_after = 50ms});
    Phone phone;
    const auto result = mt.run("ue", [&](std::uint8_t ti) {
        phone.take()(ti);
        if (phone.count() == 2) { // the first one was lost
            EXPECT_TRUE(mt.on_uplink("ue", uplink(sms_core::CpMessageType::Ack, ti), std::nullopt));
        }
    });
    EXPECT_FALSE(result);
    EXPECT_EQ(phone.count(), 2u);
}

TEST(SmsRepeats, TheTypeOfTheMessageSaysHowOftenAndHowLong) {
    MtTransactions mt({.tr1n = 10s, .max_concurrent = 4, .repeats = 0, .repeat_after = 10s});
    Phone phone;
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(
        mt.run("ue", phone.take(), {.repeats = 1, .repeat_after = 30ms, .report_within = 150ms}));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    EXPECT_EQ(phone.count(), 2u);
}

TEST(SmsPriority, PlacesAreKeptForUrgentOnesAndLowOnesGetHalf) {
    MtTransactions mt({.tr1n = 5s, .max_concurrent = 4, .kept_for_urgent = 1});
    std::vector<std::future<bool>> running;
    Phone phone;
    const auto start = [&](const std::string& ue, Priority priority) {
        const auto before = mt.in_flight();
        running.push_back(std::async(std::launch::async, [&mt, &phone, ue, priority] {
            return mt.run(ue, phone.take(), {.priority = priority}).has_value();
        }));
        for (int i = 0; i < 400 && mt.in_flight() == before; ++i) {
            std::this_thread::sleep_for(5ms);
        }
    };
    const auto refused = [&mt](Priority priority) {
        const auto got =
            mt.run("another", [](std::uint8_t) {}, {.priority = priority, .report_within = 1ms});
        return got.error() == MtFailure::Congestion;
    };
    start("a", Priority::Low);
    start("b", Priority::Low);
    EXPECT_TRUE(refused(Priority::Low)); // half of four
    EXPECT_FALSE(refused(Priority::Normal));
    start("c", Priority::Normal);
    EXPECT_TRUE(refused(Priority::Normal)); // the fourth is kept
    EXPECT_FALSE(refused(Priority::Urgent));
    start("d", Priority::Urgent);
    EXPECT_TRUE(refused(Priority::Urgent));
    for (const auto* ue : {"a", "b", "c", "d"}) {
        for (int i = 0; i < 400 && phone.count() < 4; ++i) {
            std::this_thread::sleep_for(5ms);
        }
        mt.downlink_result(ue, 0, false);
    }
    for (auto& one : running) {
        EXPECT_FALSE(one.get());
    }
    EXPECT_EQ(mt.in_flight(), 0u);
}

TEST(SmsPriority, AtOnePhoneTheUrgentOneGoesFirst) {
    MtTransactions mt({.tr1n = 5s, .max_concurrent = 4});
    std::mutex mutex;
    std::vector<std::string> order;
    std::vector<std::future<bool>> running;
    const auto count = [&] {
        const std::scoped_lock lock(mutex);
        return order.size();
    };
    const auto until = [](const auto& condition) {
        for (int i = 0; i < 400 && !condition(); ++i) {
            std::this_thread::sleep_for(5ms);
        }
    };
    std::size_t started = 0;
    const auto start = [&](const std::string& name, Priority priority) {
        running.push_back(std::async(std::launch::async, [&, name, priority] {
            return mt
                .run("ue",
                     [&, name](std::uint8_t) {
                         const std::scoped_lock lock(mutex);
                         order.push_back(name);
                     },
                     {.priority = priority})
                .has_value();
        }));
        ++started;
        until([&] { return mt.in_flight() == started; });
    };
    start("first", Priority::Normal);
    until([&] { return count() == 1; });
    start("low", Priority::Low);
    start("urgent", Priority::Urgent);
    for (std::uint8_t ti = 0; ti < 3; ++ti) {
        until([&] { return count() == ti + 1u; });
        report(mt, ti);
    }
    for (auto& one : running) {
        EXPECT_TRUE(one.get());
    }
    EXPECT_EQ(order, (std::vector<std::string>{"first", "urgent", "low"}));
}

} // namespace
