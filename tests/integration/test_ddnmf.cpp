// ADR-0928: the 5G DDNMF, open 5G ProSe direct discovery on PC3a (TS 24.554 6.2.2, 6.2.4, 6.2.8)
// and its charging on N48 (TS 32.277 5.4.2.2). First its parts alone, then PC3a with phones that
// have a key, last all of it through the real nrf, udr, udm, aanf, chf and ddnmf, where the product
// catalogue and the balance are scripted and each step ends on the money: 0.05 each.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>
#include <openssl/ssl.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <numeric>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "aka_crypto/akma.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "app_keys/key_source.hpp"
#include "charging.hpp"
#include "codes.hpp"
#include "entries.hpp"
#include "event_charging/event_charging.hpp"
#include "messages.hpp"
#include "pc3a_listener.hpp"
#include "scripted_bss.hpp"
#include "service.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;
using Octets = std::vector<std::uint8_t>;

constexpr ddnmf::Plmn kHome{.mcc = 999, .mnc = 70};
const std::string kGame = "mcc999.mnc070.ProSeApp.Games.Tag";
const std::string kOsId = "00112233445566778899aabbccddeeff";
const std::string kApp = "org.example.tag";
const std::string kNs = "urn:3GPP:ns:5GProSe:Discovery:2021";

std::string message_of(const std::string& body) {
    return R"(<?xml version="1.0" encoding="UTF-8"?><prose-discovery-message xmlns=")" + kNs +
           "\">" + body + "</prose-discovery-message>";
}
std::string request_of(int transaction,
                       int command,
                       const std::string& id = kGame,
                       const std::string& extra = "",
                       int entry = 0,
                       const std::string& app = kApp) {
    // The order of the elements is the schema's.
    return message_of(
        "<DISCOVERY_REQUEST><discovery-request><transaction-ID>" + std::to_string(transaction) +
        "</transaction-ID><command>" + std::to_string(command) +
        "</command><ProSe-Application-ID>" + id +
        "</ProSe-Application-ID><application-identity><OS-ID>" + kOsId + "</OS-ID><OS-App-ID>" +
        app + "</OS-App-ID></application-identity><discovery-entry-ID>" + std::to_string(entry) +
        "</discovery-entry-ID>" + extra + "</discovery-request></DISCOVERY_REQUEST>");
}
std::string report_of(int transaction,
                      const Octets& heard,
                      std::uint32_t counter,
                      const std::string& mnc = "70",
                      const std::string& metadata = "true") {
    std::array<std::uint8_t, 4> octets{static_cast<std::uint8_t>(counter >> 24U),
                                       static_cast<std::uint8_t>(counter >> 16U),
                                       static_cast<std::uint8_t>(counter >> 8U),
                                       static_cast<std::uint8_t>(counter)};
    return message_of("<MATCH_REPORT><match-report><transaction-ID>" + std::to_string(transaction) +
                      "</transaction-ID><ProSe-PC5-discovery-message>" + aka_crypto::to_hex(heard) +
                      "</ProSe-PC5-discovery-message><Monitored-PLMN-ID><mcc>999</mcc><mnc>" + mnc +
                      "</mnc></Monitored-PLMN-ID><UTC-based-counter>" + aka_crypto::to_hex(octets) +
                      "</UTC-based-counter><Metadata-flag>" + metadata +
                      "</Metadata-flag></match-report></MATCH_REPORT>");
}

// The first element of this name; "" if there is none.
std::string value(const std::string& xml, const std::string& name) {
    const auto from = xml.find("<" + name + ">");
    if (from == std::string::npos) {
        return "";
    }
    const auto start = from + name.size() + 2;
    return xml.substr(start, xml.find("</" + name + ">", start) - start);
}
int cause_of(const std::string& xml) {
    const auto text = value(xml, "PC3a-control-protocol-cause-value");
    return text.empty() ? 0 : std::stoi(text);
}

std::uint32_t counter_now() {
    return static_cast<std::uint32_t>(std::time(nullptr) + 2'208'988'800);
}
// What a phone sends on PC5 with the answer to its announce request.
Octets announcement(const std::string& answer, std::uint32_t counter, const Octets& metadata = {}) {
    Octets out{0x41, static_cast<std::uint8_t>(counter & 0x0FU), 0, 0, 0, 0};
    const auto code = aka_crypto::from_hex(value(answer, "ProSe-Application-Code")).value();
    out.insert(out.end(), code.begin(), code.end());
    if (!metadata.empty()) {
        out.push_back(0x7A);
        out.push_back(static_cast<std::uint8_t>(metadata.size() >> 8U));
        out.push_back(static_cast<std::uint8_t>(metadata.size()));
        out.insert(out.end(), metadata.begin(), metadata.end());
    }
    const auto key = aka_crypto::from_hex<16>(value(answer, "discovery-key")).value();
    const auto mic = ddnmf::mic_of(key, counter, out).value();
    std::ranges::copy(mic, out.begin() + 2);
    return out;
}

} // namespace

