// ADR-0972: the UAE server (TS 29.257, TS 23.255 V19.5.0 7.5 and 7.8) through the real nrf, nef and
// uae over mTLS with OAuth2. The UDM that says where the drones are, and the drone system (USS)
// that hears of it, are scripted here.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "aka_crypto/akma.hpp"
#include "aka_crypto/hex.hpp"
#include "app_keys/key_source.hpp"
#include "app_keys/phone_caller.hpp"
#include "app_keys/phone_listener.hpp"
#include "drones.hpp"
#include "enabler_peers.hpp"
#include "enabler_sims.hpp"
#include "messages.hpp"
#include "nearby.hpp"
#include "phone_client.hpp"
#include "routes.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "uae_info.hpp"
#include "ue_tracking/areas.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/tracker.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;
using nf_test::in_cell;
using nf_test::kCells;
using nf_test::location_of;
using nf_test::Peers;
using nf_test::tls_of;

constexpr const char* kUae = "https://127.0.0.1:7849";
constexpr const char* kStatus = "/uae-uav-status/v1/subscriptions";
constexpr const char* kNear = "/uae-udi/v1/subscriptions";
constexpr const char* kFirst = "msisdn-99970000001";
constexpr const char* kSecond = "msisdn-99970000002";

json uav(const char* kind, const char* id) {
    auto out = json::object();
    out[kind] = id;
    return out;
}
TEST(UaePositions, AreKnownFromTheAreaOrTheCell) {
    const auto cells = ue_tracking::parse_cells(kCells);
    ASSERT_TRUE(cells);
    const auto cell = ue_tracking::coordinates_of({{"userLocation", in_cell("000000020")}}, *cells);
    ASSERT_TRUE(cell);
    EXPECT_DOUBLE_EQ(cell->latitude, 25.009);
    EXPECT_FALSE(ue_tracking::coordinates_of({{"userLocation", in_cell("0000000FF")}}, *cells));
    EXPECT_FALSE(ue_tracking::coordinates_of(json::object(), *cells));
    // The area is better than the cell.
    const auto point = ue_tracking::coordinates_of(
        {{"geographicArea", {{"shape", "POINT"}, {"point", {{"lat", 1.0}, {"lon", 2.0}}}}},
         {"userLocation", in_cell("000000020")}},
        *cells);
    ASSERT_TRUE(point);
    EXPECT_DOUBLE_EQ(point->longitude, 2.0);
    const json corners = json::array(
        {{{"lat", 0.0}, {"lon", 0.0}}, {{"lat", 0.0}, {"lon", 3.0}}, {{"lat", 3.0}, {"lon", 0.0}}});
    const auto polygon = ue_tracking::coordinates_of(
        {{"geographicArea", {{"shape", "POLYGON"}, {"pointList", corners}}}}, *cells);
    ASSERT_TRUE(polygon);
    EXPECT_DOUBLE_EQ(polygon->latitude, 1.0);
    EXPECT_FALSE(ue_tracking::parse_cells(json::array({{{"nr_cell_id", "1"}}})));
    EXPECT_FALSE(ue_tracking::parse_cells(
        json::array({{{"nr_cell_id", "1"}, {"latitude", 91}, {"longitude", 0}}})));
}

TEST(UaePositions, DistancesAreInMetres) {
    EXPECT_NEAR(ue_tracking::metres_between({25.0, 55.0}, {25.009, 55.0}), 1000.8, 0.1);
    EXPECT_NEAR(ue_tracking::metres_between({0, 179.999}, {0, -179.999}), 222.4, 0.1);
    EXPECT_DOUBLE_EQ(ue_tracking::metres_between({25.0, 55.0}, {25.0, 55.0}), 0.0);
}

TEST(UaeNearby, OnlyThoseInTheRangeAreTold) {
    const auto cells = ue_tracking::parse_cells(kCells).value();
    const auto at = [](const char* cell) {
        return ue_tracking::UeState{
            .location = {{"userLocation", in_cell(cell)}}, .status = "", .status_time = ""};
    };
    const std::map<std::string, ue_tracking::UeState> uavs{{"host", at("000000010")},
                                                           {"far", at("000000030")},
                                                           {"near", at("000000020")},
                                                           {"same", at("000000010")},
                                                           {"unknown", at("0000000FF")}};
    const auto near = uae::nearby("host", 5000, uavs, cells);
    ASSERT_EQ(near.size(), 2U);
    EXPECT_EQ(near[0].at("nearbyUavId"), (json{{"gpsi", "same"}}));
    EXPECT_EQ(near[1].at("nearbyUavId"), (json{{"gpsi", "near"}}));
    EXPECT_NEAR(near[1].at("nearbyUavDist").get<double>(), 1000.8, 0.1);
    EXPECT_EQ(uae::nearby("host", 20000, uavs, cells).size(), 3U);
    EXPECT_TRUE(uae::nearby("unknown", 20000, uavs, cells).empty());
    EXPECT_TRUE(uae::nearby("nobody", 20000, uavs, cells).empty());
}

TEST(UaeTracker, ReportsChangeTheState) {
    ue_tracking::UeState state;
    const auto report = [](json one) {
        return json{{"monitoringEventReports", json::array({one})}};
    };
    EXPECT_FALSE(ue_tracking::apply_reports(state, json{{"subscription", "s"}}, "now"));
    EXPECT_FALSE(
        ue_tracking::apply_reports(state, report({{"monitoringType", "ROAMING_STATUS"}}), "now"));
    EXPECT_TRUE(ue_tracking::apply_reports(
        state,
        report({{"monitoringType", "LOCATION_REPORTING"}, {"locationInfo", {{"cellId", "c"}}}}),
        "now"));
    EXPECT_EQ(state.location, (json{{"cellId", "c"}}));
    EXPECT_TRUE(state.status.empty());
    EXPECT_TRUE(ue_tracking::apply_reports(
        state, report({{"monitoringType", "LOSS_OF_CONNECTIVITY"}}), "now"));
    EXPECT_EQ(state.status, "LOSS_OF_CONNECTIVITY");
    EXPECT_EQ(state.status_time, "now");
    EXPECT_EQ(state.location, (json{{"cellId", "c"}})) << "the last place is still known";
}

std::string in_uae_info(const std::string& message, const std::string& root = "uae-info") {
    return "<" + root + R"( xmlns="urn:3gpp:ns:uaeInfo:1.0">)" + message + "</" + root + ">";
}
std::string registration(const std::string& uav_id, const std::string& more = "") {
    return in_uae_info("<registration-info><UAV-id>" + uav_id + "</UAV-id>" + more +
                       "</registration-info>");
}
std::string deregistration(const std::string& uav_id) {
    return in_uae_info("<de-registration-info><UAV-id>" + uav_id +
                       "</UAV-id></de-registration-info>");
}

std::optional<uae::DroneRequest> parsed(const std::string& document) {
    const auto message = uae::read_message(document);
    return message.has_value() ? uae::parse_uae_info(*message) : std::nullopt;
}

TEST(UaeInfo, RegistrationsAreRead) {
    const auto full = parsed(
        registration(" caa-1 ",
                     "<UAS-UE-information>DAA &amp; NTZ</UAS-UE-information>"
                     "<proposed-registration-lifetime>600</proposed-registration-lifetime>"));
    ASSERT_TRUE(full);
    EXPECT_FALSE(full->ends);
    EXPECT_EQ(full->uav_id, "caa-1");
    EXPECT_EQ(full->information, "DAA & NTZ");
    EXPECT_EQ(full->lifetime, 600s);
    const auto end = parsed(deregistration("caa-1"));
    ASSERT_TRUE(end);
    EXPECT_TRUE(end->ends);
    // The procedures of TS 24.257 write the root another way than its schema.
    EXPECT_TRUE(parsed(
        in_uae_info("<registration-info><UAV-id>a</UAV-id></registration-info>", "UAE-info")));
    for (const auto& bad :
         {std::string("no XML"),
          registration(""),
          in_uae_info("<registration-info/>"),
          in_uae_info("<USS-change-request/>"),
          std::string(
              "<uae-info><registration-info><UAV-id>a</UAV-id></registration-info></uae-info>"),
          "<!DOCTYPE uae-info [<!ENTITY a \"b\">]>" + registration("&a;"),
          registration("a", "<proposed-registration-lifetime>0</proposed-registration-lifetime>"),
          registration("a", "<proposed-registration-lifetime>1h</proposed-registration-lifetime>"),
          registration(std::string(5000, 'a'))}) {
        EXPECT_FALSE(parsed(bad)) << bad.substr(0, 200);
    }
    EXPECT_EQ(uae::write_result(true, false),
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" +
                  in_uae_info("<de-registration-info><result>failure</result>"
                              "</de-registration-info>") +
                  "\n");
    EXPECT_NE(uae::write_result(false, true, 60s)
                  .find("<registration-lifetime>60</registration-lifetime><result>success<"),
              std::string::npos);
}

