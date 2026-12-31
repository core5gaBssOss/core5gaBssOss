// ADR-1053: the settings of the functions in PostgreSQL tables. Needs an empty database:
//   NODE_CONFIG_TEST_DATABASE_URL (the schema common and one for each function are made in it).

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <pqxx/pqxx>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

#include "../../bss/node-config/src/settings_tables.hpp"
#include "node_config_memory.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using node_config::Nodes;
using node_config::Refused;
using node_config::SettingsTables;
using node_config_test::Memory;
using node_config_test::test_ring;

std::string text_of(const std::string& path) {
    const std::ifstream in(std::string(SOURCE_ROOT) + "/" + path);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

struct SettingsInTables : ::testing::Test {
    std::string url;
    Memory store;
    std::optional<pqxx::connection> turn;
    std::optional<SettingsTables> tables;
    std::optional<Nodes> nodes;

    void SetUp() override {
        const auto* env = std::getenv("NODE_CONFIG_TEST_DATABASE_URL");
        if (env == nullptr) {
            GTEST_SKIP() << "NODE_CONFIG_TEST_DATABASE_URL is not set";
        }
        url = env;
        // ctest runs several tests at once: one after the other has the database.
        turn.emplace(url);
        pqxx::nontransaction(*turn).exec("SELECT pg_advisory_lock(1053)");
        // The tables are made once for each state of the files, and emptied for each test.
        std::vector<std::filesystem::path> files;
        for (const auto& file : std::filesystem::directory_iterator(
                 std::string(SOURCE_ROOT) + "/deploy/db/migrations/settings")) {
            files.push_back(file.path());
        }
        std::ranges::sort(files);
        std::vector<std::string> ddl;
        std::string all;
        for (const auto& file : files) {
            ddl.push_back(text_of("deploy/db/migrations/settings/" + file.filename().string()));
            all += ddl.back();
        }
        const auto state = "test:" + node_config::sha256_hex(all);
        pqxx::connection db(url);
        const auto run = [&db](const std::string& sql) {
            pqxx::work txn(db);
            txn.exec(sql);
            txn.commit();
        };
        bool made = false;
        {
            pqxx::nontransaction txn(db);
            made =
                txn.exec("SELECT obj_description(to_regnamespace('common'), 'pg_namespace') = $1",
                         pqxx::params{state})
                    .one_field()
                    .as<bool>(false);
        }
        if (made) {
            run("DELETE FROM common.node; DELETE FROM common.history");
        } else {
            run("SET client_min_messages = warning");
            // Each file is a transaction, as in scripts/db/migrate.py. "common" is first and is
            // dropped last: until then a run that was stopped is not taken for a finished one.
            for (const auto& text : ddl | std::views::reverse) {
                const auto at =
                    text.find("CREATE SCHEMA ") + std::string_view("CREATE SCHEMA ").size();
                run("DROP SCHEMA IF EXISTS " + text.substr(at, text.find(';', at) - at) +
                    " CASCADE");
            }
            for (const auto& text : ddl) {
                run(text);
            }
            run("COMMENT ON SCHEMA common IS '" + state + "'");
        }
        tables.emplace(url, test_ring());
        nodes.emplace(store, test_ring(), [] { return 1'000'000; }, &*tables);
    }
    json start(const std::string& component, const json& initial) {
        return nodes->start(
            component,
            {{"component", component}, {"instance", "1"}, {"host", "h"}, {"initial", initial}});
    }
    json change(const std::string& node, const json& patch) {
        auto now = nodes->one(node).value();
        auto settings = now.at("settings");
        settings.merge_patch(patch);
        return nodes->change(
            node, {{"by", "anna"}, {"version", now.at("version")}, {"settings", settings}});
    }
    std::string value(const std::string& sql) {
        pqxx::connection db(url);
        pqxx::work txn(db);
        const auto field = txn.exec(sql).one_field();
        return field.is_null() ? "NULL" : field.as<std::string>();
    }
    static json shipped(const std::string& component) {
        return json::parse(text_of("config/" + component + ".json"));
    }
};

int status_of(const auto& work) {
    try {
        work();
    } catch (const Refused& e) {
        return e.status;
    }
    return 0;
}

} // namespace

