// ADR-0972: the UAE server (TS 29.257, TS 23.255 V19.5.0 7.5 and 7.8) through the real nrf, nef and
// uae over mTLS with OAuth2. The UDM that says where the drones are, and the drone system (USS)
// that hears of it, are scripted here.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "nearby.hpp"
#include "positions.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "tracker.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kUae = "https://127.0.0.1:7849";
constexpr const char* kStatus = "/uae-uav-status/v1/subscriptions";
constexpr const char* kNear = "/uae-udi/v1/subscriptions";
constexpr const char* kFirst = "msisdn-99970000001";
constexpr const char* kSecond = "msisdn-99970000002";

// UserLocation of TS29571_CommonData.yaml.
json in_cell(const std::string& cell) {
    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    return {{"nrLocation",
             {{"tai", {{"plmnId", plmn}, {"tac", "000001"}}},
              {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}}}};
}
json uav(const char* kind, const char* id) {
    auto out = json::object();
    out[kind] = id;
    return out;
}
// A degree of latitude is 111,195 m on a sphere of the mean radius.
const json kCells = json::array(
    {{{"nr_cell_id", "000000010"}, {"latitude", 25.000}, {"longitude", 55.0}},
     {{"nr_cell_id", "000000020"}, {"latitude", 25.009}, {"longitude", 55.0}},   // 1,001 m
     {{"nr_cell_id", "000000030"}, {"latitude", 25.090}, {"longitude", 55.0}}}); // 10,008 m

TEST(UaePositions, AreKnownFromTheAreaOrTheCell) {
    const auto cells = uae::parse_cells(kCells);
    ASSERT_TRUE(cells);
    const auto cell = uae::coordinates_of({{"userLocation", in_cell("000000020")}}, *cells);
    ASSERT_TRUE(cell);
    EXPECT_DOUBLE_EQ(cell->latitude, 25.009);
    EXPECT_FALSE(uae::coordinates_of({{"userLocation", in_cell("0000000FF")}}, *cells));
    EXPECT_FALSE(uae::coordinates_of(json::object(), *cells));
    // The area is better than the cell.
    const auto point = uae::coordinates_of(
        {{"geographicArea", {{"shape", "POINT"}, {"point", {{"lat", 1.0}, {"lon", 2.0}}}}},
         {"userLocation", in_cell("000000020")}},
        *cells);
    ASSERT_TRUE(point);
    EXPECT_DOUBLE_EQ(point->longitude, 2.0);
    const json corners = json::array(
        {{{"lat", 0.0}, {"lon", 0.0}}, {{"lat", 0.0}, {"lon", 3.0}}, {{"lat", 3.0}, {"lon", 0.0}}});
    const auto polygon = uae::coordinates_of(
        {{"geographicArea", {{"shape", "POLYGON"}, {"pointList", corners}}}}, *cells);
    ASSERT_TRUE(polygon);
    EXPECT_DOUBLE_EQ(polygon->latitude, 1.0);
    EXPECT_FALSE(uae::parse_cells(json::array({{{"nr_cell_id", "1"}}})));
    EXPECT_FALSE(
        uae::parse_cells(json::array({{{"nr_cell_id", "1"}, {"latitude", 91}, {"longitude", 0}}})));
}

TEST(UaePositions, DistancesAreInMetres) {
    EXPECT_NEAR(uae::metres_between({25.0, 55.0}, {25.009, 55.0}), 1000.8, 0.1);
    EXPECT_NEAR(uae::metres_between({0, 179.999}, {0, -179.999}), 222.4, 0.1);
    EXPECT_DOUBLE_EQ(uae::metres_between({25.0, 55.0}, {25.0, 55.0}), 0.0);
}