// TS 23.032 6.1 and 6.3.
TEST(UaeMessages, PlacesAreCoded) {
    EXPECT_EQ(ue_tracking::latitude_code(45), 1 << 22);
    EXPECT_EQ(ue_tracking::latitude_code(-45), (1 << 22) | (1 << 23));
    EXPECT_EQ(ue_tracking::latitude_code(90), (1 << 23) - 1);
    EXPECT_EQ(ue_tracking::longitude_code(90), 1 << 22);
    EXPECT_EQ(ue_tracking::longitude_code(-90), 0xC00000);
    EXPECT_EQ(ue_tracking::longitude_code(180), (1 << 23) - 1);
    EXPECT_EQ(uae::messages::altitude_code(120), 120);
    EXPECT_EQ(uae::messages::altitude_code(-5), (1 << 15) | 5);
    EXPECT_EQ(uae::messages::altitude_code(1e6), 32767);
}

TEST(UaeMessages, AreWrittenAndRead) {
    const uae::Element message{.name = "a", .children = {{.name = "Ab", .text = "x & <y>\x01"}}};
    const auto back = uae::read_message(uae::write_message(message));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->value("aB"), "x & <y>");
    EXPECT_FALSE(uae::read_message(in_uae_info("")).has_value());
    EXPECT_FALSE(uae::messages::agreed(uae::write_message(message)));
    EXPECT_FALSE(uae::messages::agreed(""));
    const auto agrees = [](const char* name, const char* text) {
        return uae::messages::agreed(
            uae::write_message({.name = "m", .children = {{.name = name, .text = text}}}));
    };
    EXPECT_TRUE(agrees("result", "positive"));
    EXPECT_TRUE(agrees("acknowlegement", "yes"));
    EXPECT_FALSE(agrees("result", "failure"));
}

TEST(UaeAreas, ACellATrackingAreaOrAPolygon) {
    const auto cells = ue_tracking::parse_cells(kCells).value();
    const json here{{"userLocation", in_cell("000000010")}};
    const auto& nr = here["userLocation"]["nrLocation"];
    const auto in = [&](const json& area) { return ue_tracking::in_area(area, here, cells); };
    EXPECT_EQ(in({{"taiList", {nr["tai"]}}}), true);
    EXPECT_EQ(in({{"ncgiList", {{{"tai", nr["tai"]}, {"cellList", {nr["ncgi"]}}}}}}), true);
    EXPECT_EQ(in({{"ncgiList", json::array()}}), false);
    const auto box = [](double west, double east) {
        return json{{"geographicAreaList",
                     {{{"shape", "POLYGON"},
                       {"pointList",
                        {{{"lat", 24.0}, {"lon", west}},
                         {{"lat", 24.0}, {"lon", east}},
                         {{"lat", 26.0}, {"lon", east}},
                         {{"lat", 26.0}, {"lon", west}}}}}}}};
    };
    EXPECT_EQ(in(box(54, 56)), true);
    EXPECT_EQ(in(box(56, 57)), false);
    EXPECT_EQ(in({{"geographicAreaList",
                   {{{"shape", "POINT_UNCERTAINTY_CIRCLE"},
                     {"point", {{"lat", 25.001}, {"lon", 55.0}}},
                     {"uncertainty", 200}}}}}),
              true);
    EXPECT_FALSE(ue_tracking::in_area(box(54, 56), json::object(), cells).has_value());
    EXPECT_TRUE(ue_tracking::in_polygon({0, 180}, {{-1, 179}, {-1, -179}, {1, -179}, {1, 179}}));
    EXPECT_FALSE(ue_tracking::in_polygon({0, 178}, {{-1, 179}, {-1, -179}, {1, -179}, {1, 179}}));
}

// A server with a certificate and without the key is not the drone.
TEST(UaePhoneCaller, OnlySpeaksToWhoeverHasTheKey) {
    namespace asio = boost::asio;
    asio::io_context ioc;
    asio::ip::tcp::acceptor acceptor(ioc, {asio::ip::make_address("127.0.0.1"), 0});
    asio::ssl::context tls(asio::ssl::context::tls_server);
    tls.use_certificate_chain_file(CERTS_DIR "/hello-nf/cert.pem");
    tls.use_private_key_file(CERTS_DIR "/hello-nf/key.pem", asio::ssl::context::pem);
    std::string received;
    std::thread server([&] {
        asio::ssl::stream<asio::ip::tcp::socket> stream(ioc, tls);
        acceptor.accept(stream.lowest_layer());
        boost::system::error_code failed;
        stream.handshake(asio::ssl::stream_base::server, failed);
        std::array<char, 100> data{};
        received = std::string(data.data(), stream.read_some(asio::buffer(data), failed));
    });
    const app_keys::PhoneCaller caller({.name_space = "3GPP-AKMA",
                                        .media_type = uae::kUaeInfoType,
                                        .port = acceptor.local_endpoint().port(),
                                        .timeout = 3s});
    app_keys::PhoneContext phone{.key = {1, 2, 3}, .supi = "", .gpsi = kFirst, .until = {}};
    phone.id = "a-kid";
    phone.address = "127.0.0.1";
    const auto reply = caller.post(phone, "secret");
    server.join();
    EXPECT_FALSE(reply.has_value());
    EXPECT_TRUE(received.empty());
}

struct Memory : nf_config::StateMap {
    std::map<std::string, std::string> kept;
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
};

TEST(UaeDrones, StayAsLongAsTheyAsk) {
    Memory memory;
    const auto now = std::chrono::floor<std::chrono::seconds>(uae::Drones::Clock::now());
    {
        uae::Drones drones(memory, 2, 0s);
        EXPECT_TRUE(drones.add(
            "a", {.ends = false, .uav_id = "a", .information = "", .lifetime = 60s}, now));
        EXPECT_TRUE(drones.add(
            "b", {.ends = false, .uav_id = "b", .information = "x", .lifetime = {}}, now));
        EXPECT_FALSE(drones.add(
            "c", {.ends = false, .uav_id = "c", .information = "", .lifetime = {}}, now));
        // An update without a lifetime keeps the old one.
        EXPECT_TRUE(drones.add(
            "a", {.ends = false, .uav_id = "a", .information = "new", .lifetime = {}}, now + 10s));
    }
    uae::Drones drones(memory, 2, 0s); // after a restart
    ASSERT_TRUE(drones.get("a", now + 59s));
    EXPECT_EQ(drones.get("a", now + 59s)->information, "new");
    EXPECT_FALSE(drones.get("a", now + 60s));
    EXPECT_FALSE(drones.get("b", now + 60s)->until) << "until it de-registers";
    drones.expire(now + 60s);
    EXPECT_EQ(drones.size(), 1U);
    EXPECT_EQ(memory.kept.size(), 1U);
    EXPECT_TRUE(drones.remove("b"));
    EXPECT_FALSE(drones.remove("b"));
    uae::Drones limited(memory, 2, 30s);
    EXPECT_TRUE(
        limited.add("a", {.ends = false, .uav_id = "a", .information = "", .lifetime = 60s}, now));
    EXPECT_EQ(limited.get("a", now)->until, now + 30s);
    EXPECT_TRUE(
        limited.add("b", {.ends = false, .uav_id = "b", .information = "", .lifetime = {}}, now));
    EXPECT_EQ(limited.get("b", now)->until, now + 30s);
}

json sky_setting() {
    return {{"step_metres", 200},
            {"detour_metres", 3000},
            {"longest_flight_metres", 20000},
            {"top_speed_metres_per_second", 20},
            // Between the start and the end of the flights below.
            {"closed_areas", {{{"latitude", 25.2}, {"longitude", 55.25}, {"radius_metres", 1000}}}},
            {"coverage",
             {{{"latitude", 25.2},
               {"longitude", 55.25},
               {"radius_metres", 9000},
               {"nr_rsrp", 60},
               {"nr_rsrq", 70},
               {"packet_loss_rate", 5},
               {"availability_percent", 99}}}}};
}