TEST(DdnmfCodes, ReadsApplicationIds) {
    using Scope = ddnmf::ApplicationId::Scope;
    const auto own = ddnmf::parse_application_id("mcc345.mnc012.ProSeApp.Food.Restaurants.Italian");
    ASSERT_TRUE(own); // the example of TS 23.003 24.2.4
    EXPECT_EQ(own->scope, Scope::Plmn);
    EXPECT_EQ(own->plmn, (ddnmf::Plmn{345, 12}));
    EXPECT_FALSE(own->wild);
    EXPECT_EQ(ddnmf::parse_application_id("mcc345.mnc*.ProSeApp.Food")->scope, Scope::Country);
    EXPECT_EQ(ddnmf::parse_application_id("mcc*.mnc*.ProSeApp.Food")->scope, Scope::Global);
    EXPECT_TRUE(ddnmf::parse_application_id("mcc345.mnc012.ProSeApp.Food.*")->wild);
    for (const char* bad : {"",
                            "mcc345.mnc012",
                            "mcc345.mnc012.Food",
                            "mcc45.mnc012.ProSeApp.Food",
                            "mcc3x5.mnc012.ProSeApp.Food",
                            "mcc*.mnc012.ProSeApp.Food",
                            "mcc345.mnc012.ProSeApp..Food",
                            "mcc345.mnc012.ProSeApp."}) {
        EXPECT_FALSE(ddnmf::parse_application_id(bad)) << bad;
    }
}

TEST(DdnmfCodes, ACodeHasTheNetworkTheApplicationAndTheAnnouncer) {
    const ddnmf::Secret secret{1, 2, 3};
    const std::array<std::uint8_t, 6> anna{1, 2, 3, 4, 5, 6};
    const std::array<std::uint8_t, 6> ben{6, 5, 4, 3, 2, 1};
    const auto one = ddnmf::make_code(kHome, kGame, secret, anna, 0x0102);
    // TS 23.003 24.3: "11", N = 0, E = 1, then 999 and 70 with 10 bits each.
    EXPECT_EQ(aka_crypto::to_hex(one).substr(0, 6), "df9c46");
    EXPECT_EQ(aka_crypto::to_hex(one).substr(30), "0102030405060102");
    EXPECT_EQ(ddnmf::plmn_of(one), kHome);
    EXPECT_EQ(ddnmf::metadata_index_of(one), 0x0102);

    const auto masked = [](ddnmf::Code code) {
        const auto mask = ddnmf::application_mask();
        for (std::size_t i = 0; i < code.size(); ++i) {
            code[i] &= mask[i];
        }
        return code;
    };
    EXPECT_EQ(masked(one), masked(ddnmf::make_code(kHome, kGame, secret, ben, 7)));
    EXPECT_NE(masked(one), masked(ddnmf::make_code(kHome, kGame + "2", secret, anna, 0x0102)));
    EXPECT_NE(masked(one), masked(ddnmf::make_code(kHome, kGame, {9}, anna, 0x0102)))
        << "who does not know the secret cannot tell the codes of an application";
}