TEST(UaeNearby, OnlyThoseInTheRangeAreTold) {
    const auto cells = uae::parse_cells(kCells).value();
    const auto at = [](const char* cell) {
        return uae::UavState{
            .location = {{"userLocation", in_cell(cell)}}, .status = "", .status_time = ""};
    };
    const std::map<std::string, uae::UavState> uavs{{"host", at("000000010")},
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
    uae::UavState state;
    const auto report = [](json one) {
        return json{{"monitoringEventReports", json::array({one})}};
    };
    EXPECT_FALSE(uae::apply_reports(state, json{{"subscription", "s"}}, "now"));
    EXPECT_FALSE(uae::apply_reports(state, report({{"monitoringType", "ROAMING_STATUS"}}), "now"));
    EXPECT_TRUE(uae::apply_reports(
        state,
        report({{"monitoringType", "LOCATION_REPORTING"}, {"locationInfo", {{"cellId", "c"}}}}),
        "now"));
    EXPECT_EQ(state.location, (json{{"cellId", "c"}}));
    EXPECT_TRUE(state.status.empty());
    EXPECT_TRUE(
        uae::apply_reports(state, report({{"monitoringType", "LOSS_OF_CONNECTIVITY"}}), "now"));
    EXPECT_EQ(state.status, "LOSS_OF_CONNECTIVITY");
    EXPECT_EQ(state.status_time, "now");
    EXPECT_EQ(state.location, (json{{"cellId", "c"}})) << "the last place is still known";
}

http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// The UDM, and the drone system.
class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        server_.add_route(
            "POST", "/nudm-ee/v1/{ueIdentity}/ee-subscriptions", [this](const http2::Request& req) {
                const auto body = json::parse(req.body);
                const auto type = body.at("monitoringConfigurations").at("0").at("eventType");
                const std::lock_guard lock(mutex_);
                const auto id = "ee-" + std::to_string(++last_id_);
                followed_[id] = {req.path_params.at("ueIdentity"), type.get<std::string>()};
                callbacks_[followed_[id]] = body.at("callbackReference").get<std::string>();
                auto resp = http2::Response::json(201, req.body);
                resp.headers.emplace("location", req.path + "/" + id);
                return resp;
            });
        server_.add_route("DELETE",
                          "/nudm-ee/v1/{ueIdentity}/ee-subscriptions/{id}",
                          [this](const http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              followed_.erase(req.path_params.at("id"));
                              http2::Response resp;
                              resp.status = 204;
                              return resp;
                          });
        for (const std::string path : {"/uss/uav-status", "/near"}) {
            server_.add_route("POST", path, [this, path](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                told_[path].push_back(json::parse(req.body));
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        }
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Peers() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    std::size_t followed() {
        const std::lock_guard lock(mutex_);
        return followed_.size();
    }
    std::string callback(const std::string& gpsi, const std::string& type) {
        const std::lock_guard lock(mutex_);
        return callbacks_[{gpsi, type}];
    }
    std::vector<json> told(const std::string& path) {
        const std::lock_guard lock(mutex_);
        return told_[path];
    }

private:
    std::mutex mutex_;
    int last_id_ = 0;
    std::map<std::string, std::pair<std::string, std::string>> followed_;
    std::map<std::pair<std::string, std::string>, std::string> callbacks_;
    std::map<std::string, std::vector<json>> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

std::string location_of(const http2::ClientResponse& resp) {
    const auto it = resp.headers.find("location");
    return it == resp.headers.end() ? "" : it->second;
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
        req.body = "grant_type=client_credentials&nfInstanceId=" +
                   std::string(nf_test::kTestAfInstanceId) +
                   "&scope=uae-uav-status%20uae-udi&targetNfType=AF";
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
        cfg["uav_ids"] = {{"caa-2", kSecond}};
        cfg["consumers"] = consumers;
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

    Peers peers;
    std::string token;
    http2::Client client{tls_of("hello-nf")};
    const std::string suffix = std::to_string(::getpid()) + ".json";
    const std::string nef_config = std::filesystem::temp_directory_path() / ("uae-nef-" + suffix);
    const std::string uae_config = std::filesystem::temp_directory_path() / ("uae-" + suffix);
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, uae_;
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
