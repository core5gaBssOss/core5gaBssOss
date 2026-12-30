// ADR-1022: the settings of the nodes in one distributed place, and the databases they name.

#include <arpa/inet.h>
#include <chrono>
#include <cstdlib>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "nf_config/databases.hpp"
#include "nf_config/nf_config.hpp"
#include "node_config_memory.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using node_config::Nodes;
using node_config::Refused;
using node_config_test::Memory;
using node_config_test::test_ring;

struct NodeConfig : ::testing::Test {
    Memory store;
    std::int64_t now = 1'000'000;
    Nodes nodes{store, test_ring(), [this] { return now; }};

    json start(const std::string& instance, const json& initial, const std::string& host = "h1") {
        return nodes.start(
            "udr",
            {{"component", "udr"}, {"instance", instance}, {"host", host}, {"initial", initial}});
    }
    bool told_to_restart(const std::string& instance, const std::string& host = "h1") {
        return nodes.report("udr", {{"instance", instance}, {"host", host}}).at("restart");
    }
    int status_of(const auto& work) {
        try {
            work();
        } catch (const Refused& e) {
            return e.status;
        }
        return 0;
    }
};

const json kInitial{{"port", 7781},
                    {"pool", 8},
                    {"url", "postgresql://udr:very-secret@db/udr"},
                    {"limits", {{"a", 1}, {"b", 2}}}};

json with(json settings, const json& patch) {
    settings.merge_patch(patch);
    return settings;
}

} // namespace

TEST_F(NodeConfig, ANodeRunsWithItsInitialSettingsUntilAnOperatorChangesOne) {
    EXPECT_EQ(start("i1", kInitial), (json{{"version", 0}, {"settings", kInitial}}));
    const auto wanted = with(kInitial, {{"limits", {{"a", 5}}}});
    EXPECT_EQ(nodes.change("udr", {{"by", "ann"}, {"version", 0}, {"settings", wanted}}),
              (json{{"version", 1}}));
    EXPECT_EQ(start("i2", kInitial), (json{{"version", 1}, {"settings", wanted}}));
    EXPECT_EQ(nodes.one("udr")->at("changed").dump(), R"([["limits","a"]])");
}

TEST_F(NodeConfig, ANewReleaseBringsNewSettingsAndKeepsTheOperatorsChanges) {
    start("i1", kInitial);
    auto wanted = with(kInitial, {{"limits", {{"a", 5}}}, {"pool", nullptr}});
    nodes.change("udr", {{"by", "ann"}, {"version", 0}, {"settings", wanted}});
    const auto release = with(kInitial, {{"limits", {{"c", 3}}}, {"new", true}});
    const auto settings = start("i2", release).at("settings");
    EXPECT_EQ(settings.at("limits"), (json{{"a", 5}, {"b", 2}, {"c", 3}}));
    EXPECT_EQ(settings.at("new"), true);
    EXPECT_FALSE(settings.contains("pool"));
    // An object that the release no longer has does not come back.
    auto without = release;
    without.erase("limits");
    EXPECT_FALSE(start("i3", without).at("settings").contains("limits"));
}

TEST_F(NodeConfig, NothingReadableIsStored) {
    start("i1", kInitial);
    nodes.change("udr",
                 {{"by", "ann"},
                  {"version", 0},
                  {"settings", with(kInitial, {{"url", "postgresql://udr:other-secret@db/udr"}})}});
    for (const auto& [key, entry] : store.data) {
        EXPECT_EQ(entry.value.find("secret"), std::string::npos) << key;
    }
    // Sealed for its own node: the settings of one node do not open as those of another.
    store.data["/node-config/v1/settings/udm"] = store.data["/node-config/v1/settings/udr"];
    EXPECT_THROW(nodes.one("udm"), std::runtime_error);
}

TEST_F(NodeConfig, TwoOperatorsDoNotOverwriteEachOther) {
    start("i1", kInitial);
    const auto change = [&](int version, const json& patch) {
        return status_of([&] {
            nodes.change(
                "udr", {{"by", "ann"}, {"version", version}, {"settings", with(kInitial, patch)}});
        });
    };
    EXPECT_EQ(change(0, {{"pool", 9}}), 0);
    EXPECT_EQ(change(0, {{"pool", 10}}), 409);
    EXPECT_EQ(change(1, {{"port", 1}}), 409) << "the node's own address stays in its file";
    EXPECT_EQ(nodes.one("udr")->at("settings").at("pool"), 9);
    EXPECT_EQ(status_of([&] {
                  nodes.change("amf", {{"by", "ann"}, {"version", 0}, {"settings", kInitial}});
              }),
              404);
}

