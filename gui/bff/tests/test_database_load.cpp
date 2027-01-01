// ADR-1069: what leaves a statement, and what the console proposes for which figures.
#include <cstdlib>

#include "database_load.hpp"
#include "database_view.hpp"
#include "event_bus_view.hpp"

#include <gtest/gtest.h>

#if defined(__SANITIZE_THREAD__)
#define EVENT_BUS_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define EVENT_BUS_TSAN 1
#endif
#endif

using namespace oam_gui_bff;
using nlohmann::json;

namespace {

std::string urgent(const json& list, const std::string& part) {
    for (const auto& i : list)
        if (i.at("what").get<std::string>().find(part) != std::string::npos)
            return i.at("level");
    return "";
}

} // namespace

TEST(WithoutValues, TakesEveryValueOut) {
    const auto p = [](std::string_view s) { return without_values(s, "'"); };
    const auto d = [](std::string_view s) { return without_values(s, "'\""); };
    EXPECT_EQ(p("SELECT a FROM t1 WHERE b = 'imsi-999700000000001' AND c > 7.5"),
              "SELECT a FROM t1 WHERE b = ? AND c > ?");
    EXPECT_EQ(p("SELECT 1 WHERE x IN ('a', 'b','c') LIMIT 10"), "SELECT ? WHERE x IN (?) LIMIT ?");
    EXPECT_EQ(p("SELECT \"Name\" FROM t WHERE a = $1 AND b = $12"),
              "SELECT \"Name\" FROM t WHERE a = $1 AND b = $12");
    EXPECT_EQ(p("x = 'it''s 4' y = $q$secret 'z'$q$ -- 0049123\n z"), "x = ? y = ? z");
    EXPECT_EQ(d("a = \"49123\" /* 49123 */ AND `col1` = 'x\\'49123'"), "a = ? AND `col1` = ?");
    for (const auto* open : {"a = 'secret", "a = $$secret", "a /* secret", "a -- secret"})
        EXPECT_EQ(p(open).find("secret"), std::string::npos) << open;
}