TEST(UaeRoutes, GoAroundWhatIsClosed) {
    const auto sky = uae::parse_sky(sky_setting());
    ASSERT_TRUE(sky.has_value()) << sky.error();
    const uae::Place start{.at = {25.2, 55.22}, .altitude = 0, .time = 1000};
    const uae::Place end{.at = {25.2, 55.28}, .altitude = 100, .time = 2000};
    const auto route = uae::plan(start, end, *sky, sky->coverage);
    ASSERT_TRUE(route.has_value()) << route.error();
    std::vector<uae::Place> all{start};
    all.insert(all.end(), route->begin(), route->end());
    all.push_back(end);
    double length = 0;
    for (std::size_t i = 1; i < all.size(); ++i) {
        const auto& a = all[i - 1];
        const auto& b = all[i];
        length += ue_tracking::metres_between(a.at, b.at);
        EXPECT_LT(a.time, b.time);
        EXPECT_LT(*a.altitude, *b.altitude);
        for (int part = 0; part <= 1000; ++part) {
            const double t = part / 1000.0;
            const ue_tracking::Coordinates at{a.at.latitude + t * (b.at.latitude - a.at.latitude),
                                              a.at.longitude +
                                                  t * (b.at.longitude - a.at.longitude)};
            ASSERT_GT(ue_tracking::metres_between(at, sky->closed.front().middle), 999.0);
        }
    }
    // 6,038 m straight; round a circle of 1 km in its middle the shortest is 6,376 m.
    EXPECT_GT(length, 6370);
    EXPECT_LT(length, 6376 * 1.05);

    auto open = *sky;
    open.closed.clear();
    const auto direct = uae::plan(start, end, open, open.coverage);
    ASSERT_TRUE(direct.has_value());
    ASSERT_EQ(direct->size(), 1U);
    EXPECT_NEAR(direct->front().at.longitude, 55.25, 1e-6);
    EXPECT_NEAR(direct->front().time, 1500, 1e-6);
    EXPECT_NEAR(direct->front().altitude.value_or(0), 50, 1e-6);
}

TEST(UaeRoutes, NoneWhereNoneIsAllowed) {
    auto sky = uae::parse_sky(sky_setting()).value();
    const uae::Place start{.at = {25.2, 55.22}, .altitude = {}, .time = 1000};
    uae::Place end{.at = {25.2, 55.28}, .altitude = {}, .time = 2000};
    EXPECT_FALSE(uae::plan(start, end, sky, {}).has_value()) << "no cell is good enough";
    end.time = start.time + 300; // 6 km at 20 m/s need more
    EXPECT_FALSE(uae::plan(start, end, sky, sky.coverage).has_value());
    end.time = 2000;
    end.at.longitude = 55.25; // in the closed area
    EXPECT_FALSE(uae::plan(start, end, sky, sky.coverage).has_value());
    end.at.longitude = 56;
    EXPECT_FALSE(uae::plan(start, end, sky, sky.coverage).has_value()) << "too far";
    end.at.longitude = 55.28;
    // Two cells that leave a gap: the closed area fills the only place where they meet.
    sky.coverage = {{.middle = {25.2, 55.22},
                     .radius = 3100,
                     .rsrp = {},
                     .rsrq = {},
                     .packet_loss = {},
                     .availability = {}},
                    {.middle = {25.2, 55.28},
                     .radius = 3100,
                     .rsrp = {},
                     .rsrq = {},
                     .packet_loss = {},
                     .availability = {}}};
    EXPECT_FALSE(uae::plan(start, end, sky, sky.coverage).has_value());
    sky.closed.clear();
    EXPECT_TRUE(uae::plan(start, end, sky, sky.coverage).has_value());

    auto wrong = sky_setting();
    wrong["step_metres"] = 1;
    EXPECT_FALSE(uae::parse_sky(wrong).has_value()) << "the search would take too long";
    wrong = sky_setting();
    wrong["closed_areas"][0].erase("radius_metres");
    EXPECT_FALSE(uae::parse_sky(wrong).has_value());
}

TEST(UaeRoutes, ACellMustMeetEveryWish) {
    const auto cell = uae::parse_sky(sky_setting()).value().coverage.front();
    EXPECT_TRUE(uae::good_enough(
        cell, {{"nrRsrpThrldLow", 60}, {"nrRsrqThrldLow", 70}, {"packetLossThrldHigh", 5}}, 99));
    EXPECT_FALSE(uae::good_enough(cell, {{"nrRsrpThrldLow", 61}}, {}));
    EXPECT_FALSE(uae::good_enough(cell, {{"nrRsrqThrldLow", 71}}, {}));
    EXPECT_FALSE(uae::good_enough(cell, {{"packetLossThrldHigh", 4}}, {}));
    EXPECT_FALSE(uae::good_enough(cell, json::object(), 100));
    auto unknown = cell;
    unknown.rsrp.reset();
    EXPECT_FALSE(uae::good_enough(unknown, {{"nrRsrpThrldLow", 1}}, {}));
}