TEST_F(NodeConfig, AnInstanceThatIsSilentCountsAsLost) {
    start("i1", kInitial);
    EXPECT_TRUE(nodes.all().at(0).at("instances").at(0).at("running"));
    now += 36'000;
    EXPECT_FALSE(nodes.all().at(0).at("instances").at(0).at("running"));
    start("i2", kInitial); // the same machine: takes the place of the lost one
    ASSERT_EQ(nodes.all().at(0).at("instances").size(), 1U);
    nodes.stopped("udr", {{"instance", "i2"}});
    EXPECT_TRUE(nodes.all().at(0).at("instances").empty());
}

TEST_F(NodeConfig, ARestartTakesOneInstanceAfterTheOther) {
    start("i1", kInitial, "h1");
    start("i2", kInitial, "h2");
    now += 1000;
    nodes.restart("udr", {{"by", "ann"}});
    EXPECT_FALSE(told_to_restart("i2", "h2"));
    EXPECT_TRUE(told_to_restart("i1", "h1"));
    nodes.stopped("udr", {{"instance", "i1"}});
    EXPECT_FALSE(told_to_restart("i2", "h2")) << "the first one is not back yet";
    now += 1000;
    start("i1", kInitial, "h1");
    EXPECT_TRUE(told_to_restart("i2", "h2"));
    nodes.stopped("udr", {{"instance", "i2"}});
    now += 1000;
    start("i2", kInitial, "h2");
    EXPECT_FALSE(told_to_restart("i1", "h1"));
    EXPECT_FALSE(told_to_restart("i2", "h2"));
    EXPECT_FALSE(nodes.all().at(0).at("restartAsked"));
}

// ADR-1029
TEST_F(NodeConfig, ARunningNodeGetsTheSettingsThatItHasNotSeen) {
    const auto version = start("i1", kInitial).at("version");
    const auto report = [&](const json& seen) {
        return nodes.report("udr", {{"instance", "i1"}, {"host", "h1"}, {"seen", seen}});
    };
    EXPECT_FALSE(report(version).contains("settings"));
    nodes.change(
        "udr", {{"by", "ann"}, {"version", version}, {"settings", with(kInitial, {{"pool", 9}})}});
    const auto told = report(version);
    EXPECT_EQ(told.at("settings").at("pool"), 9);
    EXPECT_FALSE(told.at("restart"));
    EXPECT_FALSE(report(told.at("version")).contains("settings"));
    EXPECT_FALSE(nodes.report("udr", {{"instance", "i1"}, {"host", "h1"}}).contains("settings"))
        << "a program of an older release does not ask";
}

TEST_F(NodeConfig, ANodeIsNotRestartedWithASettingThatItRefuses) {
    start("i1", kInitial);
    const auto report = [&](const json& refused) {
        nodes.report("udr", {{"instance", "i1"}, {"host", "h1"}, {"refused", refused}});
    };
    report({{"pool", "below 0"}});
    EXPECT_EQ(status_of([&] { nodes.restart("udr", {{"by", "ann"}}); }), 409);
    report(json::object());
    EXPECT_EQ(status_of([&] { nodes.restart("udr", {{"by", "ann"}}); }), 0);
}

TEST_F(NodeConfig, ANodeThatDoesNotRunCannotBeRestarted) {
    start("i1", kInitial);
    now += 60'000;
    EXPECT_EQ(status_of([&] { nodes.restart("udr", {{"by", "ann"}}); }), 409);
}

TEST(LiveSettings, ATakerGetsItsChangesAndTheRestWaits) {
    nf_config::LiveSettings live;
    live.start({{"pool", 8}, {"limit", 0}, {"old", 1}}, 3);
    std::vector<json> taken;
    auto limit = live.on_change({"limit", "burst"}, [&](const json& s) { taken.push_back(s); });
    EXPECT_EQ(live.report().at("live"), json::array({"burst", "limit"}));

    live.change_to({{"pool", 9}, {"limit", 50}, {"burst", 5}}, 4);
    ASSERT_EQ(taken.size(), 1U) << "both together";
    EXPECT_EQ(taken[0], (json{{"pool", 8}, {"limit", 50}, {"burst", 5}, {"old", 1}}))
        << "what waits is not shown as if it ran";
    EXPECT_EQ(live.report().at("waiting"), json::array({"old", "pool"}));
    EXPECT_EQ(live.report().at("version"), 3);
    EXPECT_EQ(live.report().at("seen"), 4);

    // The operator takes back what waits.
    live.change_to({{"pool", 8}, {"limit", 50}, {"burst", 5}, {"old", 1}}, 5);
    EXPECT_EQ(taken.size(), 1U);
    EXPECT_TRUE(live.report().at("waiting").empty());
    EXPECT_EQ(live.report().at("version"), 5);

    live.change_to({{"pool", 8}, {"limit", 50}, {"old", 1}}, 6);
    ASSERT_EQ(taken.size(), 2U);
    EXPECT_FALSE(taken[1].contains("burst")) << "a setting that is gone";
}