// Computed with Python's hmac from the text of TS 33.503 A.6, not with the code under test.
TEST(DdnmfCodes, TheMicIsThatOfTheSpecification) {
    ddnmf::DiscoveryKey key{};
    std::iota(key.begin(), key.end(), std::uint8_t{0});
    Octets message{0x41, 0x06, 0xFF, 0xFF, 0xFF, 0xFF, 0xDF, 0x9C, 0x46};
    for (std::uint8_t i = 0; i < 20; ++i) {
        message.push_back(i);
    }
    EXPECT_EQ(aka_crypto::to_hex(ddnmf::mic_of(key, 0xEE123456, message).value()), "93e290e8");
    EXPECT_FALSE(ddnmf::mic_of(key, 0, Octets(5)));

    const auto read = ddnmf::parse_discovery_message(message);
    ASSERT_TRUE(read);
    EXPECT_EQ(read->counter_bits, 6);
    EXPECT_EQ(aka_crypto::to_hex(read->mic), "ffffffff");
    EXPECT_EQ(aka_crypto::to_hex(read->code).substr(0, 8), "df9c4600");
    EXPECT_EQ(ddnmf::utc_counter(0), 2'208'988'800U);

    auto with_metadata = message;
    with_metadata.insert(with_metadata.end(), {0x7A, 0x00, 0x02, 'h', 'i'});
    EXPECT_TRUE(ddnmf::parse_discovery_message(with_metadata));
    with_metadata.pop_back();
    EXPECT_FALSE(ddnmf::parse_discovery_message(with_metadata)) << "its length is wrong";
    for (std::size_t size = 0; size < message.size(); ++size) {
        EXPECT_FALSE(ddnmf::parse_discovery_message(std::span(message).first(size))) << size;
    }
    message[0] = 0x81; // restricted discovery
    EXPECT_FALSE(ddnmf::parse_discovery_message(message));
}

TEST(DdnmfMessages, ReadsWhatAPhoneSends) {
    const auto request = ddnmf::parse_request(request_of(7,
                                                         1,
                                                         kGame,
                                                         "<Requested-Timer>30</Requested-Timer>"
                                                         "<metadata>a &amp; b</metadata>"
                                                         "<Announcing-PLMN-ID><mcc>999</mcc><mnc>"
                                                         "70</mnc></Announcing-PLMN-ID>"));
    ASSERT_TRUE(request);
    EXPECT_FALSE(request->match_report);
    ASSERT_EQ(request->transactions.size(), 1U);
    const auto& one = std::get<ddnmf::DiscoveryRequest>(request->transactions[0]);
    EXPECT_EQ(one.transaction, 7);
    EXPECT_EQ(one.command, 1);
    EXPECT_EQ(one.application_id, kGame);
    EXPECT_EQ(one.os_id, kOsId);
    EXPECT_EQ(one.os_app_id, kApp);
    EXPECT_EQ(one.timer, 30);
    EXPECT_EQ(one.metadata, "a & b");
    EXPECT_EQ(one.announcing_plmn, kHome);

    const auto report = ddnmf::parse_request(report_of(8, {0x41, 0x02}, 0x01020304));
    ASSERT_TRUE(report && report->match_report);
    const auto& match = std::get<ddnmf::MatchReport>(report->transactions.at(0));
    EXPECT_EQ(match.message, (Octets{0x41, 0x02}));
    EXPECT_EQ(match.counter, 0x01020304U);
    EXPECT_TRUE(match.metadata);

    // What has a transaction ID can be answered, the rest cannot.
    const auto bad = ddnmf::parse_request(request_of(9,
                                                     1,
                                                     kGame,
                                                     "<Requested-Timer>x"
                                                     "</Requested-Timer>"));
    ASSERT_TRUE(bad);
    EXPECT_EQ(std::get<ddnmf::Unreadable>(bad->transactions.at(0)).transaction, 9);
    std::string many;
    for (int i = 0; i < 17; ++i) {
        many += "<discovery-request><transaction-ID>1</transaction-ID></discovery-request>";
    }
    for (const auto& text :
         {std::string(),
          std::string("<a/>"),
          std::string("<prose-discovery-message><DISCOVERY_REQUEST/></prose-discovery-message>"),
          message_of("<DISCOVERY_REQUEST></DISCOVERY_REQUEST>"),
          message_of("<DISCOVERY_REQUEST><discovery-request/></DISCOVERY_REQUEST>"),
          message_of("<DISCOVERY_REQUEST>" + many + "</DISCOVERY_REQUEST>"),
          message_of("<DISCOVERY_REQUEST>"),
          "<!DOCTYPE a [<!ENTITY b \"c\">]>" + request_of(1, 1).substr(38)}) {
        EXPECT_FALSE(ddnmf::parse_request(text)) << text;
    }
}

TEST(DdnmfCharging, IsAChargingDataRequestOfTs32291) {
    const auto checked = [](json part) {
        part["nfConsumerIdentification"] = {{"nodeFunctionality", "5G_DDNMF"}};
        part["invocationTimeStamp"] = "2026-12-27T00:00:00Z";
        part["invocationSequenceNumber"] = 1;
        return json(part.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>());
    };
    const auto plmn = ddnmf::plmn_json(kHome, 2);
    EXPECT_EQ(plmn, (json{{"mcc", "999"}, {"mnc", "70"}}));
    const ddnmf::Event heard{.kind = ddnmf::EventKind::MatchReport,
                             .supi = "imsi-2",
                             .application_id = kGame,
                             .os_app_id = {},
                             .monitored_plmn = kHome,
                             .unix_seconds = 0};
    const auto used = checked(ddnmf::service_part(heard, plmn, 7, ddnmf::Units::Used));
    const auto& info = used.at("proSeChargingInformation");
    EXPECT_EQ(info.at("proseEventType"), "MATCH_REPORT");
    EXPECT_EQ(info.at("proseFunctionality"), "DIRECT_DISCOVERY");
    EXPECT_EQ(info.at("directDiscoveryModel"), "MODEL_A");
    EXPECT_EQ(info.at("roleOfUE"), "MONITORING_UE");
    EXPECT_EQ(info.at("proseApplicationID"), kGame);
    EXPECT_EQ(info.at("monitoredPlmnIdentifier"), plmn);
    EXPECT_EQ(info.at("announcingUeHplmnIdentifier"), plmn);
    EXPECT_FALSE(info.contains("ApplicationId"));
    const auto& usage = used.at("multipleUnitUsage").at(0);
    EXPECT_EQ(usage.at("ratingGroup"), 7);
    EXPECT_EQ(usage.at("usedUnitContainer").at(0).at("serviceSpecificUnits"), 1);
    EXPECT_FALSE(
        ddnmf::service_part(heard, plmn, 0, ddnmf::Units::Used).contains("multipleUnitUsage"));
}

TEST(DdnmfPermission, FollowsTheSubscription) {
    const auto of = [](const json& data) {
        const auto out = ddnmf::permission_of(data, kHome);
        return std::string(out.announce ? "a" : "") + (out.monitor ? "m" : "");
    };
    const json auth{{"proseDirectDiscoveryAuth", "AUTHORIZED"}};
    const auto allowed = [&](const char* mnc, const json& what) {
        return json{{"proseServiceAuth", auth},
                    {"proseAllowedPlmn",
                     json::array({json{{"visitedPlmn", {{"mcc", "999"}, {"mnc", mnc}}},
                                       {"proseDirectAllowed", what}}})}};
    };
    EXPECT_EQ(of(json::object()), "");
    EXPECT_EQ(of({{"proseServiceAuth", {{"proseDirectDiscoveryAuth", "NOT_AUTHORIZED"}}}}), "");
    EXPECT_EQ(of({{"proseServiceAuth", auth}}), "am");
    EXPECT_EQ(of(allowed("70", json::array({"MONITOR"}))), "m");
    EXPECT_EQ(of(allowed("70", json::array({"ANNOUNCE"}))), "a");
    EXPECT_EQ(of(allowed("71", json::array({"ANNOUNCE", "MONITOR"}))), "") << "another network";
}

namespace {

class MemoryState final : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

class FakeSubscriptions final : public ddnmf::Subscriptions {
public:
    tl::expected<ddnmf::Permission, std::string> of(const std::string&) override {
        if (!up) {
            return tl::unexpected(std::string("down"));
        }
        return permission;
    }
    std::atomic<bool> up{true};
    ddnmf::Permission permission{.announce = true, .monitor = true};
};

class DdnmfService : public ::testing::Test {
protected:
    static ddnmf::Rules rules() {
        ddnmf::Rules out;
        out.home = kHome;
        out.applications = {{.os_id = kOsId, .os_app_id = kApp, .application_ids = {kGame}},
                            {.os_id = kOsId,
                             .os_app_id = "listener",
                             .application_ids = {kGame},
                             .announce = false}};
        return out;
    }
    void SetUp() override { restart(); }
    void restart() {
        service.reset();
        entries.emplace(state, kek, 3);
        service.emplace(rules(),
                        ddnmf::code_secret(kek),
                        *entries,
                        subscriptions,
                        charging,
                        [this](const char* what, const char* result) {
                            const std::lock_guard lock(mutex);
                            ++counts[std::string(what) + " " + result];
                        });
    }
    std::string ask(const std::string& supi, const std::string& xml) {
        const auto reply = service->handle(supi, xml);
        EXPECT_EQ(reply.status, 200);
        return reply.body;
    }

    const aka_crypto::Aes256Key kek{42};
    MemoryState state;
    FakeSubscriptions subscriptions;
    event_charging::Client charging{event_charging::Policy{.log_name = "test",
                                                           .what = "nothing",
                                                           .chf_base_url = "https://127.0.0.1:1"},
                                    {.node_functionality = "5G_DDNMF",
                                     .instance_id = "00000000-0000-4000-8000-000000000001",
                                     .plmn_id = nullptr},
                                    http2::TlsConfig{}};
    std::optional<ddnmf::Entries> entries;
    std::optional<ddnmf::Service> service;
    std::mutex mutex;
    std::map<std::string, int> counts;
};

} // namespace

TEST_F(DdnmfService, OnePhoneFindsAnother) {
    EXPECT_EQ(cause_of(ask("imsi-2", request_of(1, 2))), 17) << "nobody announces it yet";
    const auto anna = ask(
        "imsi-1",
        request_of(1, 1, kGame, "<Requested-Timer>30</Requested-Timer><metadata>Hi</metadata>"));
    EXPECT_EQ(value(anna, "transaction-ID"), "1");
    EXPECT_EQ(value(anna, "validity-timer-T5060"), "30") << "shorter, as asked";
    EXPECT_EQ(value(anna, "discovery-entry-ID"), "1");
    EXPECT_EQ(value(anna, "Max-Offset"), "16");
    EXPECT_EQ(value(anna, "discovery-key").size(), 32U);
    EXPECT_NE(anna.find("xmlns=\"" + kNs + "\"><DISCOVERY_RESPONSE><Current-Time>"),
              std::string::npos);
    const auto ben = ask("imsi-2", request_of(2, 2));
    EXPECT_EQ(value(ben, "TTL-timer-T5064"), "60");
    EXPECT_EQ(ben.find("discovery-key"), std::string::npos) << "a listener could announce with it";
    const auto code = value(anna, "ProSe-Application-Code");
    EXPECT_EQ(value(ben, "ProSe-Application-Code").substr(0, 30), code.substr(0, 30));
    EXPECT_EQ(value(ben, "ProSe-Application-Mask"), std::string(30, 'f') + std::string(16, '0'));

    const auto now = counter_now();
    const auto heard = announcement(anna, now);
    const auto found = ask("imsi-2", report_of(3, heard, now));
    EXPECT_EQ(value(found, "ProSe-Application-ID"), kGame);
    EXPECT_EQ(value(found, "validity-timer-T5072"), "60");
    EXPECT_EQ(value(found, "metadata"), "Hi");
    EXPECT_NE(found.find("<match-ack match-report-refresh-timer-T5074=\"10\">"), std::string::npos);
    EXPECT_EQ(value(ask("imsi-2", report_of(4, heard, now, "70", "false")), "metadata"), "")
        << "not asked for";

    // Kept over a restart, but never with its key in clear.
    for (const auto& [name, kept] : state.kept) {
        EXPECT_EQ(kept.find(value(anna, "discovery-key")), std::string::npos) << name;
    }
    restart();
    EXPECT_EQ(value(ask("imsi-2", report_of(5, heard, now)), "ProSe-Application-ID"), kGame);
    const aka_crypto::Aes256Key another{43};
    const ddnmf::Entries unreadable(state, another, 3);
    EXPECT_FALSE(unreadable.announced(kGame));
}

TEST_F(DdnmfService, AMatchThatIsNotRealIsRefused) {
    const auto anna = ask("imsi-1", request_of(1, 1));
    const auto now = counter_now();
    const auto heard = announcement(anna, now);
    int transaction = 10;
    const auto report = [&](const Octets& message, std::uint32_t counter, const char* mnc = "70") {
        return cause_of(ask("imsi-2", report_of(++transaction, message, counter, mnc)));
    };
    EXPECT_EQ(report(heard, now), 0);
    auto changed = heard;
    changed[2] ^= 1U;
    EXPECT_EQ(report(changed, now), 5) << "MIC";
    changed = heard;
    changed[28] ^= 1U; // the version of the metadata: known code, but not what was announced
    EXPECT_EQ(report(changed, now), 5);
    changed = heard;
    changed[10] ^= 1U;
    EXPECT_EQ(report(changed, now), 4) << "unknown code";
    EXPECT_EQ(report(heard, now + 1), 6) << "not the counter of this message";
    EXPECT_EQ(report(heard, now + 16), 5) << "the same 4 bits, another time";
    const auto old = now - 320;
    EXPECT_EQ(report(announcement(anna, old), old), 6);
    const auto later = now + 64;
    EXPECT_EQ(report(announcement(anna, later), later), 6);
    EXPECT_EQ(report({0x41}, now), 7);
    EXPECT_EQ(report(heard, now, "71"), 3) << "heard in another network";
    subscriptions.permission.monitor = false;
    EXPECT_EQ(report(heard, now), 3);
}

TEST_F(DdnmfService, WhoMayNotIsToldWhy) {
    int transaction = 20;
    const auto cause = [&](int command,
                           const std::string& id,
                           const std::string& extra = "",
                           int entry = 0,
                           const std::string& app = kApp) {
        return cause_of(ask("imsi-1", request_of(++transaction, command, id, extra, entry, app)));
    };
    EXPECT_EQ(cause(1, kGame, "", 0, "org.example.other"), 1);
    EXPECT_EQ(cause(1, kGame, "", 0, "listener"), 1) << "this app may only listen";
    EXPECT_EQ(cause(1, "mcc999.mnc070.ProSeApp.Games.Chess"), 2);
    EXPECT_EQ(cause(1, "mcc999.mnc071.ProSeApp.Games.Tag"), 2) << "of another network";
    EXPECT_EQ(cause(1, "Tag"), 2);
    EXPECT_EQ(cause(1, "mcc999.mnc*.ProSeApp.Games.Tag"), 8);
    EXPECT_EQ(cause(9, kGame), 7);
    EXPECT_EQ(cause(1, kGame, "<ACE-enabled-indicator>2</ACE-enabled-indicator>"), 12);
    EXPECT_EQ(
        cause(1, kGame, "<Announcing-PLMN-ID><mcc>001</mcc><mnc>01</mnc></Announcing-PLMN-ID>"), 3);
    EXPECT_EQ(cause(1, kGame, "<Requested-Timer>0</Requested-Timer>", 5), 10);
    EXPECT_EQ(cause_of(ask("imsi-1",
                           message_of("<DISCOVERY_REQUEST><restricted-discovery-request>"
                                      "<transaction-ID>1</transaction-ID>"
                                      "</restricted-discovery-request></DISCOVERY_REQUEST>"))),
              1);
    subscriptions.permission = {.announce = false, .monitor = true};
    EXPECT_EQ(cause(1, kGame), 3);
    subscriptions.permission.announce = true;
    subscriptions.up = false;
    EXPECT_EQ(service->handle("imsi-1", request_of(90, 1)).status, 503);
    subscriptions.up = true;
    EXPECT_EQ(cause_of(ask("imsi-1", request_of(90, 1))), 0) << "a 503 is not remembered";
    EXPECT_EQ(service->handle("imsi-1", "<a/>").status, 400);
}

TEST_F(DdnmfService, AnEntryIsRenewedChangedAndStopped) {
    const auto first = ask("imsi-1", request_of(1, 1));
    EXPECT_EQ(ask("imsi-1", request_of(1, 1)), first) << "the phone did not hear the answer";
    EXPECT_EQ(counts["announce ok"], 1);
    const auto code = value(first, "ProSe-Application-Code");

    const auto renewed = ask("imsi-1", request_of(2, 1, kGame, "", 1));
    EXPECT_EQ(value(renewed, "discovery-entry-ID"), "1");
    EXPECT_EQ(value(renewed, "ProSe-Application-Code"), code);
    const auto changed = ask("imsi-1", request_of(3, 5, kGame, "<metadata>new</metadata>", 1));
    EXPECT_EQ(value(changed, "discovery-key"), value(first, "discovery-key"));
    EXPECT_EQ(value(changed, "ProSe-Application-Code"), code.substr(0, 42) + "0001");
    EXPECT_EQ(counts["metadata ok"], 1);
    EXPECT_EQ(counts["announce ok"], 2) << "a change is not a new announcement";
    const auto now = counter_now();
    EXPECT_EQ(value(ask("imsi-2", report_of(1, announcement(changed, now), now)), "metadata"),
              "new");

    const std::string stop = "<Requested-Timer>0</Requested-Timer>";
    EXPECT_EQ(cause_of(ask("imsi-1", request_of(4, 2, kGame, stop, 1))), 10) << "not a filter";
    EXPECT_EQ(cause_of(ask("imsi-2", request_of(4, 1, kGame, stop, 1))), 10) << "not theirs";
    const auto stopped = ask("imsi-1", request_of(5, 1, kGame, stop, 1));
    EXPECT_EQ(value(stopped, "discovery-entry-ID"), "1");
    EXPECT_EQ(value(stopped, "ProSe-Application-Code"), "");
    EXPECT_TRUE(state.kept.empty());
    EXPECT_EQ(cause_of(ask("imsi-2", report_of(2, announcement(first, now), now))), 4);

    // At most three entries of one phone.
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(cause_of(ask("imsi-1", request_of(30 + i, 1))), 0);
    }
    EXPECT_EQ(cause_of(ask("imsi-1", request_of(33, 1))), 3);
}