class UaeServer : public ::testing::Test {
protected:
    void SetUp() override {
        const char* env = std::getenv("UAE_REDIS_URL");
        const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(url);
            std::vector<std::string> keys;
            redis.keys("uae-test*", std::back_inserter(keys));
            for (const auto& key : keys) {
                redis.del(key);
            }
        } catch (const std::exception&) {
            GTEST_SKIP() << "no Valkey at " << url;
        }
        std::ifstream nef_in(NEF_CONFIG_TEMPLATE);
        json nef = json::parse(nef_in);
        nef["udm_base_url"] = peers.base();
        std::ofstream(nef_config) << nef.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        ::setenv("NEF_CONFIG_FILE", nef_config.c_str(), 1);
        nef_.emplace(NEF_PATH);
        ::unsetenv("NEF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7790);
        start_uae();
        ASSERT_TRUE(nf_test::wait_registered("AF", "uae-uav-status"));
        nf_test::register_test_nf(nf_test::kTestAfInstanceId, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body =
            "grant_type=client_credentials&nfInstanceId=" +
            std::string(nf_test::kTestAfInstanceId) +
            "&scope=uae-uav-status%20uae-udi%20uae-frs%20uae-c2opmode-mngt%20uae-ucm%20uae-daa"
            "%20uae-fpm%20uae-ntz&targetNfType=AF";
        const auto resp = nf_test::test_af_client().send(req);
        ASSERT_TRUE(resp.has_value() && resp->status == 200);
        token = json::parse(resp->body).at("access_token").get<std::string>();
    }
    void start_uae(const std::vector<std::string>& consumers = {}) {
        uae_.reset();
        std::ifstream in(UAE_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["state_name"] = "uae-test";
        cfg["cells"] = kCells;
        for (const auto& [cell, longitude] :
             {std::pair{"0000000A1", 55.26}, {"0000000A2", 55.281}}) {
            cfg["cells"].push_back( // 2 km and 100 m from the end of the flight below
                {{"nr_cell_id", cell}, {"latitude", 25.2}, {"longitude", longitude}});
        }
        cfg["flight_routes"] = sky_setting();
        cfg["uav_ids"] = {{"caa-2", kSecond}};
        cfg["consumers"] = consumers;
        cfg["drone_link"]["enabled"] = with_drones;
        cfg["drone_link"]["bind_address"] = "127.0.0.1";
        cfg["charging_facts"]["enabled"] = true;
        cfg["charging_facts"]["chf_base_url"] = peers.base();
        cfg["uas_groups"] = {{"uas-1@operator.test", {kFirst, kSecond}}};
        cfg["drone_messages"]["timeout_ms"] = 2000;
        cfg["drone_messages"]["follow_registered_drones"] = follow_drones;
        if (charged) {
            cfg["exposure_charging"]["enabled"] = true;
            cfg["exposure_charging"]["chf_base_url"] = peers.base();
            cfg["exposure_charging"]["rating_groups"] = {{"uae-uav-status", 19}};
            cfg["exposure_charging"]["apis"] = {"uae-uav-status"};
            peers.answer("/nchf-convergedcharging/v3/chargingdata",
                         {{"invocationSequenceNumber", 1}});
        }
        std::ofstream(uae_config) << cfg.dump(2);
        ::setenv("UAE_CONFIG_FILE", uae_config.c_str(), 1);
        uae_.emplace(UAE_PATH);
        ::unsetenv("UAE_CONFIG_FILE");
        nf_test::wait_tcp_listening(7849);
    }

    http2::ClientResponse call(const std::string& method,
                               const std::string& path,
                               const json& body = {},
                               const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = path.starts_with("https:") ? path : kUae + path;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    // The UDM reports to the NEF.
    int report(const std::string& gpsi, const std::string& event, json content) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = peers.callback(gpsi, event);
        req.headers.emplace("content-type", "application/json");
        json one{{"referenceId", 0},
                 {"eventType", event},
                 {"timeStamp", "2026-12-29T18:00:00Z"},
                 {"report", std::move(content)}};
        req.body = json::array({one}).dump();
        const auto resp = client.send(req);
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    }
    int moves(const std::string& gpsi, const std::string& cell) {
        return report(gpsi, "LOCATION_REPORTING", {{"location", in_cell(cell)}});
    }
    bool follows(std::size_t count) {
        return nf_test::wait_until_ready([&] { return peers.followed() == count; }, 25s);
    }
    bool told(const std::string& path, std::size_t count) {
        return nf_test::wait_until_ready([&] { return peers.told(path).size() >= count; }, 10s);
    }
    json status_of(const std::vector<json>& uavs) const {
        return {{"uassId", peers.base() + "/uss"},
                {"uavIds", uavs},
                {"notificationUri", peers.base() + "/uss"}};
    }
    json near(const char* gpsi, double range) const {
        return {{"uavId", {{"gpsi", gpsi}}},
                {"proxRangInfo", {{"range", range}}},
                {"notifUri", peers.base() + "/near"}};
    }

    // With the listener for drones on.
    void start_aanf() {
        std::ifstream in(AANF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["udm_base_url"] = peers.base();
        cfg["gpsi_af_fqdns"] = {"drones.operator.test"};
        std::ofstream(aanf_config) << cfg.dump(2);
        ::setenv("AANF_CONFIG_FILE", aanf_config.c_str(), 1);
        aanf_.emplace(AANF_PATH);
        ::unsetenv("AANF_CONFIG_FILE");
        ASSERT_TRUE(nf_test::wait_registered("AANF", "naanf-akma"));
        with_drones = true;
        start_uae();
        nf_test::wait_tcp_listening(7850);
    }
    using Sim = nf_test::Sim;
    Sim sim(const std::string& gpsi) const {
        return nf_test::make_sim(gpsi, suffix, "drones.operator.test", uae::kUaeInfoType);
    }

    Peers peers;
    std::string token;
    bool with_drones = false;
    bool follow_drones = false;
    bool charged = false;
    http2::Client client{tls_of("hello-nf")};
    const std::string suffix = std::to_string(::getpid()) + ".json";
    const std::string nef_config = std::filesystem::temp_directory_path() / ("uae-nef-" + suffix);
    const std::string uae_config = std::filesystem::temp_directory_path() / ("uae-" + suffix);
    const std::string aanf_config = std::filesystem::temp_directory_path() / ("uae-aanf-" + suffix);
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, aanf_, uae_;
};

// TS 23.255 7.5.2: the drone system hears where its drones are and whether they are connected.
TEST_F(UaeServer, TellsWhereADroneIsAndThatItIsLost) {
    const auto wanted = status_of({uav("gpsi", kFirst), uav("caaId", "caa-2")});
    const auto made = call("POST", kStatus, wanted);
    ASSERT_EQ(made.status, 200) << made.body;
    EXPECT_EQ(json::parse(made.body), wanted);
    const auto location = location_of(made);
    EXPECT_TRUE(location.starts_with(std::string(kUae) + kStatus + "/")) << location;
    const auto id = location.substr(location.rfind('/') + 1);
    ASSERT_TRUE(follows(6)) << "three events of each drone, " << peers.followed();

    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_TRUE(told("/uss/uav-status", 1));
    EXPECT_EQ(peers.told("/uss/uav-status")[0],
              (json{{"subscriptionId", id},
                    {"rTUavStatus",
                     json::array({{{"uavId", {{"gpsi", kFirst}}},
                                   {"uavLocInfo", {{"userLocation", in_cell("000000010")}}}}})}}));
    ASSERT_EQ(report(kSecond, "LOSS_OF_CONNECTIVITY", {{"lossOfConnectReason", "PURGED"}}), 204);
    ASSERT_TRUE(told("/uss/uav-status", 2));
    const auto lost = peers.told("/uss/uav-status")[1].at("rTUavStatus")[0];
    EXPECT_EQ(lost.at("uavId"), (json{{"caaId", "caa-2"}})) << "named as it was asked for";
    EXPECT_EQ(
        lost.at("uavNetConnStatus"),
        (json{{"statusInfo", "LOSS_OF_CONNECTIVITY"}, {"timestamp", "2026-12-29T18:00:00Z"}}));

    // Only the first one from now on; the other is not followed any more.
    EXPECT_EQ(call("PUT", location, status_of({uav("gpsi", kFirst)})).status, 200);
    EXPECT_TRUE(follows(3));
    EXPECT_EQ(json::parse(call("GET", kStatus).body).size(), 1U);
    EXPECT_EQ(call("DELETE", location).status, 204);
    EXPECT_EQ(call("GET", location).status, 404);
    EXPECT_TRUE(follows(0));
}

// 7.8.2: a drone's own system hears of the drones that come near.
TEST_F(UaeServer, TellsWhichDronesAreNear) {
    ASSERT_TRUE(nf_test::register_chf());
    // The second drone is known since another system follows it.
    ASSERT_EQ(call("POST", kStatus, status_of({uav("gpsi", kSecond)})).status, 200);
    const auto made = call("POST", kNear, near(kFirst, 5000));
    ASSERT_EQ(made.status, 201) << made.body;
    const auto location = location_of(made);
    ASSERT_TRUE(follows(6));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_EQ(moves(kSecond, "000000030"), 204); // 10 km away
    ASSERT_TRUE(told("/uss/uav-status", 1));
    EXPECT_TRUE(peers.told("/near").empty());
    ASSERT_EQ(moves(kSecond, "000000020"), 204); // 1 km
    ASSERT_TRUE(told("/near", 1));
    const auto notice = peers.told("/near")[0];
    EXPECT_EQ(notice.at("subscId"), location.substr(location.rfind('/') + 1));
    EXPECT_EQ(notice.at("hostUavLoc"), (json{{"userLocation", in_cell("000000010")}}));
    ASSERT_EQ(notice.at("uavsInfo").size(), 1U);
    EXPECT_EQ(notice.at("uavsInfo")[0].at("nearbyUavId"), (json{{"gpsi", kSecond}}));
    EXPECT_NEAR(notice.at("uavsInfo")[0].at("nearbyUavDist").get<double>(), 1000.8, 0.1);

    // The same again is no news; a smaller range is, and nobody is in it.
    ASSERT_EQ(moves(kSecond, "000000020"), 204);
    ASSERT_TRUE(told("/uss/uav-status", 3));
    const auto merge = "application/merge-patch+json";
    EXPECT_EQ(call("PATCH", location, {{"proxRangInfo", {{"range", 500}}}}).status, 415);
    const auto patched = call("PATCH", location, {{"proxRangInfo", {{"range", 500}}}}, merge);
    EXPECT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body).at("proxRangInfo").at("range"), 500);
    ASSERT_EQ(moves(kSecond, "000000020"), 204);
    ASSERT_TRUE(told("/uss/uav-status", 4));
    EXPECT_EQ(peers.told("/near").size(), 1U);
    // ADR-1004: alone, two together, alone again.
    ASSERT_TRUE(told("/chf-admin/v1/facts/" + std::string(kFirst) + "/drones", 3));
    EXPECT_EQ(peers.facts(kFirst, "drones"), json::array({1, 2, 1}));
}

TEST_F(UaeServer, KeepsItsSubscriptionsOverARestart) {
    const auto made = call("POST", kNear, near(kFirst, 5000));
    ASSERT_EQ(made.status, 201);
    ASSERT_EQ(call("POST", kStatus, status_of({uav("gpsi", kSecond)})).status, 200);
    ASSERT_TRUE(follows(6));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    start_uae();
    EXPECT_EQ(call("GET", location_of(made)).status, 200);
    std::this_thread::sleep_for(6s); // it asks the NEF for what is missing: nothing
    EXPECT_EQ(peers.followed(), 6U);
    ASSERT_EQ(moves(kSecond, "000000020"), 204);
    EXPECT_TRUE(told("/near", 1)) << "the place of the first is still known";
}

// TS 24.257 6.4 to 6.6: a drone registers with the key of its SIM, and only itself.
TEST_F(UaeServer, ADroneRegistersItselfOnly) {
    start_aanf();
    const auto phone = sim(kSecond);
    auto& drone = *phone.client;
    const auto life = "<proposed-registration-lifetime>600</proposed-registration-lifetime>";
    const auto done = drone.send(7850, registration(kSecond, life));
    ASSERT_EQ(done.status, 200) << done.body;
    EXPECT_EQ(done.type, uae::kUaeInfoType);
    EXPECT_EQ(done.body, uae::write_result(false, true, 600s));
    // By its CAA-level ID, which the operator has for this GPSI; the lifetime goes on.
    const auto update = drone.send(7850, registration("caa-2")).body;
    EXPECT_NE(update.find("<result>success</result>"), std::string::npos) << update;
    EXPECT_NE(update.find("<registration-lifetime>"), std::string::npos) << update;
    EXPECT_EQ(drone.send(7850, registration(kFirst)).body, uae::write_result(false, false))
        << "another's";
    EXPECT_EQ(drone.send(7850, deregistration(kFirst)).body, uae::write_result(true, false));
    EXPECT_EQ(drone.send(7850, "<a/>").status, 400);

    start_uae(); // it is still registered
    nf_test::wait_tcp_listening(7850);
    EXPECT_EQ(drone.send(7850, deregistration(kSecond)).body, uae::write_result(true, true));
    EXPECT_EQ(drone.send(7850, deregistration(kSecond)).body, uae::write_result(true, false));
    nf_test::PhoneClient stranger(
        "3GPP-AKMA;" + phone.a_kid, std::vector<std::uint8_t>(32, 1), uae::kUaeInfoType);
    EXPECT_EQ(stranger.send(7850, registration(kSecond)).status, 0) << "a wrong key";
}

// Drones that listen for this server as well (ADR-0996). All have the same address here, so it is
// the A-KID that tells them apart.
class UaeDroneMessages : public UaeServer {
protected:
    void SetUp() override {
        UaeServer::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        start_aanf();
        first = sim(kFirst);
        second = sim(kSecond);
        listen();
    }
    void listen() {
        devices.emplace(
            app_keys::PhoneListener::Config{.name = "drones",
                                            .media_type = uae::kUaeInfoType,
                                            .address = "127.0.0.1",
                                            .port = 7854},
            [this](const std::string&,
                   const std::string& id) -> std::optional<app_keys::PhoneContext> {
                for (const auto* one : {&first, &second}) {
                    if (one->a_kid == id) {
                        return app_keys::PhoneContext{.key = one->kaf,
                                                      .supi = "",
                                                      .gpsi = one == &first ? kFirst : kSecond,
                                                      .until =
                                                          std::chrono::system_clock::now() + 1h};
                    }
                }
                return std::nullopt;
            },
            [this](const app_keys::PhoneContext& phone, const std::string& document) {
                const auto message = uae::read_message(document);
                const std::lock_guard lock(mutex);
                app_keys::PhoneListener::Reply reply;
                if (!message.has_value()) {
                    reply.status = 400;
                    return reply;
                }
                got[phone.gpsi].push_back(*message);
                const bool event = message->name == "DAA-server-event-info";
                reply.body = uae::write_message(
                    {.name = message->name,
                     .children = {{.name = event ? "acknowledgement" : "result",
                                   .text = refuses.contains(phone.gpsi) ? "negative"
                                           : event                      ? "yes"
                                                                        : "success"}}});
                return reply;
            });
    }
    void register_both() {
        ASSERT_EQ(first.client->send(7850, registration(kFirst)).body,
                  uae::write_result(false, true, 86400s));
        ASSERT_EQ(second.client->send(7850, registration(kSecond)).body,
                  uae::write_result(false, true, 86400s));
    }
    // The messages of this name that a drone got.
    std::vector<uae::Element> received(const std::string& gpsi, const std::string& name) {
        const std::lock_guard lock(mutex);
        std::vector<uae::Element> out;
        std::ranges::copy_if(
            got[gpsi], std::back_inserter(out), [&](const auto& one) { return one.name == name; });
        return out;
    }
    bool comes(const std::string& gpsi, const std::string& name, std::size_t count = 1) {
        return nf_test::wait_until_ready([&] { return received(gpsi, name).size() >= count; }, 10s);
    }
    json uss() const { return peers.base() + "/uss"; }
    json both() const { return {{"individualUasId", {{{"gpsi", kFirst}}, {{"caaId", "caa-2"}}}}}; }
    json polygon(double south, double north) const { // round the longitude of the cells
        return {{"geographicAreaList",
                 {{{"shape", "POLYGON"},
                   {"pointList",
                    {{{"lat", south}, {"lon", 54.9}},
                     {{"lat", south}, {"lon", 55.1}},
                     {{"lat", north}, {"lon", 55.1}},
                     {{"lat", north}, {"lon", 54.9}}}}}}}};
    }

