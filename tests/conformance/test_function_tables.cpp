// ADR-1112: the business tables of the functions. The tests of the tables need an empty database:
//   FUNCTION_TABLES_TEST_DATABASE_URL (the schemas common and eir are made in it).

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <pqxx/pqxx>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../../bss/node-config/src/etcd.hpp"
#include "../../bss/node-config/src/function_tables.hpp"
#include "../../bss/node-config/src/nodes.hpp"
#include "../../nfs/eir/src/devices.hpp"
#include "../function_tables_database.hpp"
#include "nf_config/table_copy.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using node_config::FunctionTables;
using node_config::Refused;

// The status with which `work` is refused; 0: it is not.
template <class Work> int refused(Work&& work) {
    try {
        work();
        return 0;
    } catch (const Refused& e) {
        return e.status;
    }
}

struct Tables : nf_test::FunctionTablesDatabase {
    json change(const json& rows, const json& remove = json::array()) {
        return tables->change(
            "eir",
            "equipment",
            {{"by", "anna"}, {"reason", "police report 12"}, {"rows", rows}, {"remove", remove}});
    }
    json rows(const std::string& find = {}, const json& after = nullptr) {
        return tables->rows("eir", "equipment", find, after);
    }
};

const json kStolen{{"digits", "43708161123456"}, {"status", "BLACKLISTED"}, {"reason", "stolen"}};

TEST_F(Tables, ARowIsMadeChangedAndDeletedAndItsStoryStays) {
    EXPECT_EQ(change(json::array({kStolen})).at("changed"), 1);
    auto row = rows().at("rows").at(0);
    EXPECT_EQ(row.at("status"), "BLACKLISTED");
    EXPECT_EQ(row.at("subscriber"), "");
    EXPECT_EQ(row.at("changed_by"), "anna");
    EXPECT_EQ(row.at("revision"), 1);

    auto found = kStolen;
    found["status"] = "WHITELISTED";
    found["reason"] = nullptr;
    found["revision"] = 1;
    change(json::array({found}));
    row = rows().at("rows").at(0);
    EXPECT_EQ(row.at("status"), "WHITELISTED");
    EXPECT_TRUE(row.at("reason").is_null());
    change(json::array(), json::array({json{{"digits", "43708161123456"}, {"revision", 2}}}));
    EXPECT_TRUE(rows().at("rows").empty());

    const auto story = tables->history("eir", "equipment").at("changes");
    ASSERT_EQ(story.size(), 3u);
    EXPECT_TRUE(story.at(0).at("row_after").is_null());
    EXPECT_EQ(story.at(0).at("row_before").at("status"), "WHITELISTED");
    EXPECT_EQ(story.at(1).at("row_before").at("status"), "BLACKLISTED");
    EXPECT_TRUE(story.at(2).at("row_before").is_null());
    EXPECT_EQ(story.at(2).at("reason"), "police report 12");
}

TEST_F(Tables, TwoOperatorsDoNotOverwriteEachOther) {
    auto row = kStolen;
    row["revision"] = 0;
    change(json::array({row}));
    EXPECT_EQ(refused([&] { change(json::array({row})); }), 409); // somebody made it already
    row["revision"] = 1;
    change(json::array({row}));
    EXPECT_EQ(refused([&] { change(json::array({row})); }), 409); // somebody changed it meanwhile
    EXPECT_EQ(refused([&] {
                  change(json::array(),
                         json::array({json{{"digits", "11111111"}, {"revision", 1}}}));
              }),
              409);
}