namespace {

// A phone on PC3a: TLS 1.3 with this identity and key, HTTP/1.1. No answer: status 0.
class Phone {
public:
    struct Reply {
        int status = 0;
        std::string body;
        std::string type;
    };
    Phone(std::string identity, const Octets& key, int version = TLS1_3_VERSION)
        : identity_(std::move(identity)), key_(key) {
        auto* tls = tls_.native_handle();
        SSL_CTX_set_min_proto_version(tls, version);
        SSL_CTX_set_max_proto_version(tls, version);
        SSL_CTX_set_ex_data(tls, slot(), this); // the "app data" are Asio's
        SSL_CTX_set_psk_use_session_callback(tls, offer);
    }
    Phone(const Phone&) = delete;
    Phone& operator=(const Phone&) = delete;

    // On one connection.
    std::vector<Reply> send(unsigned short port,
                            const std::vector<std::string>& bodies,
                            const std::string& type = ddnmf::kMediaType,
                            boost::beast::http::verb method = boost::beast::http::verb::post) {
        namespace asio = boost::asio;
        namespace http = boost::beast::http;
        std::vector<Reply> out;
        try {
            asio::io_context ioc;
            asio::ssl::stream<asio::ip::tcp::socket> stream(ioc, tls_);
            stream.lowest_layer().connect({asio::ip::make_address("127.0.0.1"), port});
            stream.handshake(asio::ssl::stream_base::client);
            for (const auto& body : bodies) {
                http::request<http::string_body> req{method, "/", 11};
                req.set(http::field::host, "ddnmf.5gc.mnc070.mcc999.pub.3gppnetwork.org");
                req.set(http::field::content_type, type);
                req.body() = body;
                req.prepare_payload();
                http::write(stream, req);
                boost::beast::flat_buffer buffer;
                http::response<http::string_body> resp;
                http::read(stream, buffer, resp);
                out.push_back({static_cast<int>(resp.result_int()),
                               resp.body(),
                               std::string(resp[http::field::content_type])});
            }
        } catch (const std::exception& e) {
            out.push_back({0, e.what(), ""});
        }
        return out;
    }
    Reply send(unsigned short port, const std::string& body) {
        return send(port, std::vector{body}).back();
    }

private:
    static int slot() {
        static const int index = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
        return index;
    }
    static int offer(SSL* ssl,
                     const EVP_MD*,
                     const unsigned char** id,
                     std::size_t* size,
                     SSL_SESSION** session) {
        auto* self = static_cast<Phone*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), slot()));
        const std::array<unsigned char, 2> suite{0x13, 0x01};
        *session = SSL_SESSION_new();
        SSL_SESSION_set1_master_key(*session, self->key_.data(), self->key_.size());
        SSL_SESSION_set_cipher(*session, SSL_CIPHER_find(ssl, suite.data()));
        SSL_SESSION_set_protocol_version(*session, TLS1_3_VERSION);
        *id = reinterpret_cast<const unsigned char*>(self->identity_.data());
        *size = self->identity_.size();
        return 1;
    }
    const std::string identity_;
    const Octets key_;
    boost::asio::ssl::context tls_{boost::asio::ssl::context::tls_client};
};

} // namespace