TEST(Improvements, NamesWhatIsWrongAndNothingElse) {
    json fine{
        {"kind", "PostgreSQL"},
        {"now", {{"connections", 20}, {"connectionsMost", 300}}},
        {"counters", {{"blocksFromMemory", 999'000}, {"blocksFromDisk", 1000}}},
        {"server", {{"leads", true}, {"standbys", 1}}},
        {"statements", {{"on", true}, {"list", json::array()}}},
        {"tables",
         {{{"name", "a.t"}, {"rows", 50'000}, {"deadRows", 100}, {"analyzed", "2027-01-01"}}}},
        {"indexes", json::object()}};
    EXPECT_EQ(improvements(fine), json::array());

    auto bad = fine;
    bad["now"]["connections"] = 290;
    bad["counters"]["blocksFromDisk"] = 500'000;
    bad["server"]["standbys"] = 0;
    bad["tables"][0]["deadRows"] = 40'000;
    bad["indexes"] = {{"broken", {"a.i"}},
                      {"missing", {{{"table", "a.t"}, {"rule", "r"}, {"columns", "b"}}}}};
    const auto list = improvements(bad);
    EXPECT_EQ(list.size(), 6U);
    EXPECT_EQ(list[0].at("level"), "high");
    EXPECT_EQ(urgent(list, "290 of 300"), "high");
    EXPECT_EQ(urgent(list, "dead rows"), "medium");
    EXPECT_EQ(urgent(list, "a.i is not complete"), "high");
    EXPECT_NE(list.dump().find("CREATE INDEX CONCURRENTLY ON a.t (b);"), std::string::npos);
}

TEST(Improvements, LooksAtDorisAndAtTheEventBus) {
    const auto doris = improvements(
        {{"kind", "Doris"},
         {"servers",
          {{{"name", "be"}, {"role", "stores"}, {"alive", false}, {"diskPercent", 90.0}}}},
         {"tables", {{{"name", "cdr"}, {"bytes", 5e7}, {"pieces", 12'000}, {"versionsMost", 600}}}},
         {"history", {{{"statements", 1000}, {"failed", 1}}}}});
    EXPECT_EQ(urgent(doris, "does not answer"), "high");
    EXPECT_EQ(urgent(doris, "90 percent full"), "high");
    EXPECT_EQ(urgent(doris, "small pieces"), "medium");
    EXPECT_EQ(urgent(doris, "600 versions"), "high");
    EXPECT_EQ(urgent(doris, "1 statements failed"), "low");

    const auto kafka = improvements(
        {{"kind", "Kafka"},
         {"brokers", {1, 2, 3}},
         {"topics",
          {{{"name", "chf.cdr"}, {"partitions", 6}, {"copies", 3}, {"copiesMissing", 2}},
           {{"name", "x"}, {"partitions", 1}, {"copies", 1}}}},
         {"groups", {{{"name", "g"}, {"behind", 20'000}, {"readers", 0}, {"partitions", 6}}}}});
    EXPECT_EQ(urgent(kafka, "2 of 6 partitions miss a copy"), "high");
    EXPECT_EQ(urgent(kafka, "one copy only"), "medium");
    EXPECT_EQ(urgent(kafka, "no reader"), "high");
}

TEST(EventBus, IsFoundInTheSettingsOnlyWhenItIsUsed) {
    EXPECT_TRUE(event_buses_of({{"cdr_event_bus_brokers", ""}}).empty());
    const auto found = event_buses_of({{"cdr_event_bus_brokers", "kafka-1:29092,kafka-2:29092"},
                                       {"cdr_event_bus_topic", "chf.cdr"}});
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found[0].name, "chf.cdr");
    EXPECT_EQ(found[0].host, "kafka-1:29092,kafka-2:29092");
}

TEST(EventBus, SaysWhenItDoesNotAnswer) {
#ifdef EVENT_BUS_TSAN
    // librdkafka's broker threads are C11 thrd_create threads, which TSan does not see: the first
    // allocation in one crashes (ADR-0364). Skipped, not passed, as the MFAF tests.
    GTEST_SKIP() << "librdkafka's threads are invisible to ThreadSanitizer";
#endif
    nf_config::Database bus;
    bus.host = "127.0.0.1:1";
    EXPECT_THROW(event_bus_overview(bus), DatabaseUnavailable);
}

// With TEST_KAFKA_BROKERS only: the topic "console.test" has 3 messages in 2 partitions, and the
// group "console-group" has read 1 of them.
TEST(EventBus, CountsMessagesAndHowFarAReaderIsBehind) {
#ifdef EVENT_BUS_TSAN
    GTEST_SKIP() << "librdkafka's threads are invisible to ThreadSanitizer";
#endif
    const auto* const brokers = std::getenv("TEST_KAFKA_BROKERS");
    if (brokers == nullptr)
        GTEST_SKIP() << "TEST_KAFKA_BROKERS not set";
    nf_config::Database bus;
    bus.host = brokers;
    bus.name = "console.test";
    const auto seen = event_bus_overview(bus);
    ASSERT_EQ(seen.at("topics").size(), 1U) << seen.dump(1);
    const auto& topic = seen.at("topics")[0];
    EXPECT_TRUE(topic.at("own").get<bool>());
    EXPECT_EQ(topic.at("partitions"), 2);
    EXPECT_EQ(topic.at("written"), 3);
    EXPECT_FALSE(topic.at("settings").at("retention.ms").get<std::string>().empty());
    ASSERT_EQ(seen.at("groups").size(), 1U) << seen.dump(1);
    EXPECT_EQ(seen.at("groups")[0].at("behind"), 2) << seen.dump(1);
    EXPECT_EQ(seen.at("groups")[0].at("readers"), 0);
}