TEST_F(Tables, AWrongRowIsRefusedAndNothingOfTheChangeStays) {
    const auto with = [](const char* field, const json& value) {
        auto row = kStolen;
        row["digits"] = "11111111";
        row[field] = value;
        return row;
    };
    for (const auto& bad : {with("digits", "1234567"),
                            with("digits", "1234567x"),
                            with("digits", nullptr),
                            with("digits", 11111111),
                            with("status", "blocked"),
                            with("status", nullptr),
                            with("reason", "because"),
                            with("valid_until", "tomorrow"),
                            with("valid_until", "2027-13-45T00:00:00Z"),
                            with("note", std::string(201, 'x')),
                            with("note", std::string(100'000, 'x')),
                            with("changed_by", "somebody else"),
                            with("x; DROP SCHEMA eir", "1")}) {
        EXPECT_EQ(refused([&] { change({kStolen, bad}); }), 400) << bad.dump().substr(0, 200);
    }
    EXPECT_TRUE(rows().at("rows").empty());
    EXPECT_TRUE(tables->history("eir", "equipment").at("changes").empty());
    EXPECT_EQ(refused([&] {
                  tables->change(
                      "eir", "equipment", {{"by", "a"}, {"rows", json::array({kStolen})}});
              }),
              400); // no reason
    EXPECT_EQ(refused([&] { change(json::array()); }), 400);
    EXPECT_EQ(refused([&] { tables->rows("eir", "nothing", "", nullptr); }), 404);
    EXPECT_EQ(refused([&] { tables->rows("amf", "equipment", "", nullptr); }), 404);
}

TEST_F(Tables, ManyRowsComeInPagesAndCanBeSearched) {
    json many = json::array();
    for (int i = 0; i < 450; ++i) {
        many.push_back({{"digits", std::to_string(10'000'000 + i)}, {"status", "GREYLISTED"}});
    }
    many[7]["note"] = "It's \"100 %\" theirs";
    change(many);
    json all = json::array();
    json after;
    for (int page = 0; page < 3; ++page) {
        const auto got = rows({}, after);
        for (const auto& row : got.at("rows")) {
            all.push_back(row.at("digits"));
        }
        after = got.at("rows").back();
        EXPECT_EQ(got.at("more"), page < 2);
    }
    ASSERT_EQ(all.size(), 450u);
    EXPECT_TRUE(std::ranges::is_sorted(all));
    EXPECT_EQ(rows("it's \"100 %\"").at("rows").size(), 1u);
    EXPECT_EQ(rows("%").at("rows").size(), 1u); // no wildcard
}

TEST_F(Tables, TheEirHasAChangeAfterAMomentAndKeepsItsRowsWithoutTheDatabase) {
    std::mutex mutex;
    eir::Devices devices;
    std::atomic<int> reads = 0;
    const auto status = [&] {
        const std::scoped_lock lock(mutex);
        return devices.status_of("imei-437081611234567", "imsi-999700000000001");
    };
    const auto until = [](const auto& condition) {
        for (int i = 0; i < 200 && !condition(); ++i) {
            std::this_thread::sleep_for(20ms);
        }
        return condition();
    };
    change(json::array({kStolen}));
    // The EIR's own login: it may read its table, and no more.
    nf_config::TableCopy copy(
        url + (url.contains('?') ? "&" : "?") + "options=-c%20role%3Deir",
        "eir",
        "equipment",
        [&](const std::vector<json>& rows) {
            const std::scoped_lock lock(mutex);
            devices = eir::Devices(rows);
            ++reads;
        },
        50ms);
    ASSERT_TRUE(until([&] { return copy.ready(); }));
    EXPECT_EQ(status(), "BLACKLISTED");
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(reads, 1); // it reads the rows only after a change
    change(json::array({json{{"digits", "43708161123456"},
                             {"subscriber", "imsi-999700000000001"},
                             {"status", "GREYLISTED"}}}));
    EXPECT_TRUE(until([&] { return status() == "GREYLISTED"; }));

    pqxx::connection db(url);
    pqxx::work(db).exec("SELECT pg_terminate_backend(pid) FROM pg_stat_activity"
                        " WHERE query LIKE '%common.table_version%' AND pid <> pg_backend_pid()");
    EXPECT_EQ(status(), "GREYLISTED");
    change(
        json::array(),
        json::array({json{{"digits", "43708161123456"}, {"subscriber", "imsi-999700000000001"}}}));
    EXPECT_TRUE(until([&] { return status() == "BLACKLISTED"; })); // it came back by itself
}

TEST_F(Tables, AFunctionCannotChangeWhatOperatorsWrite) {
    pqxx::connection db(url);
    pqxx::work txn(db);
    txn.exec("SET ROLE eir");
    EXPECT_THROW(txn.exec("DELETE FROM eir.equipment"), pqxx::insufficient_privilege);
}

TEST(FunctionTables, WithoutADatabaseEverythingIsRefused) {
    FunctionTables none{std::string()};
    EXPECT_THROW(none.rows("eir", "equipment", "", nullptr), node_config::StoreUnavailable);
    EXPECT_FALSE(FunctionTables::declared("eir").at("tables").empty());
    EXPECT_TRUE(FunctionTables::declared("amf-x").at("tables").empty());
}

TEST(EirDevices, TheLongestNumberDecidesThenTheSubscriber) {
    const eir::Devices devices({
        {{"digits", "43708161"}, {"subscriber", ""}, {"status", "WHITELISTED"}},
        {{"digits", "43708161"}, {"subscriber", "imsi-00101"}, {"status", "GREYLISTED"}},
        {{"digits", "43708161123456"}, {"subscriber", ""}, {"status", "BLACKLISTED"}},
    });
    EXPECT_EQ(devices.status_of("imei-437081619999990", ""), "WHITELISTED");
    EXPECT_EQ(devices.status_of("imei-437081619999990", "imsi-00101"), "GREYLISTED");
    EXPECT_EQ(devices.status_of("imei-437081611234567", "imsi-00101"), "BLACKLISTED");
    EXPECT_EQ(devices.status_of("imeisv-4370816112345601", ""), "BLACKLISTED");
    EXPECT_EQ(devices.status_of("imei-111111111234567", ""), std::nullopt);
    EXPECT_EQ(devices.status_of("mac-00-11-22-33-44-55", ""), std::nullopt);
}

TEST(EirDevices, ARowThatIsOverDoesNotCount) {
    const eir::Devices devices({
        {{"digits", "43708161"}, {"status", "WHITELISTED"}},
        {{"digits", "43708161123456"},
         {"status", "BLACKLISTED"},
         {"valid_until", "2027-01-10T00:00:00+00:00"}},
    });
    const eir::Devices::Clock::time_point before = std::chrono::sys_days(2027y / 1 / 9);
    EXPECT_EQ(devices.status_of("imei-437081611234567", "", before), "BLACKLISTED");
    EXPECT_EQ(devices.status_of("imei-437081611234567", "", before + 24h), "WHITELISTED");
}

} // namespace
