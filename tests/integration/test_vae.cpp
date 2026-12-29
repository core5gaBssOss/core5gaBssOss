// ADR-0978: the VAE server (TS 29.486, TS 23.286 V19.1.0 9.10.3 and 9.16) through the real nrf, nef
// and vae over mTLS with OAuth2. The UDM that says where the vehicles are, and the service that
// hears of it, are scripted (enabler_peers.hpp).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <unistd.h>
#include <vector>

#include "enabler_peers.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;
using nf_test::in_cell;

constexpr const char* kVae = "https://127.0.0.1:7851";
constexpr const char* kNearby = "/vae-hdmap-dynamic-info/v1/subscriptions";
constexpr const char* kAreas = "/vae-service-continuity/v1/geo-areas/";
constexpr const char* kCar = "msisdn-99970000001";
constexpr const char* kBus = "msisdn-99970000002";

class VaeServer : public ::testing::Test {
protected:
    void SetUp() override {
        const char* env = std::getenv("VAE_REDIS_URL");
        const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(url);
            std::vector<std::string> keys;
            redis.keys("vae-test*", std::back_inserter(keys));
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
        start_vae();
        ASSERT_TRUE(nf_test::wait_registered("AF", "vae-hdmap-dynamic-info"));
        nf_test::register_test_nf(nf_test::kTestAfInstanceId, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" +
                   std::string(nf_test::kTestAfInstanceId) +
                   "&scope=vae-hdmap-dynamic-info%20vae-service-continuity&targetNfType=AF";
        const auto resp = nf_test::test_af_client().send(req);
        ASSERT_TRUE(resp.has_value() && resp->status == 200);
        token = json::parse(resp->body).at("access_token").get<std::string>();
    }
    void start_vae(const std::vector<std::string>& consumers = {}) {
        vae_.reset();
        std::ifstream in(VAE_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["state_name"] = "vae-test";
        cfg["cells"] = nf_test::kCells;
        cfg["v2x_ues"] = {{"car-1", kCar}, {"bus-7", kBus}};
        cfg["service_areas"] = {{"harbour", {"platooning"}}};
        cfg["consumers"] = consumers;
        std::ofstream(vae_config) << cfg.dump(2);
        ::setenv("VAE_CONFIG_FILE", vae_config.c_str(), 1);
        vae_.emplace(VAE_PATH);
        ::unsetenv("VAE_CONFIG_FILE");
        nf_test::wait_tcp_listening(7851);
    }

    http2::ClientResponse
    call(const std::string& method, const std::string& path, const json& body = {}) {
        http2::ClientRequest req;
        req.method = method;
        req.url = path.starts_with("https:") ? path : kVae + path;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    // The UDM reports to the NEF.
    int moves(const std::string& gpsi, const std::string& cell) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = peers.callback(gpsi, "LOCATION_REPORTING");
        req.headers.emplace("content-type", "application/json");
        json one{{"referenceId", 0},
                 {"eventType", "LOCATION_REPORTING"},
                 {"timeStamp", "2026-12-29T18:00:00Z"},
                 {"report", {{"location", in_cell(cell)}}}};
        req.body = json::array({one}).dump();
        const auto resp = client.send(req);
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    }
    bool follows(std::size_t count) {
        return nf_test::wait_until_ready([&] { return peers.followed() == count; }, 25s);
    }
    bool told(std::size_t count) {
        return nf_test::wait_until_ready([&] { return peers.told("/near").size() >= count; }, 10s);
    }
    json near(const std::string& ue, int range) const {
        return {{"ueId", ue}, {"range", range}, {"notifUri", peers.base() + "/near"}};
    }

    nf_test::Peers peers;
    std::string token;
    http2::Client client{nf_test::tls_of("hello-nf")};
    const std::string suffix = std::to_string(::getpid()) + ".json";
    const std::string nef_config = std::filesystem::temp_directory_path() / ("vae-nef-" + suffix);
    const std::string vae_config = std::filesystem::temp_directory_path() / ("vae-" + suffix);
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, vae_;
};

// TS 23.286 9.16.3, 9.16.4 and 9.16.6.
TEST_F(VaeServer, TellsWhichVehiclesAreNear) {
    const auto wanted = near("car-1", 5000);
    const auto made = call("POST", kNearby, wanted);
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(json::parse(made.body), wanted);
    const auto location = nf_test::location_of(made);
    EXPECT_TRUE(location.starts_with(std::string(kVae) + kNearby + "/")) << location;
    ASSERT_TRUE(follows(6)) << "three events of both, " << peers.followed();
    ASSERT_EQ(moves(kCar, "000000010"), 204);
    ASSERT_EQ(moves(kBus, "000000020"), 204);
    ASSERT_TRUE(told(1));
    EXPECT_EQ(peers.told("/near")[0],
              (json{{"resourceUri", location},
                    {"nearbyUeInfo",
                     json::array({{{"nearbyUeId", "bus-7"},
                                   {"location", in_cell("000000020")},
                                   {"distance", 1001}}})}}));

    start_vae(); // the subscription and the places are kept
    EXPECT_EQ(json::parse(call("GET", location).body), wanted);
    ASSERT_EQ(moves(kBus, "000000030"), 204); // 10 km
    ASSERT_EQ(moves(kBus, "000000010"), 204);
    ASSERT_TRUE(told(2));
    // After a restart the last notice may come once more, but the far place is never told.
    for (const auto& notice : peers.told("/near")) {
        EXPECT_NE(notice.at("nearbyUeInfo")[0].at("location"), in_cell("000000030"));
    }
    EXPECT_EQ(peers.told("/near").back().at("nearbyUeInfo")[0].at("distance"), 0);

    EXPECT_EQ(call("DELETE", location).status, 204);
    EXPECT_EQ(call("GET", location).status, 404);
    EXPECT_EQ(call("DELETE", location).status, 404);
    EXPECT_TRUE(follows(0)) << "nobody wants to know";
}

// TS 29.486 5.6.2.2.2.
TEST_F(VaeServer, SaysWhereAServiceIsOffered) {
    const auto yes = call("GET", std::string(kAreas) + "harbour?service-id=platooning");
    EXPECT_EQ(yes.status, 200);
    EXPECT_EQ(json::parse(yes.body), (json{{"serviceIds", {"platooning"}}}));
    EXPECT_EQ(call("GET", std::string(kAreas) + "harbour?service-id=parking").status, 404);
    EXPECT_EQ(call("GET", std::string(kAreas) + "airport?service-id=platooning").status, 404);
    EXPECT_EQ(call("GET", std::string(kAreas) + "harbour").status, 400);
}

TEST_F(VaeServer, RefusesWhatItShould) {
    EXPECT_EQ(call("POST", kNearby, near("nobody", 100)).status, 403);
    auto without = near("car-1", 100);
    without.erase("range");
    EXPECT_EQ(call("POST", kNearby, without).status, 400);
    const auto good = token;
    token.clear();
    EXPECT_EQ(call("POST", kNearby, near("car-1", 100)).status, 401);
    token = good;
    start_vae({"00000000-0000-4000-8000-00000000abcd"});
    EXPECT_EQ(call("POST", kNearby, near("car-1", 100)).status, 403) << "not one of its consumers";
    EXPECT_EQ(peers.followed(), 0U);
}

} // namespace