TEST(LiveSettings, WhatATakerRefusesDoesNotRun) {
    nf_config::LiveSettings live;
    live.start({{"limit", 1}}, 1);
    int good = 0;
    auto taker = live.on_change({"limit"}, [&](const json& s) {
        if (s.at("limit") < 0) {
            throw std::runtime_error("below 0");
        }
        ++good;
    });
    live.change_to({{"limit", -1}}, 2);
    EXPECT_EQ(live.report().at("refused").at("limit"), "below 0");
    EXPECT_EQ(live.report().at("version"), 1);
    live.change_to({{"limit", 2}}, 3);
    EXPECT_EQ(good, 1);
    EXPECT_TRUE(live.report().at("refused").empty());
    EXPECT_EQ(live.report().at("version"), 3);
}

TEST(LiveSettings, ATakerCanLeaveAChangeToTheRestart) {
    nf_config::LiveSettings live;
    live.start({{"peers", 1}}, 1);
    auto taker = live.on_change(
        {"peers"}, [](const json&) { throw nf_config::LiveSettings::NeedsRestart("an address"); });
    live.change_to({{"peers", 2}}, 2);
    EXPECT_EQ(live.report().at("waiting"), json::array({"peers"}));
    EXPECT_TRUE(live.report().at("refused").empty());
}

TEST(LiveSettings, AChangeBeforeTheTakerIsThereIsNotLost) {
    nf_config::LiveSettings live;
    live.start({{"limit", 1}}, 1);
    live.change_to({{"limit", 2}}, 2);
    EXPECT_EQ(live.report().at("waiting"), json::array({"limit"}));
    json got;
    {
        auto taker = live.on_change({"limit"}, [&](const json& s) { got = s.at("limit"); });
        EXPECT_EQ(got, 2);
        EXPECT_TRUE(live.report().at("waiting").empty());
    }
    live.change_to({{"limit", 3}}, 3);
    EXPECT_EQ(got, 2) << "after its end it is not called";
    EXPECT_EQ(live.report().at("waiting"), json::array({"limit"}));
}

TEST(NodeAgent, AnEnvironmentVariableIsAnInitialSetting) {
    ::setenv("NODE_TEST_POOL", "12", 1);
    ::setenv("NODE_TEST_URL", "tcp://valkey:6379", 1);
    const auto got = nf_config::with_environment("node-test", {{"pool", 8}, {"url", ""}, {"x", 1}});
    EXPECT_EQ(got, (json{{"pool", 12}, {"url", "tcp://valkey:6379"}, {"x", 1}}));
    // Once the settings are central the variable is read no more, else no change would take effect.
    EXPECT_EQ(nf_config::require<int>({{"pool", 20}}, "pool", "NODE_TEST_POOL"), 12);
    nf_config::NodeFacts::instance().set_central({"NODE_TEST_POOL"});
    EXPECT_EQ(nf_config::require<int>({{"pool", 20}}, "pool", "NODE_TEST_POOL"), 20);
    nf_config::NodeFacts::instance().set_central({});
    ::unsetenv("NODE_TEST_POOL");
    ::unsetenv("NODE_TEST_URL");
}

TEST(NodeAgent, ASecondInstanceHasSettingsOfItsOwn) {
    EXPECT_EQ(nf_config::node_name("nwdaf", "/c/nwdaf-mtlf.json"), "nwdaf-mtlf");
    EXPECT_EQ(nf_config::node_name("li-admf", "/c/li-admf.compose.json"), "li-admf");
    EXPECT_EQ(nf_config::node_name("udr", "/c/other.json"), "udr");
}

TEST(Databases, AreFoundInTheSettingsWithoutTheirPasswords) {
    const auto found = nf_config::databases_of(
        {{"rating_database_url", "postgresql://chf:s3cret@pg:5433/charging"},
         {"redis_url", "tcp://valkey:6379/2"},
         {"redis_user", "chf"},
         {"doris_host", "doris"},
         {"doris_port", 9031},
         {"doris_user", "root"},
         {"doris_password", "s3cret"},
         {"doris_database", "chf_cdr"},
         {"self_base_url", "https://chf:1"}});
    ASSERT_EQ(found.size(), 3U); // in the order of the settings' names
    EXPECT_EQ(found[0].kind + found[0].host + found[0].name + found[0].user,
              "Dorisdorischf_cdrroot");
    EXPECT_EQ(found[0].port, 9031);
    EXPECT_EQ(found[1].kind + found[1].host + found[1].name + found[1].user,
              "PostgreSQLpgchargingchf");
    EXPECT_EQ(found[1].port, 5433);
    EXPECT_EQ(found[2].kind + found[2].host + found[2].name + found[2].user, "Valkeyvalkey2chf");
}