TEST_F(SettingsInTables, WhatAProgramBringsIsInItsTables) {
    int count = 0;
    for (const auto& file :
         std::filesystem::directory_iterator(std::string(SOURCE_ROOT) + "/config")) {
        const auto component = file.path().stem().string();
        if (file.path().extension() != ".json" || !SettingsTables::has(component)) {
            continue;
        }
        ++count;
        auto initial = shipped(component);
        initial["node_config_base_url"] = "https://node-config-1:7857"; // in every installation
        start(component, initial);
    }
    nodes->synchronize();
    EXPECT_GT(count, 60);
    EXPECT_EQ(value("SELECT count(*) FROM common.node WHERE delivered_sha256 <> ''"),
              std::to_string(count));
    EXPECT_EQ(value("SELECT port FROM amf.setting WHERE node = 'amf'"),
              shipped("amf").at("port").dump());
    // Nothing to do in the second round, and no history of nothing.
    nodes->synchronize();
    EXPECT_EQ(value("SELECT count(*) FROM common.history"), std::to_string(count));
    // Each of them comes back when etcd has lost everything.
    for (const auto* component : {"hss", "pcf", "nwdaf", "sepp", "akma-af"}) {
        change(component, {{"max_tps", 3}});
        EXPECT_EQ(tables->changes(component)->at("version"), 1) << component;
    }
}

TEST_F(SettingsInTables, ACommentOfAFileIsNoSetting) {
    auto settings = shipped("li-admf");
    settings["//"] = "a comment";
    settings["//paths"] = "another";
    start("li-admf", settings);
    nodes->synchronize();
    EXPECT_EQ(value("SELECT count(*) FROM li_admf.setting"), "1");
    change("li-admf", {{"db_pool_size", 7}});
    EXPECT_EQ(nodes->one("li-admf")->at("settings").at("db_pool_size"), 7);
}

TEST_F(SettingsInTables, AnOperatorsChangeIsInItsColumnAndInTheHistory) {
    start("amf", shipped("amf"));
    nodes->synchronize();
    EXPECT_EQ(change("amf", {{"max_tps", 77}}).at("version"), 1);
    EXPECT_EQ(value("SELECT max_tps FROM amf.setting WHERE node = 'amf'"), "77");
    EXPECT_EQ(nodes->one("amf")->at("settings").at("max_tps"), 77);
    const auto history = nodes->history("amf");
    ASSERT_EQ(history.size(), 2U);
    EXPECT_EQ(history[0].at("by"), "anna");
    EXPECT_EQ(history[0].at("reason"), "operator");
    EXPECT_EQ(history[0].at("changes"),
              json::array({{{"path", {"max_tps"}},
                            {"old", {{"value", shipped("amf").at("max_tps")}}},
                            {"new", {{"value", 77}}}}}));
    EXPECT_EQ(history[1].at("reason"), "program");
}

TEST_F(SettingsInTables, OperatorsChangesSurviveTheLossOfEtcd) {
    start("smf", shipped("smf"));
    change("smf", {{"max_tps", 5}});
    store.data.clear();
    const auto back = start("smf", shipped("smf"));
    EXPECT_EQ(back.at("settings").at("max_tps"), 5);
    EXPECT_EQ(back.at("version"), 1);
}

TEST_F(SettingsInTables, ANewerVersionInPostgresGoesToEtcd) {
    start("upf", shipped("upf"));
    nodes->synchronize();
    const auto before = store.data;
    change("upf", {{"max_tps", 9}});
    store.data = before; // etcd did not take it
    EXPECT_NE(nodes->one("upf")->at("settings").at("max_tps"), 9);
    nodes->synchronize();
    nodes->synchronize();
    EXPECT_EQ(nodes->one("upf")->at("settings").at("max_tps"), 9);
    EXPECT_EQ(nodes->one("upf")->at("version"), 1);
}