TEST_F(DdnmfService, OnlyAPhoneWithItsKeyGetsIn) {
    const Octets key(32, 7);
    std::atomic<int> looked_up{0};
    ddnmf::Pc3aListener listener(
        {.address = "127.0.0.1", .port = 0, .threads = 2, .largest_body = 4096, .idle = 2s},
        [&](const std::string& name_space,
            const std::string& id) -> std::optional<ddnmf::PhoneKey> {
            ++looked_up;
            if (name_space != "3GPP-AKMA" || !id.starts_with("anna")) {
                return std::nullopt;
            }
            ddnmf::PhoneKey out{.key = {}, .supi = "imsi-1", .until = {}};
            std::ranges::copy(key, out.key.begin());
            out.until = std::chrono::system_clock::now() + (id == "anna-late" ? -1s : 60s);
            return out;
        },
        *service);
    const auto port = listener.port();
    Phone anna("3GPP-AKMA;anna", key);
    const auto two = anna.send(port, {request_of(1, 1), "<a/>"});
    ASSERT_EQ(two.size(), 2U) << two.back().body;
    EXPECT_EQ(two[0].status, 200);
    EXPECT_EQ(two[0].type, ddnmf::kMediaType);
    EXPECT_EQ(value(two[0].body, "discovery-entry-ID"), "1");
    EXPECT_EQ(two[1].status, 400);
    EXPECT_TRUE(entries->get("imsi-1", 1)) << "the SUPI is that of the key";
    EXPECT_EQ(anna.send(port, {request_of(1, 1)}, "text/xml").back().status, 415);
    EXPECT_EQ(anna.send(port, {""}, "", boost::beast::http::verb::get).back().status, 405);
    EXPECT_EQ(anna.send(port, std::string(5000, 'x')).status, 413);

    EXPECT_EQ(Phone("3GPP-AKMA;anna", Octets(32, 8)).send(port, request_of(2, 1)).status, 0)
        << "a wrong key";
    EXPECT_EQ(Phone("3GPP-AKMA;ben", key).send(port, request_of(2, 1)).status, 0);
    EXPECT_EQ(Phone("3GPP-AKMA;anna-late", key).send(port, request_of(2, 1)).status, 0)
        << "a key that is over";
    const int before = looked_up;
    EXPECT_EQ(Phone("anna", key).send(port, request_of(2, 1)).status, 0);
    EXPECT_EQ(Phone("3GPP-AKMA;anna", key, TLS1_2_VERSION).send(port, request_of(2, 1)).status, 0);
    EXPECT_EQ(looked_up, before);

    // Some phones at once, and some that connect and say nothing.
    boost::asio::io_context ioc;
    std::vector<std::unique_ptr<boost::asio::ip::tcp::socket>> silent;
    for (int i = 0; i < 10; ++i) {
        silent.push_back(std::make_unique<boost::asio::ip::tcp::socket>(ioc));
        silent.back()->connect({boost::asio::ip::make_address("127.0.0.1"), port});
    }
    std::atomic<int> answered{0};
    {
        std::vector<std::jthread> phones;
        for (int i = 0; i < 8; ++i) {
            phones.emplace_back([&, i] {
                Phone one("3GPP-AKMA;anna-" + std::to_string(i), key);
                answered += one.send(port, request_of(100 + i, 2)).status == 200 ? 1 : 0;
            });
        }
    }
    EXPECT_EQ(answered, 8);
}