    Sim first, second;
    std::mutex mutex;
    std::map<std::string, std::vector<uae::Element>> got;
    std::set<std::string> refuses;
    std::optional<app_keys::PhoneListener> devices; // last: its threads use the others
};

// TS 32.254 5.4.2.6: the caller pays, not the drone. Reports about drones cost nothing.
TEST_F(UaeServer, EachRequestIsCharged) {
    charged = true;
    ASSERT_TRUE(nf_test::register_chf());
    start_uae();
    ASSERT_EQ(call("POST", kStatus, status_of({uav("gpsi", kFirst)})).status, 200);
    EXPECT_EQ(call("GET", std::string(kStatus) + "/none").status, 404);
    constexpr const char* kCharging = "/nchf-convergedcharging/v3/chargingdata";
    ASSERT_TRUE(told(kCharging, 2));
    const auto events = peers.told(kCharging);
    ASSERT_EQ(events.size(), 2U);
    for (const auto& event : events) { // two workers send them, in any order
        const auto& info = event.at("nEFChargingInformation");
        const bool done = info.at("aPIResultCode") == 200;
        EXPECT_EQ(info.at("aPIName"), "uae-uav-status");
        EXPECT_EQ(event.at("oneTimeEventType"), "PEC");
        EXPECT_FALSE(event.at("subscriberIdentifier").get<std::string>().empty());
        const auto& usage = event.at("multipleUnitUsage")[0];
        EXPECT_EQ(usage.at("ratingGroup"), 19);
        EXPECT_EQ(usage.at("usedUnitContainer")[0].at("serviceSpecificUnits"), done ? 1 : 0);
    }
}

// TS 23.255 7.4.2.1 to 7.4.2.4.
TEST_F(UaeDroneMessages, TheC2ModeIsConfiguredSelectedAndSwitched) {
    ASSERT_TRUE(nf_test::register_chf());
    register_both();
    json data{{"uassId", uss()},
              {"uasId", both()},
              {"allowedC2CommModes",
               {"DIRECT_C2_COMMUNICATION",
                "NETWORK_ASSISTED_C2_COMMUNICATION",
                "UTM_NAVIGATED_C2_COMMUNICATION"}},
              {"c2CommModeSwitchTypes",
               {"DIRECT_TO_NETWORK_ASSISTED_C2",
                "NETWORK_ASSISTED_TO_DIRECT_C2",
                "NETWORK_ASSISTED_TO_UTM_NAVIGATED_C2"}},
              {"notificationUri", uss()},
              {"primaryC2CommMode", "DIRECT_C2_COMMUNICATION"},
              {"c2SwitchPolicies", {{"directC2LinkQualityThrlds", {{"nrRsrpThrldLow", 40}}}}}};
    const auto made = call("POST", "/uae-c2opmode-mngt/v1/initiate", data);
    ASSERT_EQ(made.status, 200) << made.body;
    EXPECT_EQ(json::parse(made.body), (json{{"c2OpConfirmed", true}}));
    ASSERT_TRUE(told("/uss/c2mode-mngt-completion", 1));
    EXPECT_EQ(peers.told("/uss/c2mode-mngt-completion")[0],
              (json{{"uasId", both()}, {"status", "SUCCESSFUL"}}));
    const auto message = received(kSecond, "c2-communication-modes-configuration-info");
    ASSERT_EQ(message.size(), 1U);
    const auto* config = message[0].child("c2-operation-mode-management-configuration");
    ASSERT_NE(config, nullptr);
    EXPECT_EQ(config->value("allowed-C2-communication-modes"),
              "direct, network assisted, USS/UTM navigated");
    EXPECT_EQ(json::parse(config->value("policy-of-C2-switching")), data["c2SwitchPolicies"]);

    // Another system does not take them over.
    auto other = data;
    other["uassId"] = peers.base() + "/other";
    EXPECT_EQ(json::parse(call("POST", "/uae-c2opmode-mngt/v1/initiate", other).body),
              (json{{"c2OpConfirmed", false}}));

    const auto selected = first.client->send(
        7850,
        in_uae_info("<c2-communication-mode-notification-info><UAS-id><uaeString>" +
                    std::string(kFirst) +
                    "</uaeString></UAS-id><selected-primary-C2-communication-mode>direct"
                    "</selected-primary-C2-communication-mode>"
                    "</c2-communication-mode-notification-info>"));
    EXPECT_EQ(selected.status, 200);
    EXPECT_TRUE(uae::messages::agreed(selected.body)) << selected.body;
    ASSERT_EQ(peers.told("/uss/inform-selec-c2mode").size(), 1U);
    EXPECT_EQ(peers.told("/uss/inform-selec-c2mode")[0].at("selPrimaryC2CommMode"),
              "DIRECT_C2_COMMUNICATION");

    const auto trouble =
        in_uae_info("<c2-related-trigger-event-report><application-QoS-related-event>loss"
                    "</application-QoS-related-event></c2-related-trigger-event-report>");
    peers.answer("/uss/inform-c2mode-switch", {{"c2OpConfirmed", false}});
    EXPECT_EQ(first.client->send(7850, trouble).status, 403) << "its system says no";
    peers.answer("/uss/inform-c2mode-switch", {{"c2OpConfirmed", true}});
    const auto switched = first.client->send(7850, trouble);
    ASSERT_EQ(switched.status, 200);
    EXPECT_NE(switched.body.find(">direct to network-assisted<"), std::string::npos)
        << switched.body;
    const auto asked = peers.told("/uss/inform-c2mode-switch")[1];
    EXPECT_EQ(asked.at("c2CommModeSwitchType"), "DIRECT_TO_NETWORK_ASSISTED_C2");
    EXPECT_EQ(asked.at("switchingCause"), "DIRECT_LINK_QUALITY_DEGRADATION");
    // Where they are is not known, so direct is no choice.
    const auto again = first.client->send(7850, trouble);
    EXPECT_NE(again.body.find(">network-assisted to USS/UTM navigated<"), std::string::npos)
        << again.body;
    // ADR-1004: the CHF knows which link steers it.
    ASSERT_TRUE(told("/chf-admin/v1/facts/" + std::string(kFirst) + "/c2-mode", 3));
    EXPECT_EQ(peers.facts(kFirst, "c2-mode")[0], "DIRECT_C2_COMMUNICATION");
    // It could not: it is still network assisted. Now both are in one cell.
    EXPECT_EQ(first.client
                  ->send(7850,
                         in_uae_info("<c2-operation-mode-switching-performed><result>negative"
                                     "</result></c2-operation-mode-switching-performed>"))
                  .status,
              200);
    ASSERT_TRUE(follows(6));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_EQ(moves(kSecond, "000000010"), 204);
    const auto direct = first.client->send(7850, trouble);
    EXPECT_NE(direct.body.find(">network-assisted to direct<"), std::string::npos) << direct.body;
}

// 7.6.2.1 to 7.6.2.5.
TEST_F(UaeDroneMessages, ADroneChangesItsDroneSystem) {
    register_both();
    const json target{{"ussId", "uss-b.test"},
                      {"ussServArea", polygon(25.05, 25.2)},
                      {"ussServReqs", {{{"reqName", "video"}, {"reqValue", "MQ=="}}}},
                      {"dnais", {"dnai-b"}},
                      {"lunId", "lun-1"}};
    const json policy{{"uasId", {{"groupId", "uas-1@operator.test"}}},
                      {"notifUri", peers.base() + "/uss/change"},
                      {"multiUssPol",
                       {{"servingUssId", "uss-a.test"},
                        {"servingUssInfo", "first"},
                        {"ussChangeArea", polygon(24.9, 25.05)},
                        {"allowedTgtUsss", {target}}}}};
    const json wanted{{"requestorId", uss()}, {"ussChangePol", policy}};
    {
        const std::lock_guard lock(mutex);
        refuses = {kSecond};
    }
    const auto made = call("POST", "/uae-ucm/v1/policies", wanted);
    ASSERT_EQ(made.status, 200) << made.body;
    EXPECT_EQ(json::parse(made.body), (json{{"ussChangePol", policy}}));
    ASSERT_TRUE(told("/uss/change", 1));
    EXPECT_EQ(peers.told("/uss/change")[0],
              (json{{"event", "USS_CHG_POL_CONFIG_STATUS"}, {"polConfigStatus", false}}));
    // The one that did not take it gets it again when it registers again.
    {
        const std::lock_guard lock(mutex);
        refuses.clear();
    }
    register_both();
    ASSERT_TRUE(told("/uss/change", 2));
    EXPECT_EQ(peers.told("/uss/change")[1].at("polConfigStatus"), true);
    EXPECT_EQ(received(kFirst, "Multi-USS-configuration")[0].value("Serving-USS-information"),
              "uss-a.test");

    json change{{"requestorId", uss()},
                {"uasId", policy["uasId"]},
                {"targetUssId", "uss-b.test"},
                {"targetUssInfo", {{"ussEdpt", {{"uri", "https://uss-b.test"}}}}}};
    const auto done = call("POST", "/uae-ucm/v1/request-usschange", change);
    EXPECT_EQ(done.status, 204) << done.body;
    ASSERT_EQ(received(kSecond, "USS-change-request").size(), 1U);
    EXPECT_EQ(received(kSecond, "USS-change-request")[0].value("Target-USS"), "uss-b.test");
    change["targetUssId"] = "uss-c.test";
    EXPECT_EQ(call("POST", "/uae-ucm/v1/request-usschange", change).status, 403)
        << "no policy allows this one";

    EXPECT_EQ(first.client
                  ->send(7850,
                         in_uae_info("<USS-change-notification-info><Reason>emergency</Reason>"
                                     "<Target-USS-information>uss-b.test</Target-USS-information>"
                                     "</USS-change-notification-info>"))
                  .status,
              200);
    ASSERT_TRUE(told("/uss/change", 3));
    EXPECT_EQ(peers.told("/uss/change")[2],
              (json{{"event", "UAE_CLIENT_ASSIST_USS_CHG"}, {"tgtUssId", "uss-b.test"}}));

    // Out of the area of the first system, into that of the other. Told once.
    ASSERT_TRUE(follows(6));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_EQ(moves(kFirst, "000000030"), 204);
    ASSERT_EQ(moves(kFirst, "000000030"), 204);
    ASSERT_TRUE(told("/uss/change", 4));
    EXPECT_EQ(peers.told("/uss/change")[3],
              (json{{"event", "UAE_SERVER_TRIGG_USS_CHG"},
                    {"tgtUssId", "uss-b.test"},
                    {"ussChgInfo",
                     {{"servingUssId", "uss-a.test"},
                      {"targetUssId", "uss-b.test"},
                      {"lunId", "lun-1"},
                      {"mobilityEvent", "OUT_OF_USS_SERV_AREA"}}}}));

    const auto location = location_of(made);
    const auto merge = "application/merge-patch+json";
    const auto patched = call("PATCH", location, {{"multiUssPol", nullptr}}, merge);
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_FALSE(json::parse(patched.body).contains("multiUssPol"));
    ASSERT_TRUE(told("/uss/change", 5));
    EXPECT_EQ(peers.told("/uss/change")[4].at("polConfigStatus"), true);
    change["targetUssId"] = "uss-b.test";
    EXPECT_EQ(call("POST", "/uae-ucm/v1/request-usschange", change).status, 403);
    EXPECT_EQ(call("DELETE", location).status, 204);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto last = received(kFirst, "Multi-USS-configuration").back();
            return last.children.size() == 1; // the UAS-id alone takes it away
        },
        10s));
    EXPECT_EQ(call("GET", location).status, 404);
    EXPECT_EQ(peers.told("/uss/change").size(), 5U) << "nothing twice";
}