TEST(Databases, MoveWithoutTheirPasswordBeingEntered) {
    const json config{{"database_url", "postgresql://udr:s3cret@pg:5432/udr?sslmode=require"},
                      {"redis_url", "tcp://valkey:6379"},
                      {"doris_host", "doris"},
                      {"doris_port", 9030}};
    const auto changed = [&](const char* setting, const json& change) {
        return nf_config::with_database(config, setting, change).at(setting).get<std::string>();
    };
    EXPECT_EQ(changed("database_url", {{"host", "pg2"}, {"port", 5433}}),
              "postgresql://udr:s3cret@pg2:5433/udr?sslmode=require");
    EXPECT_EQ(changed("database_url", {{"user", "u2"}, {"password", "p@:/ss"}}),
              "postgresql://u2:p%40%3A%2Fss@pg:5432/udr?sslmode=require");
    EXPECT_EQ(changed("redis_url", {{"host", "v2"}, {"name", "3"}}), "tcp://v2:6379/3");
    EXPECT_EQ(nf_config::with_database(config, "doris_host", {{"port", 9031}}).at("doris_port"),
              9031);
    for (const auto& bad : {json{{"host", "a/b"}}, json{{"port", 0}}, json{{"name", "x?y"}}}) {
        EXPECT_THROW(changed("database_url", bad), std::invalid_argument) << bad;
    }
    EXPECT_THROW(nf_config::with_database(config, "none", {}), std::invalid_argument);
}

// ADR-1023: a primary and its standby, or the watchers of a Valkey.
TEST(Databases, HaveSeveralServers) {
    const json config{{"database_url", "postgresql://chf@pg1:5432,pg2:5432/charging?sslmode=x"},
                      {"redis_url", "tcp://v1:26379,v2:26379/1?sentinel=core"}};
    const auto found = nf_config::databases_of(config);
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].host + " " + found[0].name + " " + found[0].user,
              "pg1:5432,pg2:5432 charging chf");
    EXPECT_EQ(found[1].host + " " + found[1].name, "v1:26379,v2:26379 1");
    EXPECT_EQ(nf_config::with_database(config, "database_url", {{"host", "pg1:5432,pg3:5432"}})
                  .at("database_url"),
              "postgresql://chf@pg1:5432,pg3:5432/charging?sslmode=x");
    EXPECT_EQ(nf_config::with_database(config, "database_url", {{"host", "pg"}, {"port", 5433}})
                  .at("database_url"),
              "postgresql://chf@pg:5433/charging?sslmode=x");
    EXPECT_EQ(
        nf_config::with_database(config, "redis_url", {{"host", "v1:1,v3:2"}}).at("redis_url"),
        "tcp://v1:1,v3:2/1?sentinel=core");
}

TEST(Databases, AnswerOnlyInTheirOwnProtocol) {
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    socklen_t size = sizeof(address);
    ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
    ::listen(listener, 4);
    const auto ask = [&](const std::string& kind, const std::string& answer) {
        std::thread server([&] {
            const int peer = ::accept(listener, nullptr, nullptr);
            (void)::send(peer, answer.data(), answer.size(), MSG_NOSIGNAL);
            char buffer[64];
            (void)::recv(peer, buffer, sizeof(buffer), 0);
            ::close(peer);
        });
        const auto ms = nf_config::ask_database(
            {kind, "", "127.0.0.1", ::ntohs(address.sin_port), "", ""}, std::chrono::seconds(2));
        server.join();
        return ms.has_value();
    };
    EXPECT_TRUE(ask("PostgreSQL", "N"));
    EXPECT_TRUE(ask("Valkey", "-NOAUTH Authentication required.\r\n"));
    EXPECT_TRUE(ask("Doris",
                    std::string("\x4a\0\0\0\x0a"
                                "5.7",
                                8)));
    EXPECT_FALSE(ask("PostgreSQL", "HTTP/1.1 400"));
    EXPECT_FALSE(ask("Valkey", "HTTP/1.1 400"));
    ::close(listener);
    EXPECT_FALSE(nf_config::ask_database({"Valkey", "", "127.0.0.1", 1, "", ""},
                                         std::chrono::milliseconds(300)));
}