// ---- Through the real network functions --------------------------------------------------------

namespace {

constexpr double kOne = 0.05;
constexpr const char* kSupi = "imsi-999700000000001"; // the UDR has its ProSe data
constexpr const char* kFqdn = "ddnmf.5gc.mnc070.mcc999.pub.3gppnetwork.org";
constexpr unsigned short kPort = 7846;

http2::TlsConfig tls_of(const std::string& nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        script.add_routes(server_);
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Bss() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Bss(const Bss&) = delete;
    Bss& operator=(const Bss&) = delete;
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }

    nf_test::ScriptedBss script{7, kOne};

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

std::string redis_url() {
    if (const char* env = std::getenv("DDNMF_REDIS_URL"); env != nullptr && *env != '\0') {
        return env;
    }
    std::ifstream in(DDNMF_CONFIG_TEMPLATE);
    return json::parse(in).at("redis_url").get<std::string>();
}

class Ddnmf : public ::testing::Test {
protected:
    void SetUp() override {
        try {
            sw::redis::Redis redis(redis_url());
            redis.ping();
        } catch (const std::exception&) {
            GTEST_SKIP() << "no Valkey at " << redis_url();
        }
    }
    void start(const std::string& mode = "ECUR") {
        std::ifstream in(DDNMF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["state_name"] = "ddnmf-test-" + run_;
        cfg["applications"] = json::array({json{{"os_id", kOsId},
                                                {"os_app_id", kApp},
                                                {"prose_application_ids", {kGame}},
                                                {"announce", true},
                                                {"monitor", true}}});
        auto& charging = cfg["prose_charging"];
        charging["enabled"] = true;
        charging["mode"] = mode;
        charging["spool_dir"] = spool;
        for (const char* name : {"announcing", "monitoring", "match_report"}) {
            charging[std::string(name) + "_rating_group"] = 7;
        }
        std::filesystem::remove_all(spool);
        std::ofstream(config) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        udr_.emplace(UDR_PATH);
        udm_.emplace(UDM_PATH);
        aanf_.emplace(AANF_PATH);
        start_chf();
        start_ddnmf();
        for (const int port : {7780, 7781, 7824}) {
            ASSERT_TRUE(nf_test::wait_tcp_listening(static_cast<unsigned short>(port))) << port;
        }
        sign_up();
        // Its tokens are there once a phone is served; that costs nothing by itself.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return cause_of(ask(request_of(next(), 2)).body) == 17; }, 60s));
        std::string first;
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                first = ask(request_of(next(), 1)).body;
                return value(first, "discovery-entry-ID") != "";
            },
            60s))
            << first;
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return bss.script.spent() > 0.0 && std::abs(bss.script.held()) < 1e-6; },
            10s));
        std::this_thread::sleep_for(300ms);
        spent_at_start = bss.script.spent();
    }
    void start_chf() {
        ::setenv("CHF_PRODUCT_CATALOG_BASE", bss.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss.base().c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
    }
    void start_ddnmf() {
        ::setenv("DDNMF_CONFIG_FILE", config.c_str(), 1);
        ddnmf_.emplace(DDNMF_PATH);
        ::unsetenv("DDNMF_CONFIG_FILE");
        nf_test::wait_tcp_listening(kPort);
    }
    // As the AUSF after the phone's authentication (TS 33.535 6.1): the AAnF gets its KAKMA.
    void sign_up() {
        http2::Client ausf(tls_of("ausf"));
        nf_test::attach_test_tokens(ausf);
        ASSERT_TRUE(nf_test::wait_registered("AANF", "naanf-akma"));
        http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7824/naanf-akma/v1/register-anchorkey";
        req.headers.emplace("content-type", "application/json");
        req.body =
            json{{"supi", kSupi}, {"aKId", a_kid}, {"kAkma", aka_crypto::to_hex(kakma)}}.dump();
        const auto resp = ausf.send(req);
        ASSERT_TRUE(resp.has_value()) << resp.error();
        ASSERT_EQ(resp->status, 200) << resp->body;
    }

    Phone::Reply ask(const std::string& xml) {
        // The phone derives the KAF itself, for the protocol of TLS 1.3 with a PSK.
        const auto af = aka_crypto::af_id_octets(app_keys::af_id(kFqdn, "0100000007")).value();
        const auto kaf = aka_crypto::derive_kaf(kakma, af);
        Phone phone("3GPP-AKMA;" + a_kid, {kaf.begin(), kaf.end()});
        return phone.send(kPort, xml);
    }
    int next() { return ++transactions_; }

    // The balance gets there, with nothing held, and stays.
    bool settles_at(int steps) {
        const auto there = [&] {
            return std::abs(bss.script.spent() - spent_at_start - steps * kOne) < 1e-6 &&
                   std::abs(bss.script.held()) < 1e-6;
        };
        if (!nf_test::wait_until_ready(there, 10s)) {
            ADD_FAILURE() << "spent " << bss.script.spent() - spent_at_start << ", held "
                          << bss.script.held();
            return false;
        }
        std::this_thread::sleep_for(500ms);
        return there();
    }

    Bss bss;
    double spent_at_start = 0.0;
    int transactions_ = 0;
    const std::string run_ =
        std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    const std::string spool = std::string(::testing::TempDir()) + "ddnmf_charging_spool";
    const std::string config = std::string(::testing::TempDir()) + "ddnmf.json";
    const std::string a_kid = "rid0.tid" + run_ + "@5gc.mnc070.mcc999.3gppnetwork.org";
    const aka_crypto::Kakma kakma{9, 2, 8};
    std::optional<nf_test::SpawnedProcess> nrf_, udr_, udm_, aanf_, chf_, ddnmf_;
};

} // namespace