// 7.7.2.1 and 7.7.2.2.
TEST_F(UaeDroneMessages, DronesAreWarnedOfEachOther) {
    register_both();
    const json own{{"individualUasId", {{{"gpsi", kFirst}}}}};
    const json policy{{"uasId", own},
                      {"notifUri", uss()},
                      {"daaAppPol", {{"daaTriggThresholds", {{"lowerDistThresh", 50.0}}}}}};
    const json event{{"uasId", {{"individualUasId", {{{"gpsi", kSecond}}}}}},
                     {"uasLocInfo", {{"userLocation", in_cell("000000020")}}},
                     {"alert", "RISK_OF_COLLISION"}};
    const json inform{{"requestorId", uss()}, {"uasId", own}, {"daaEventsInfo", {event}}};
    EXPECT_EQ(call("POST", "/uae-daa/v1/inform-events", inform).status, 403) << "no policy yet";
    const auto made =
        call("POST", "/uae-daa/v1/policies", {{"requestorId", uss()}, {"daaPol", policy}});
    ASSERT_EQ(made.status, 200) << made.body;
    ASSERT_TRUE(told("/uss/daa-policy", 1));
    EXPECT_EQ(peers.told("/uss/daa-policy")[0], (json{{"status", "SUCCESSFUL"}}));
    EXPECT_EQ(json::parse(received(kFirst, "DAA-support-configuration-info")[0].value(
                  "DAA-triggering-thresholds")),
              (json{{"lowerDistThresh", 50.0}}));

    EXPECT_EQ(call("POST", "/uae-daa/v1/inform-events", inform).status, 204);
    const auto warned = received(kFirst, "DAA-server-event-info");
    ASSERT_EQ(warned.size(), 1U);
    EXPECT_EQ(json::parse(warned[0].value("UAS-identity")), event["uasId"]);

    // The other way: the drone has seen one, and its system knows more.
    auto known = event;
    known["alert"] = "COLLISION_RESOLVED";
    peers.answer("/uss/daa-events", {{"uasId", own}, {"daaEventsInfo", {known}}});
    const auto seen =
        "<DAA-client-event-info><UAS-id>" + std::string(kFirst) +
        "</UAS-id><UAE-layer-detected-information><UAS-identity>" + kSecond +
        "</UAS-identity><Location-information>" + event["uasLocInfo"].dump() +
        "</Location-information><associated-alert>RISK_OF_COLLISION</associated-alert>"
        "</UAE-layer-detected-information></DAA-client-event-info>";
    const auto answer = first.client->send(7850, in_uae_info(seen));
    ASSERT_EQ(answer.status, 200) << answer.body;
    const auto ack = uae::read_message(answer.body);
    ASSERT_TRUE(ack.has_value());
    EXPECT_EQ(ack->value("acknowledgement"), "yes");
    EXPECT_EQ(ack->value("UAE-layer-detected-information"), "COLLISION_RESOLVED");
    EXPECT_EQ(peers.told("/uss/daa-events")[0], (json{{"uasId", own}, {"daaEventsInfo", {event}}}));
    EXPECT_EQ(second.client->send(7850, in_uae_info(seen)).status, 403) << "not its own ID";

    // It does not answer any more.
    devices.reset();
    EXPECT_EQ(call("POST", "/uae-daa/v1/inform-events", inform).status, 503);
}