TEST_F(SettingsInTables, ANewReleaseKeepsTheOperatorsChanges) {
    auto initial = shipped("amf");
    start("amf", initial);
    change("amf", {{"max_tps", 77}});
    initial["tps_burst"] = 123;
    EXPECT_EQ(start("amf", initial).at("settings").at("max_tps"), 77);
    nodes->synchronize();
    EXPECT_EQ(value("SELECT max_tps || ' ' || tps_burst FROM amf.setting"), "77 123");
    EXPECT_EQ(nodes->history("amf")[0].at("reason"), "program");
}

TEST_F(SettingsInTables, SecretsAreNotReadable) {
    auto initial = shipped("chf");
    initial["doris_password"] = "very-secret";
    initial["rating_database_url"] = "postgresql://chf:very-secret@db/charging";
    start("chf", initial);
    nodes->synchronize();
    change("chf", {{"doris_password", "more-secret"}});
    EXPECT_EQ(value("SELECT doris_password LIKE 'sealed:1:%' AND rating_database_url LIKE"
                    " 'sealed:1:%' FROM chf.setting"),
              "t");
    EXPECT_EQ(value("SELECT count(*) FROM common.history_change"
                    " WHERE (coalesce(old_value, '') || coalesce(new_value, '')) LIKE '%secret%'"),
              "0");
    EXPECT_EQ(nodes->history("chf")[0].at("changes")[0].at("new"), (json{{"secret", true}}));
    EXPECT_EQ(nodes->one("chf")->at("settings").at("doris_password"), "more-secret");
    // A credential by the console's schemas, whatever is in it.
    change("chf", {{"redis_url", "tcp://elsewhere:6379"}});
    EXPECT_EQ(value("SELECT redis_url LIKE 'sealed:1:%' FROM chf.setting"), "t");
    EXPECT_EQ(nodes->history("chf")[0].at("changes")[0].at("new"), (json{{"secret", true}}));
    store.data.clear();
    EXPECT_EQ(start("chf", initial).at("settings").at("doris_password"), "more-secret");
}

TEST_F(SettingsInTables, AValueWithoutAPlaceIsRefusedAndNothingChanges) {
    start("amf", shipped("amf"));
    nodes->synchronize();
    EXPECT_EQ(status_of([&] { change("amf", {{"no_such_setting", 1}}); }), 400);
    EXPECT_EQ(status_of([&] { change("amf", {{"max_tps", "many"}}); }), 400);
    EXPECT_EQ(status_of([&] { change("amf", {{"nssf_slices_refresh_seconds", 1.5}}); }), 400);
    EXPECT_EQ(value("SELECT version FROM common.node"), "0");
    EXPECT_EQ(nodes->one("amf")->at("version"), 0);
}

TEST_F(SettingsInTables, TwoOperatorsDoNotOverwriteEachOther) {
    start("amf", shipped("amf"));
    const auto settings = nodes->one("amf")->at("settings");
    const auto before = store.data;
    change("amf", {{"max_tps", 1}});
    store.data = before; // the other instance of node-config still sees the old one in etcd
    EXPECT_EQ(status_of([&] {
                  nodes->change("amf", {{"by", "ben"}, {"version", 0}, {"settings", settings}});
              }),
              409);
    EXPECT_EQ(value("SELECT max_tps FROM amf.setting"), "1");
}

TEST(SettingsWithoutPostgres, FunctionsStartAndOnlyChangesWait) {
    Memory store;
    SettingsTables tables("postgresql://nobody@127.0.0.1:1/none?connect_timeout=1", test_ring());
    Nodes nodes(store, test_ring(), [] { return 1'000'000; }, &tables);
    const json initial{{"max_tps", 1}};
    for (const auto* component : {"amf", "a-program-without-tables"}) {
        const auto out = nodes.start(
            component,
            {{"component", component}, {"instance", "1"}, {"host", "h"}, {"initial", initial}});
        EXPECT_EQ(out.at("settings"), initial);
    }
    const json body{{"by", "anna"}, {"version", 0}, {"settings", {{"max_tps", 2}}}};
    EXPECT_THROW(nodes.change("amf", body), node_config::StoreUnavailable);
    EXPECT_EQ(nodes.one("amf")->at("version"), 0);
    EXPECT_EQ(nodes.change("a-program-without-tables", body).at("version"), 1);
}