TEST_F(Ddnmf, AnnouncingListeningAndFindingAreChargedOnceEach) {
    ASSERT_NO_FATAL_FAILURE(start());
    const auto request = request_of(next(), 1, kGame, "<metadata>Hi</metadata>");
    const auto anna = ask(request);
    ASSERT_EQ(anna.status, 200);
    ASSERT_EQ(cause_of(anna.body), 0) << anna.body;
    EXPECT_EQ(ask(request).body, anna.body) << "asked again, the answer was lost";
    EXPECT_TRUE(settles_at(1));
    const auto ben = ask(request_of(next(), 2));
    EXPECT_NE(value(ben.body, "ProSe-Application-Mask"), "") << ben.body;
    EXPECT_TRUE(settles_at(2));

    // What the phone announces is known after a restart too.
    ddnmf_.reset();
    start_ddnmf();
    const auto now = counter_now();
    const auto heard = announcement(anna.body, now);
    std::string found;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            found = ask(report_of(next(), heard, now)).body;
            return value(found, "ProSe-Application-ID") == kGame;
        },
        40s))
        << found;
    EXPECT_EQ(value(found, "metadata"), "Hi");
    EXPECT_TRUE(settles_at(3));

    auto forged = heard;
    forged[3] ^= 1U;
    EXPECT_EQ(cause_of(ask(report_of(next(), forged, now)).body), 5);
    EXPECT_EQ(cause_of(ask(request_of(next(), 1, "mcc999.mnc070.ProSeApp.No")).body), 2);
    const auto entry = std::stoi(value(anna.body, "discovery-entry-ID"));
    EXPECT_EQ(
        cause_of(
            ask(request_of(next(), 1, kGame, "<Requested-Timer>0</Requested-Timer>", entry)).body),
        0);
    EXPECT_TRUE(settles_at(3)) << "refusals and stopping cost nothing";
}