// 7.9.2.
TEST_F(UaeDroneMessages, TheFlightPathIsWatched) {
    register_both();
    const json config{{"uasId", {{"individualUasId", {{{"gpsi", kFirst}}}}}},
                      {"notifUri", uss()},
                      {"paramsUuPc5", {{"qosParams", {{"maxLatency", 40}}}}}};
    const auto made =
        call("POST", "/uae-fpm/v1/configurations", {{"requestorId", uss()}, {"monConfig", config}});
    ASSERT_EQ(made.status, 201) << made.body;
    ASSERT_TRUE(told("/uss/notify-comp", 1));
    EXPECT_EQ(peers.told("/uss/notify-comp")[0], (json{{"status", "SUCCESSFUL"}}));
    ASSERT_TRUE(follows(3));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    const auto report = in_uae_info("<flight-path-event-report><report><QoS-event>latency"
                                    "</QoS-event><waypoint-event-PC5>2</waypoint-event-PC5>"
                                    "</report></flight-path-event-report>");
    EXPECT_EQ(first.client->send(7850, report).status, 200);
    EXPECT_EQ(second.client->send(7850, report).status, 403) << "nobody asked it to";
    ASSERT_TRUE(told("/uss/notify-events", 1));
    const auto notice = peers.told("/uss/notify-events")[0];
    const auto location = location_of(made);
    EXPECT_EQ(notice.at("configId"), location.substr(location.rfind('/') + 1));
    EXPECT_EQ(notice.at("reportsUuPc5")[0].at("event"), "QOS");
    EXPECT_EQ(notice.at("reportsUuPc5")[0].at("location"),
              (json{{"userLocation", in_cell("000000010")}}));
    EXPECT_EQ(notice.at("reportsPc5")[0].at("event"), "WAYPOINT");
    const auto merge = "application/merge-patch+json";
    EXPECT_EQ(
        call("PATCH", location, {{"paramsUuPc5", {{"qosParams", {{"nrRsrpThrldLow", 3}}}}}}, merge)
            .status,
        400);

    start_uae(); // it is still there, and the drone need not register again
    nf_test::wait_tcp_listening(7850);
    EXPECT_EQ(json::parse(call("GET", "/uae-fpm/v1/configurations").body), json::array({config}));
    EXPECT_EQ(first.client->send(7850, report).status, 200);
    EXPECT_TRUE(told("/uss/notify-events", 2));
    EXPECT_EQ(call("DELETE", location).status, 204);
    EXPECT_TRUE(comes(kFirst, "flight-path-reporting-configuration-info", 2));
}

// 7.11.2.
TEST_F(UaeDroneMessages, NoDroneTransmitsWhereItMayNot) {
    follow_drones = true;
    start_uae();
    nf_test::wait_tcp_listening(7850);
    ASSERT_EQ(first.client->send(7850, registration(kFirst)).status, 200);
    const json zone{{"ntzPolId", "hospital"},
                    {"ntzArea", polygon(25.05, 25.2)},
                    {"altitudeReqs", {{"ceilingLimit", 120.0}}},
                    {"freqBands", {{{"name", "NR_EARFCN"}, {"value", "n78"}}}}};
    json config{{"ntzPolicies", {{"hospital", zone}}}, {"notifUri", uss()}};
    const auto made =
        call("POST", "/uae-ntz/v1/configurations", {{"requestorId", uss()}, {"ntzConfig", config}});
    ASSERT_EQ(made.status, 201) << made.body;
    ASSERT_TRUE(told("/uss/notify-comp", 1));
    EXPECT_EQ(peers.told("/uss/notify-comp")[0], (json{{"status", "SUCCESSFUL"}}));
    const auto message = received(kFirst, "NTZ-configuration-info");
    ASSERT_EQ(message.size(), 1U);
    const auto* area = message[0].child("NTZ-configuration")->child("geographic-area-ID");
    ASSERT_NE(area, nullptr);
    EXPECT_EQ(area->child("ceiling-altitude")->value("threebytes"), "120");
    EXPECT_EQ(area->child("restricted-frequency-band")->value("rat-type"), "NG-RAN");
    // One that comes later learns of it at once.
    ASSERT_EQ(second.client->send(7850, registration(kSecond)).status, 200);
    EXPECT_TRUE(comes(kSecond, "NTZ-configuration-info"));

    // The drone sees it itself.
    const auto notice = [](const std::string& transmission) {
        return in_uae_info("<NTZ-notification><NTZ-status>NTZ imminent entry</NTZ-status>"
                           "<NTZ-transmission-information>" +
                           transmission +
                           "</NTZ-transmission-information><time>2026-12-30T10:00:00Z</time>"
                           "<location-information>{\"cellId\":\"c\"}</location-information>"
                           "<NTZ-enforcement-time><estimated-start-time>2026-12-30T10:00:05Z"
                           "</estimated-start-time></NTZ-enforcement-time></NTZ-notification>");
    };
    EXPECT_EQ(first.client->send(7850, notice("off")).status, 400);
    EXPECT_EQ(
        first.client
            ->send(7850,
                   notice(R"({"status":"OFF","freqBands":[{"name":"NR_EARFCN","value":"n78"}]})"))
            .status,
        200);
    ASSERT_TRUE(told("/uss/notify-events", 1));
    const auto seen = peers.told("/uss/notify-events")[0].at("reports")[0];
    EXPECT_EQ(seen.at("event"), "IMMINENT_ENTRY");
    EXPECT_EQ(seen.at("ntzTransInfo").at("status"), "OFF");
    EXPECT_EQ(seen.at("ntzEnforceInfo").at("estStartTime"), "2026-12-30T10:00:05Z");

    // The server sees it: into the zone, and out of it.
    ASSERT_TRUE(follows(6));
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_EQ(moves(kFirst, "000000030"), 204);
    ASSERT_TRUE(comes(kFirst, "trigger-NTZ-info"));
    EXPECT_NE(received(kFirst, "trigger-NTZ-info")[0].child("NTZ-trigger-information"), nullptr);
    ASSERT_TRUE(told("/uss/notify-events", 2));
    EXPECT_EQ(peers.told("/uss/notify-events")[1].at("reports")[0].at("ntzTransInfo").at("status"),
              "OFF");
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_TRUE(comes(kFirst, "trigger-NTZ-info", 2));
    EXPECT_EQ(received(kFirst, "trigger-NTZ-info")[1].child("NTZ-trigger-information"), nullptr);
    ASSERT_TRUE(told("/uss/notify-events", 3));
    EXPECT_EQ(peers.told("/uss/notify-events")[2].at("reports")[0].at("event"), "EXIT");

    const auto policy =
        first.client->send(7850,
                           in_uae_info("<new-NTZ-policy-info><UAS-id>" + std::string(kFirst) +
                                       "</UAS-id></new-NTZ-policy-info>"));
    ASSERT_EQ(policy.status, 200);
    EXPECT_NE(policy.body.find("<NTZ-configuration>"), std::string::npos) << policy.body;

    config["ntzPolicies"]["hospital"]["ntzArea"] = {
        {"taiList", {{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}}}};
    EXPECT_EQ(call("PUT", location_of(made), config).status, 400) << "no drone can be told of it";
}