TEST_F(Ddnmf, AnEmptyAccountGetsNoCode) {
    ASSERT_NO_FATAL_FAILURE(start());
    bss.script.credit = 0.0;
    const auto refused = ask(request_of(next(), 1));
    EXPECT_EQ(cause_of(refused.body), 3) << refused.body;
    EXPECT_EQ(value(refused.body, "discovery-key"), "");
    EXPECT_EQ(cause_of(ask(request_of(next(), 2)).body), 3);
    EXPECT_TRUE(settles_at(0));

    // Without the CHF nobody is told anything, unless the operator wants that.
    bss.script.credit = 10.0;
    chf_.reset();
    EXPECT_EQ(ask(request_of(next(), 1)).status, 503);
}

TEST_F(Ddnmf, TheOtherTwoWaysOfChargingCostTheSame) {
    ASSERT_NO_FATAL_FAILURE(start("IEC"));
    EXPECT_EQ(cause_of(ask(request_of(next(), 1)).body), 0);
    EXPECT_TRUE(settles_at(1));
    auto cfg = json::parse(std::ifstream(config));
    cfg["prose_charging"]["mode"] = "PEC";
    std::ofstream(config) << cfg.dump(2);
    ddnmf_.reset();
    start_ddnmf();
    std::string got;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            got = ask(request_of(next(), 2)).body;
            return value(got, "ProSe-Application-Mask") != "";
        },
        40s))
        << got;
    EXPECT_TRUE(settles_at(2));
}