// TS 24.257 6.2 and 6.9: from a drone to those around it.
TEST_F(UaeDroneMessages, DronesHearOfAndFromTheirNeighbours) {
    follow_drones = true;
    start_uae();
    nf_test::wait_tcp_listening(7850);
    register_both();
    ASSERT_TRUE(follows(6));
    const auto subscribed = first.client->send(
        7850,
        in_uae_info(
            "<Subscribe-host-UAV-dynamic-info><UAS-id>" + std::string(kFirst) +
            "</UAS-id><application-defined-proximity-range-info>5000"
            "</application-defined-proximity-range-info></Subscribe-host-UAV-dynamic-info>"));
    ASSERT_EQ(subscribed.status, 200);
    EXPECT_TRUE(uae::messages::agreed(subscribed.body)) << subscribed.body;
    ASSERT_EQ(moves(kFirst, "000000010"), 204);
    ASSERT_EQ(moves(kSecond, "000000020"), 204);
    ASSERT_TRUE(comes(kFirst, "Notification-of-host-UAV-dynamic-info"));
    const auto* near =
        received(kFirst, "Notification-of-host-UAV-dynamic-info")[0].child("list-of-UAVs-info");
    ASSERT_NE(near, nullptr);

    const auto said = [](const std::string& range) {
        return in_uae_info(
            "<UAV-application-message-info>"
            "<application-defined-proximity-range-info>" +
            range +
            "</application-defined-proximity-range-info><application-payload>a &lt; b"
            "</application-payload></UAV-application-message-info>");
    };
    EXPECT_EQ(first.client->send(7850, said("500")).status, 200);
    EXPECT_EQ(first.client->send(7850, said("5000")).status, 200);
    ASSERT_TRUE(comes(kSecond, "UAV-application-message-info"));
    const auto heard = received(kSecond, "UAV-application-message-info");
    EXPECT_EQ(heard.size(), 1U) << "nobody is within 500 m";
    EXPECT_EQ(heard[0].value("application-payload"), "a < b");
    EXPECT_EQ(heard[0].value("UAV-id"), kFirst);
    EXPECT_EQ(second.client->send(7850, deregistration(kSecond)).status, 200);
    EXPECT_EQ(second.client->send(7850, said("5000")).status, 403) << "not registered";
}

// TS 23.255 7.10.2.1.
TEST_F(UaeServer, PlansAFlightRoute) {
    ASSERT_TRUE(nf_test::register_chf());
    constexpr const char* kRoute = "/uae-frs/v1/fr-request";
    const auto waypoint = [](double longitude, const char* time) {
        return json{{"location",
                     {{"shape", "POINT_ALTITUDE"},
                      {"point", {{"lat", 25.2}, {"lon", longitude}}},
                      {"altitude", 80.0}}},
                    {"time", time}};
    };
    json wanted{{"requestorId", peers.base() + "/uss"},
                {"uavId", {{"gpsi", kFirst}}},
                {"flightChars",
                 {{"flightStart", waypoint(55.22, "2099-12-30T08:00:00Z")},
                  {"flightEnd", waypoint(55.28, "2099-12-30T08:20:00Z")},
                  {"reqMinQos", {{"nrRsrpThrldLow", 50}, {"nrRsrpThrldHigh", 90}}},
                  {"servAvail", 95}}}};
    const auto planned = call("POST", kRoute, wanted);
    ASSERT_EQ(planned.status, 200) << planned.body;
    const auto places = json::parse(planned.body).at("frWaypointsList");
    ASSERT_GE(places.size(), 1U);
    for (const auto& place : places) {
        EXPECT_EQ(place.at("location").at("shape"), "POINT_ALTITUDE");
        EXPECT_NEAR(place.at("location").at("altitude").get<double>(), 80, 1e-6);
        EXPECT_GT(place.at("time").get<std::string>(), "2099-12-30T08:00:00");
        EXPECT_LT(place.at("time").get<std::string>(), "2099-12-30T08:20:00");
        EXPECT_GT(std::abs(place.at("location").at("point").at("lat").get<double>() - 25.2), 0.008)
            << "round the closed area";
    }

    // ADR-1009: the drone is followed until it is where the route ends.
    const auto fact = [&](const char* name) { return peers.facts(kFirst, name); };
    const auto arrived = "/chf-admin/v1/facts/" + std::string(kFirst) + "/arrived";
    ASSERT_TRUE(told(arrived, 1));
    EXPECT_TRUE(follows(3));
    ASSERT_EQ(moves(kFirst, "0000000A1"), 204);
    start_uae(); // it is still expected
    ASSERT_EQ(moves(kFirst, "0000000A2"), 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return fact("arrived").back() == true; }, 10s))
        << fact("arrived");
    EXPECT_EQ(fact("arrived"), json::array({false, true}));
    EXPECT_EQ(fact("flight-refused"), json::array({false}));
    EXPECT_TRUE(follows(0));

    auto better = wanted;
    better["flightChars"]["reqMinQos"]["nrRsrpThrldLow"] = 61;
    EXPECT_EQ(call("POST", kRoute, better).status, 403);
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return fact("flight-refused").back() == true; }, 10s))
        << fact("flight-refused");
    auto back = wanted;
    back["flightChars"]["flightEnd"]["time"] = "2099-12-30T07:00:00Z";
    EXPECT_EQ(call("POST", kRoute, back).status, 400);
    auto nobody = wanted;
    nobody["uavId"] = {{"caaId", "nobody"}};
    EXPECT_EQ(call("POST", kRoute, nobody).status, 400);
    wanted.erase("requestorId");
    EXPECT_EQ(call("POST", kRoute, wanted).status, 400);
}

TEST_F(UaeServer, RefusesWhatItCannotServe) {
    const auto cause = [](const http2::ClientResponse& resp) {
        return json::parse(resp.body, nullptr, false).value("cause", "");
    };
    const auto unknown = call("POST", kStatus, status_of({uav("caaId", "nobody")}));
    EXPECT_EQ(unknown.status, 400);
    EXPECT_EQ(cause(unknown), "MANDATORY_IE_INCORRECT");
    EXPECT_EQ(call("POST", kStatus, status_of({})).status, 400);
    auto words = near(kFirst, 1);
    words["proxRangInfo"] = {{"rangeInfo", "close"}};
    EXPECT_EQ(call("POST", kNear, words).status, 400);
    EXPECT_EQ(call("POST", kNear, {{"uavId", {{"gpsi", kFirst}}}}).status, 400);
    EXPECT_EQ(call("PUT", std::string(kNear) + "/none", near(kFirst, 1)).status, 404);
    EXPECT_EQ(call("DELETE", std::string(kNear) + "/none").status, 404);
    EXPECT_EQ(call("GET", kNear).body, "[]");

    const auto good = std::exchange(token, "");
    EXPECT_EQ(call("GET", kNear).status, 401);
    EXPECT_EQ(call("POST", "/uae-callback/v1/monitoring/nobody", json::object()).status, 404);
    token = good;
    start_uae({"another"});
    EXPECT_EQ(call("GET", kNear).status, 403);
}

} // namespace
