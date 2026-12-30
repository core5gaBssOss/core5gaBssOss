// ADR-0978 and ADR-0997: the VAE server (TS 29.486, TS 23.286 V19.1.0 9) through the real nrf, nef,
// aanf and vae over mTLS with OAuth2. The UDM that says where the vehicles are, the PCF and the
// application that hears of it are scripted (enabler_peers.hpp), and so are the vehicles.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <unistd.h>
#include <vector>

#include "app_keys/phone_listener.hpp"
#include "enabler_peers.hpp"
#include "enabler_sims.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "vae_info.hpp"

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
constexpr const char* kCharging = "/nchf-convergedcharging/v3/chargingdata";
constexpr const char* kMessages = "/vae-message-delivery/v1/subscriptions";
constexpr const char* kGroups = "/vae-dynamic-group/v1/group-configurations";
constexpr const char* kSessions = "/vae-session-Oriented-service/v1/subscriptions";
constexpr const char* kPc5 = "/vae-pc5-prov-req/v1/subscriptions";
constexpr const char* kV2v = "/vae-v2v-config-req/v1/configurations";
constexpr const char* kV2p = "/vae-v2P-app-req/v1/provisionings";
constexpr const char* kNeeds = "/vae-app-req/v1/application-requirements";
constexpr const char* kControl = "/vae-sqci/v1/subscriptions";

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
        nef["pcf_base_url"] = peers.base();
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
                   "&scope=vae-hdmap-dynamic-info%20vae-service-continuity%20vae-message-delivery"
                   "%20vae-dynamic-group%20vae-session-Oriented-service%20vae-v2v-config-req"
                   "%20vae-pc5-prov-req%20vae-v2P-app-req%20vae-app-req%20vae-sqci"
                   "&targetNfType=AF";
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
        cfg["v2x_service_addresses"] = {{"platooning", "192.0.2.7"}};
        cfg["vehicle_link"]["enabled"] = with_vehicles;
        cfg["vehicle_link"]["bind_address"] = "127.0.0.1";
        cfg["vehicle_messages"]["timeout_ms"] = 2000;
        cfg["vehicle_messages"]["report_seconds"] = 3;
        cfg["qos_allocation_seconds"] = 2;
        cfg["charging_facts"]["enabled"] = true;
        cfg["charging_facts"]["chf_base_url"] = peers.base();
        cfg["layer2_groups"] = {{"first", 0xF00001}, {"last", 0xF00002}};
        cfg["service_levels"] = {{"HIGH", "v2x-high"}};
        cfg["pc5_parameters"] = {{"platooning",
                                  {{"plmns", {"99970", "99971"}},
                                   {"layer2_ids", {"F0F0F0"}},
                                   {"radio_parameters", {"c2wtdjJ4"}},
                                   {"authorized_when_not_served", true},
                                   {"valid_hours", 24},
                                   {"area",
                                    {{{"latitude", 24.0}, {"longitude", 54.0}},
                                     {{"latitude", 24.0}, {"longitude", 56.0}},
                                     {{"latitude", 26.0}, {"longitude", 55.0}}}}}}};
        if (charged) {
            cfg["exposure_charging"]["enabled"] = true;
            cfg["exposure_charging"]["chf_base_url"] = peers.base();
            cfg["exposure_charging"]["rating_groups"] = {{"vae-v2v-config-req", 22}};
            cfg["exposure_charging"]["apis"] = {"vae-v2v-config-req"};
            peers.answer(kCharging, {{"invocationSequenceNumber", 1}});
        }
        std::ofstream(vae_config) << cfg.dump(2);
        ::setenv("VAE_CONFIG_FILE", vae_config.c_str(), 1);
        vae_.emplace(VAE_PATH);
        ::unsetenv("VAE_CONFIG_FILE");
        nf_test::wait_tcp_listening(7851);
    }

    http2::ClientResponse call(const std::string& method,
                               const std::string& path,
                               const json& body = {},
                               const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = path.starts_with("https:") ? path : kVae + path;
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
    bool told(std::size_t count, const std::string& path = "/near") {
        return nf_test::wait_until_ready([&] { return peers.told(path).size() >= count; }, 10s);
    }
    json near(const std::string& ue, int range) const {
        return {{"ueId", ue}, {"range", range}, {"notifUri", peers.base() + "/near"}};
    }

    nf_test::Peers peers;
    std::string token;
    bool with_vehicles = false;
    bool charged = false;
    http2::Client client{nf_test::tls_of("hello-nf")};
    const std::string suffix = std::to_string(::getpid()) + ".json";
    const std::string nef_config = std::filesystem::temp_directory_path() / ("vae-nef-" + suffix);
    const std::string vae_config = std::filesystem::temp_directory_path() / ("vae-" + suffix);
    const std::string aanf_config = std::filesystem::temp_directory_path() / ("vae-aanf-" + suffix);
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, aanf_, vae_;
};

// Two vehicles with a SIM. Both have the same address here, so each has its own port.
class VaeVehicles : public VaeServer {
protected:
    struct Got {
        std::string path;
        vae::Element message;
    };
    struct Vehicle {
        nf_test::Sim sim;
        unsigned short port = 0;
        std::vector<Got> got;
        std::optional<app_keys::PhoneListener> listener;
    };

    void SetUp() override {
        VaeServer::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        std::ifstream in(AANF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["udm_base_url"] = peers.base();
        cfg["gpsi_af_fqdns"] = {"vehicles.operator.test"};
        std::ofstream(aanf_config) << cfg.dump(2);
        ::setenv("AANF_CONFIG_FILE", aanf_config.c_str(), 1);
        aanf_.emplace(AANF_PATH);
        ::unsetenv("AANF_CONFIG_FILE");
        ASSERT_TRUE(nf_test::wait_registered("AANF", "naanf-akma"));
        with_vehicles = true;
        start_vae();
        nf_test::wait_tcp_listening(7855);
        turn_on(car, kCar, 7856);
        turn_on(bus, kBus, 7857);
    }
    void turn_on(Vehicle& vehicle, const std::string& gpsi, unsigned short port) {
        vehicle.sim = nf_test::make_sim(gpsi, suffix, "vehicles.operator.test", vae::kVaeInfoType);
        vehicle.port = port;
        vehicle.listener.emplace(
            app_keys::PhoneListener::Config{.name = "vehicle",
                                            .media_type = vae::kVaeInfoType,
                                            .address = "127.0.0.1",
                                            .port = port,
                                            .put = true},
            [&vehicle, gpsi](const std::string&,
                             const std::string& id) -> std::optional<app_keys::PhoneContext> {
                if (id != vehicle.sim.a_kid) {
                    return std::nullopt;
                }
                return app_keys::PhoneContext{.key = vehicle.sim.kaf,
                                              .supi = "",
                                              .gpsi = gpsi,
                                              .until = std::chrono::system_clock::now() + 1h};
            },
            [this, &vehicle](const app_keys::PhoneContext& phone, const std::string& document) {
                const auto message = vae::read_message(document);
                app_keys::PhoneListener::Reply reply;
                if (!message.has_value()) {
                    reply.status = 400;
                    return reply;
                }
                const std::lock_guard lock(mutex);
                vehicle.got.push_back({phone.path, *message});
                const auto& name = message->name;
                if (name == "message-info") {
                    return reply; // the report comes on its own
                }
                const bool session = name.starts_with("session-oriented");
                reply.body = vae::write_message(
                    {.name = name,
                     .children = {vae::leaf(session ? "acknowledgement" : "result",
                                            refuses.contains(name) ? "failure"
                                            : session              ? "yes"
                                                                   : "success")}});
                return reply;
            });
    }
    static vae::Element about(const char* name, const std::string& ue) {
        return {.name = name, .children = {vae::identity("v2x-ue-id", ue)}};
    }
    // What the server answers to a message of a vehicle, or nothing.
    std::optional<vae::Element> say(Vehicle& vehicle, const vae::Element& message) {
        const auto reply = vehicle.sim.client->send(7855, vae::write_message(message));
        status = reply.status;
        return vae::read_message(reply.body);
    }
    std::string enrol(Vehicle& vehicle,
                      const std::string& ue,
                      const std::vector<std::string>& services = {"platooning"}) {
        auto message = about("registration-info", ue);
        message.children.push_back(vae::leaf(
            "reception-uri", "https://127.0.0.1:" + std::to_string(vehicle.port) + "/v1-ae"));
        for (const auto& service : services) {
            message.children.push_back(vae::identity("v2x-service-id", service));
        }
        const auto answer = say(vehicle, message);
        return answer.has_value() ? answer->value("result") : "";
    }
    void enrol_both() {
        ASSERT_EQ(enrol(car, "car-1"), "success");
        ASSERT_EQ(enrol(bus, "bus-7"), "success");
    }
    std::vector<Got> received(Vehicle& vehicle, const std::string& name) {
        const std::lock_guard lock(mutex);
        std::vector<Got> out;
        std::ranges::copy_if(vehicle.got, std::back_inserter(out), [&](const auto& one) {
            return one.message.name == name;
        });
        return out;
    }
    bool comes(Vehicle& vehicle, const std::string& name, std::size_t count = 1) {
        return nf_test::wait_until_ready([&] { return received(vehicle, name).size() >= count; },
                                         10s);
    }
    std::string v2x(const std::string& path) const { return peers.base() + "/v2x/" + path; }
    std::string made(const std::string& root, const json& body) {
        const auto resp = call("POST", root, body);
        EXPECT_EQ(resp.status, 201) << resp.body;
        const auto location = nf_test::location_of(resp);
        EXPECT_TRUE(location.starts_with(std::string(kVae) + root + "/")) << location;
        EXPECT_EQ(json::parse(call("GET", location).body), body);
        return location;
    }

    std::mutex mutex;
    int status = 0;
    std::set<std::string> refuses; // the messages by name
    Vehicle car, bus;              // last: their threads use the others
};

// TS 23.286 9.16.3, 9.16.4 and 9.16.6.
TEST_F(VaeServer, TellsWhichVehiclesAreNear) {
    ASSERT_TRUE(nf_test::register_chf());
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
    // ADR-1004: the CHF heard of the friend who came, went and came back, until nobody looked.
    json facts;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            facts = peers.facts(kCar, "friend-near");
            return !facts.empty() && facts.back().is_null();
        },
        10s));
    const auto count = [&](bool near) { return std::ranges::count(facts, json(near)); };
    EXPECT_GE(count(true), 2) << facts;
    EXPECT_GE(count(false), 1) << facts;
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

TEST(VaeMessages, SayWhatTheApplicationWants) {
    const auto read = [](vae::Element message) {
        return vae::read_message(vae::write_message(std::move(message))).value();
    };
    const auto qos =
        read(vae::messages::qos({{"packetErrorRate", "1E-3"}, {"packetDelayBudget", 20}}));
    EXPECT_EQ(qos.value("reliability"), "99.9");
    EXPECT_EQ(qos.value("delay"), "20000") << "microseconds";
    const auto group = read(
        vae::messages::group({{"groupId", "g"}, {"definition", "d"}, {"leaderId", "l"}}, 0xA1));
    EXPECT_EQ(vae::id_in(group, "prose-layer2-group-id"), "0000A1");
    EXPECT_EQ(vae::id_in(*group.child("dynamic-group-info"), "group-leader-id"), "l");
    EXPECT_FALSE(vae::read_message("<a/>").has_value());
    EXPECT_FALSE(vae::agreed(""));
}

TEST(VaeMessages, AVehicleIsCalledAtAnAddressOnly) {
    const auto at = vae::parse_reception("https://192.0.2.1:7856/v1-ae?x=1");
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->address, "192.0.2.1");
    EXPECT_EQ(at->port, 7856);
    EXPECT_EQ(at->path, "/v1-ae?x=1");
    EXPECT_EQ(vae::parse_reception("https://[2001:db8::1]")->address, "2001:db8::1");
    EXPECT_EQ(vae::parse_reception("https://[2001:db8::1]:7/")->port, 7);
    for (const char* bad : {"http://192.0.2.1/",
                            "https://car.test/",
                            "https://192.0.2.1:0/",
                            "https://192.0.2.1:70000/",
                            "https://192.0.2.1/a b",
                            "https://192.0.2.1/\r\nX: y",
                            "https://user@192.0.2.1/",
                            ""}) {
        EXPECT_FALSE(vae::parse_reception(bad).has_value()) << bad;
    }
}

// TS 24.486 6.2 to 6.4 and 6.6.
TEST_F(VaeVehicles, AVehicleRegistersItselfOnly) {
    const auto found = say(car, about("service-discovery-info", "car-1"));
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->value("result"), "success");
    const auto* map = found->child("service-discovery-data")->child("v2x-service-map");
    ASSERT_NE(map, nullptr);
    EXPECT_EQ(vae::id_in(*map, "v2x-as-address"), "192.0.2.7");

    EXPECT_EQ(enrol(car, "bus-7"), "failure") << "another's";
    EXPECT_EQ(enrol(car, "car-1", {"parking"}), "failure") << "nobody offers it";
    auto elsewhere = about("registration-info", "car-1");
    elsewhere.children.push_back(vae::leaf("reception-uri", "https://127.0.0.2:7856/"));
    elsewhere.children.push_back(vae::identity("v2x-service-id", "platooning"));
    EXPECT_EQ(say(car, elsewhere)->value("result"), "failure") << "messages to another";
    auto place = about("location-tracking-info", "car-1");
    place.children.push_back(vae::identity("geo-id", "harbour"));
    place.children.push_back(vae::leaf("operation", "subscribe"));
    EXPECT_EQ(say(car, place)->value("result"), "failure") << "not registered";

    auto message = about("registration-info", "car-1");
    message.children.push_back(vae::identity("v2x-service-id", "platooning"));
    message.children.push_back(vae::identity("v2x-service-id", "parking"));
    const auto answer = say(car, message);
    EXPECT_EQ(answer->value("result"), "success");
    EXPECT_EQ(vae::ids_in(*answer, "v2x-service-id"), (std::set<std::string>{"platooning"}));
    EXPECT_EQ(say(car, place)->value("result"), "success");

    start_vae(); // it is still registered
    nf_test::wait_tcp_listening(7855);
    auto leaves = about("de-registration-info", "car-1");
    leaves.children.push_back(vae::identity("v2x-service-id", "platooning"));
    EXPECT_EQ(say(car, leaves)->value("result"), "success");
    EXPECT_EQ(say(car, leaves)->value("result"), "failure");
    nf_test::PhoneClient stranger(
        "3GPP-AKMA;" + car.sim.a_kid, std::vector<std::uint8_t>(32, 1), vae::kVaeInfoType);
    EXPECT_EQ(stranger.send(7855, vae::write_message(message)).status, 0) << "a wrong key";
}

// TS 23.286 9.4, TS 24.486 6.5.
TEST_F(VaeVehicles, MessagesGoBothWays) {
    enrol_both();
    const json wanted{
        {"appSerId", "as-1"}, {"serviceId", "platooning"}, {"notifUri", v2x("messages")}};
    const auto subscription = made(kMessages, wanted);
    const auto all = std::string(kMessages) + subscription.substr(subscription.rfind('/')) +
                     "/message-deliveries";
    const auto delivery =
        made(all, {{"ueId", "car-1"}, {"payload", "aGVsbG8="}, {"notifUri", v2x("reports")}});
    ASSERT_TRUE(comes(car, "message-info"));
    const auto got = received(car, "message-info")[0];
    EXPECT_EQ(got.path, "/v1-ae");
    EXPECT_EQ(got.message.value("payload"), "aGVsbG8=");
    EXPECT_EQ(vae::id_in(got.message, "v2x-service-id"), "platooning");
    const auto report_to = got.message.value("message-reception-uri");
    const auto path = report_to.substr(report_to.find('/', 8));
    const auto report = [&](const char* text) {
        return vae::write_message(
            {.name = "reception-report", .children = {vae::leaf("result", text)}});
    };
    // The report of another vehicle does not count.
    EXPECT_EQ(bus.sim.client->post(7855, path, report("failure")).status, 200);
    EXPECT_TRUE(peers.told("/v2x/reports").empty());
    EXPECT_EQ(car.sim.client->post(7855, path, report("success")).status, 200);
    ASSERT_TRUE(told(1, "/v2x/reports"));
    EXPECT_EQ(peers.told("/v2x/reports")[0], "SUCCESS");

    // To a place: only the bus is there, and it never reports.
    auto place = about("location-tracking-info", "bus-7");
    place.children.push_back(vae::identity("geo-id", "harbour"));
    place.children.push_back(vae::leaf("operation", "subscribe"));
    ASSERT_EQ(say(bus, place)->value("result"), "success");
    made(all,
         {{"ueId", "bus-7"},
          {"geoId", "harbour"},
          {"payload", "Yg=="},
          {"notifUri", v2x("reports")}});
    made(all,
         {{"ueId", "car-1"},
          {"geoId", "harbour"},
          {"payload", "Yw=="},
          {"notifUri", v2x("reports")}});
    ASSERT_TRUE(comes(bus, "message-info"));
    ASSERT_TRUE(told(3, "/v2x/reports"));
    EXPECT_EQ(peers.told("/v2x/reports")[1], "FAIL");
    EXPECT_EQ(peers.told("/v2x/reports")[2], "FAIL");
    EXPECT_EQ(received(car, "message-info").size(), 1U);

    // From a vehicle.
    auto message = about("message-info", "car-1");
    message.children.push_back(vae::identity("v2x-service-id", "platooning"));
    message.children.push_back(vae::leaf("payload", "aWNl"));
    message.children.push_back(vae::leaf("message-reception-ind", "true"));
    message.children.push_back(vae::leaf("message-reception-uri", "https://127.0.0.1:7856/report"));
    say(car, message);
    EXPECT_EQ(status, 200);
    ASSERT_TRUE(told(1, "/v2x/messages"));
    EXPECT_EQ(peers.told("/v2x/messages")[0],
              (json{{"resourceUri", subscription},
                    {"ueId", "car-1"},
                    {"serviceId", "platooning"},
                    {"payload", "aWNl"}}));
    ASSERT_TRUE(comes(car, "message-info", 2));
    EXPECT_EQ(received(car, "message-info")[1].path, "/report");
    EXPECT_EQ(received(car, "message-info")[1].message.value("result"), "success");
    message.children[0] = vae::identity("v2x-ue-id", "bus-7");
    say(car, message);
    EXPECT_EQ(status, 403) << "in the name of another";

    // For a place alone, then for everywhere again.
    const auto patch = [&](const json& body) {
        return call("PATCH", subscription, body, "application/merge-patch+json");
    };
    EXPECT_EQ(json::parse(patch({{"geoId", "harbour"}}).body).at("geoId"), "harbour");
    message.children[0] = vae::identity("v2x-ue-id", "car-1");
    say(car, message);
    ASSERT_TRUE(comes(car, "message-info", 3));
    EXPECT_EQ(received(car, "message-info")[2].message.value("result"), "fail") << "nobody hears";
    EXPECT_EQ(call("PATCH", subscription, {{"geoId", "x"}}).status, 415);

    EXPECT_EQ(call("POST", kVae + all, {{"payload", "Yg=="}}).status, 400) << "to nobody";
    EXPECT_EQ(call("DELETE", delivery).status, 204);
    EXPECT_EQ(call("GET", delivery).status, 404);
    EXPECT_EQ(call("DELETE", subscription).status, 204);
    EXPECT_EQ(call("POST", kVae + all, {{"ueId", "car-1"}, {"payload", "Yg=="}}).status, 404);
}

// TS 23.286 9.11, TS 24.486 6.8.1 and 6.8.2.
TEST_F(VaeVehicles, AGroupIsFormedAndAMessageReachesItsMembers) {
    ASSERT_TRUE(nf_test::register_chf());
    enrol_both();
    const json wanted{{"groupId", "convoy"},
                      {"definition", "to the harbour"},
                      {"leaderId", "car-1"},
                      {"notifUri", v2x("groups")}};
    const auto group = made(kGroups, wanted);
    ASSERT_TRUE(comes(car, "layer2-group-id-mapping"));
    EXPECT_EQ(
        vae::id_in(received(car, "layer2-group-id-mapping")[0].message, "prose-layer2-group-id"),
        "F00001");
    EXPECT_EQ(call("POST", kGroups, wanted).status, 403) << "there is one";

    const auto change = [&](const std::string& member, const char* scope) {
        return vae::Element{.name = "id-list-notification",
                            .children = {vae::identity("dynamic-group-id", "convoy"),
                                         {.name = "group-member-id",
                                          .children = {vae::identity("v2x-ue-id", member),
                                                       vae::leaf("group-scope", scope)}}}};
    };
    say(bus, change("car-1", "left"));
    EXPECT_EQ(status, 403) << "not the leader";
    say(car, change("bus-7", "joined"));
    EXPECT_EQ(status, 200);
    ASSERT_TRUE(told(1, "/v2x/groups"));
    EXPECT_EQ(peers.told("/v2x/groups")[0],
              (json{{"resourceUri", group}, {"joinedUeIds", {"bus-7"}}}));

    const auto subscription =
        made(kMessages,
             {{"appSerId", "as-1"}, {"serviceId", "platooning"}, {"notifUri", v2x("messages")}});
    made(std::string(kMessages) + subscription.substr(subscription.rfind('/')) +
             "/message-deliveries",
         {{"groupId", "convoy"}, {"payload", "Yg=="}, {"receptionRepReq", false}});
    EXPECT_TRUE(comes(car, "message-info"));
    ASSERT_TRUE(comes(bus, "message-info"));
    EXPECT_EQ(vae::id_in(received(bus, "message-info")[0].message, "v2x-group-id"), "convoy");
    EXPECT_EQ(received(bus, "message-info")[0].message.child("message-reception-ind"), nullptr);

    say(bus, change("bus-7", "left"));
    ASSERT_TRUE(told(2, "/v2x/groups"));
    EXPECT_EQ(peers.told("/v2x/groups")[1].at("leftUeIds"), json::array({"bus-7"}));
    EXPECT_EQ(call("DELETE", group).status, 204);
    say(car, change("bus-7", "joined"));
    EXPECT_EQ(status, 404);
    // ADR-1004: the CHF knows how many they are, until there is no group any more.
    ASSERT_TRUE(told(3, "/chf-admin/v1/facts/convoy/vehicles"));
    const auto sizes = peers.facts("convoy", "vehicles");
    EXPECT_EQ(sizes[0].get<int>(), sizes[1].get<int>() + 1);
    EXPECT_TRUE(sizes[2].is_null());
}

// TS 23.286 9.19, TS 24.486 6.13.2.4 to 6.13.2.6.
TEST_F(VaeVehicles, ASessionStartsChangesAndEnds) {
    ASSERT_TRUE(nf_test::register_chf());
    enrol_both();
    json wanted{{"ueId", "car-1"},
                {"serviceId", "platooning"},
                {"appSerId", "as-1"},
                {"notifUri", v2x("sessions")}};
    const auto session = made(kSessions, wanted);
    const auto id = session.substr(session.rfind('/') + 1);
    ASSERT_TRUE(told(1, "/v2x/sessions"));
    EXPECT_EQ(peers.told("/v2x/sessions")[0],
              (json{{"resourceUri", session}, {"action", "ESTABLISHMENT"}, {"result", "SUCCESS"}}));
    ASSERT_TRUE(comes(car, "session-oriented-service-info"));
    EXPECT_EQ(received(car, "session-oriented-service-info")[0].message.value("session-id"), id);

    wanted["appQosReq"] = {{"pqi", 86}, {"packetDelayBudget", 5}};
    EXPECT_EQ(call("PUT", session, wanted).status, 200);
    ASSERT_TRUE(told(2, "/v2x/sessions"));
    EXPECT_EQ(peers.told("/v2x/sessions")[1].at("action"), "UPDATE");
    const auto change = received(car, "session-oriented-change-info")[0].message;
    EXPECT_EQ(change.child("V2X-application-QoS-requirements")->value("delay"), "5000");
    wanted["ueId"] = "bus-7";
    EXPECT_EQ(call("PUT", session, wanted).status, 403) << "another vehicle";

    refuses = {"session-oriented-termination-info"};
    EXPECT_EQ(call("DELETE", session).status, 503);
    EXPECT_EQ(call("GET", session).status, 200) << "it goes on";
    refuses.clear();
    // ADR-1014: a person steers as long as one of the vehicle's sessions stands.
    const auto steered = [&] { return peers.facts(kCar, "person-steers"); };
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return !steered().empty(); }, 5s));
    wanted["ueId"] = "car-1";
    const auto second = made(kSessions, wanted);
    ASSERT_TRUE(told(3, "/v2x/sessions"));
    EXPECT_EQ(call("DELETE", second).status, 204);
    EXPECT_EQ(steered(), json::array({true})) << "the first one stands";
    EXPECT_EQ(call("DELETE", session).status, 204);
    EXPECT_EQ(call("GET", session).status, 404);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return steered().size() == 2; }, 5s));
    EXPECT_EQ(steered(), json::array({true, false}));

    refuses = {"session-oriented-service-info"};
    wanted.erase("appQosReq");
    const auto refused = made(kSessions, wanted);
    ASSERT_TRUE(told(4, "/v2x/sessions"));
    EXPECT_EQ(peers.told("/v2x/sessions")[3].at("result"), "FAIL");
    EXPECT_EQ(call("DELETE", refused).status, 204);
    EXPECT_EQ(steered().size(), 2u) << "one that the vehicle refused does not count";
}

// TS 23.286 9.13 to 9.15, TS 24.486 6.10, 6.12 and 6.16.1.
TEST_F(VaeVehicles, HowVehiclesSpeakToEachOther) {
    enrol_both();
    json wanted{{"serviceId", "platooning"},
                {"notifUri", v2x("pc5")},
                {"plmnList", {{{"mcc", "999"}, {"mnc", "71"}}, {{"mcc", "001"}, {"mnc", "01"}}}}};
    const auto pc5 = made(kPc5, wanted);
    ASSERT_TRUE(told(1, "/v2x/pc5"));
    EXPECT_EQ(peers.told("/v2x/pc5")[0], (json{{"resourceUri", pc5}, {"result", "SUCCESS"}}));
    for (auto* vehicle : {&car, &bus}) {
        const auto set = received(*vehicle, "set-pc5-parameters-info");
        ASSERT_EQ(set.size(), 1U);
        const auto* data = set[0].message.child("pc5-parameters-configuration-data");
        ASSERT_NE(data, nullptr);
        EXPECT_EQ(vae::ids_in(*data->child("plmn-list"), "plmn-id"),
                  (std::set<std::string>{"99971"}));
        EXPECT_EQ(vae::id_in(*data->child("v2x-service-ids-list"), "layer2-id"), "F0F0F0");
    }
    refuses = {"PC5-provisioning-status-info"};
    EXPECT_EQ(call("PUT", pc5, wanted).status, 200);
    ASSERT_TRUE(told(2, "/v2x/pc5"));
    EXPECT_EQ(peers.told("/v2x/pc5")[1].at("result"), "FAIL");
    EXPECT_EQ(received(car, "set-pc5-parameters-info").size(), 1U);
    refuses.clear();
    wanted["plmnList"] = {{{"mcc", "001"}, {"mnc", "01"}}};
    EXPECT_EQ(call("POST", kPc5, wanted).status, 403) << "no parameters for this network";
    wanted["serviceId"] = "parking";
    EXPECT_EQ(call("POST", kPc5, wanted).status, 403);
    EXPECT_EQ(call("DELETE", pc5).status, 204);

    constexpr const char* kCast = "v2x-groupcast-broadcast-configuration-info";
    const auto v2v = made(
        kV2v, {{"serviceId", "platooning"}, {"canUeIds", {"bus-7"}}, {"appQosReq", {{"pqi", 86}}}});
    ASSERT_TRUE(comes(car, kCast));
    const auto cast = received(car, kCast)[0].message;
    EXPECT_EQ(vae::id_in(*cast.child("relay-V2X-ue-id-list"), "v2x-ue-id"), "bus-7");
    EXPECT_FALSE(cast.value("PC5-provisioning-policies").empty());
    EXPECT_EQ(call("DELETE", v2v).status, 204);
    ASSERT_TRUE(comes(car, kCast, 2));
    EXPECT_EQ(received(car, kCast)[1].message.child("PC5-provisioning-policies"), nullptr);
    EXPECT_EQ(call("POST", kV2v, json::object()).status, 400);

    const json window{{"startTime", "2026-12-31T08:00:00Z"}, {"stopTime", "2026-12-31T08:00:01Z"}};
    json schedule{{"requestorId", "as-1"},
                  {"serviceId", "platooning"},
                  {"v2pQosReqs", {{"pqi", 86}}},
                  {"trafficPattern", {{"timeWindows", {window}}}}};
    const auto v2p = made(kV2p, schedule);
    ASSERT_TRUE(comes(bus, "V2P-schedule-config-req"));
    const auto asked = received(bus, "V2P-schedule-config-req")[0].message;
    const auto* pattern = asked.child("traffic-communication-pattern");
    ASSERT_NE(pattern, nullptr);
    EXPECT_EQ(pattern->value("tx-schedule"), "2026-12-31T08:00:00Z");
    const auto patched =
        call("PATCH", v2p, {{"v2pQosReqs", {{"pqi", 87}}}}, "application/merge-patch+json");
    EXPECT_EQ(patched.status, 200);
    EXPECT_EQ(json::parse(patched.body).at("v2pQosReqs").at("pqi"), 87);
    EXPECT_TRUE(comes(bus, "V2P-schedule-config-req", 2));
    schedule["groupId"] = "convoy";
    EXPECT_NE(call("POST", kV2p, schedule).status, 201) << "a service or a group";
    EXPECT_EQ(call("DELETE", v2p).status, 204);
}

// TS 23.286 9.12 and 9.20. The QoS of the network comes through the NEF.
TEST_F(VaeVehicles, TheNetworkGivesQosAndSaysWhenItCannot) {
    ASSERT_TRUE(nf_test::register_chf());
    enrol_both();
    const auto control =
        made(kControl, {{"subscTarget", {{"ueId", "car-1"}}}, {"notifUri", v2x("control")}});
    const json wanted{{"ueId", "car-1"},
                      {"serviceId", "platooning"},
                      {"appRequirement", {{"serviceLevel", "HIGH"}}},
                      {"notifUri", v2x("requirements")}};
    const auto need = made(kNeeds, wanted);
    constexpr const char* kPcf = "/npcf-policyauthorization/v1/app-sessions";
    ASSERT_TRUE(told(1, kPcf));
    const auto asked = peers.told(kPcf)[0].at("ascReqData");
    EXPECT_EQ(asked.at("ueIpv4"), "127.0.0.1");
    EXPECT_EQ(asked.at("medComponents").at("1").at("qosReference"), "v2x-high");
    const auto says = [&](const json& body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = asked.at("notifUri").get<std::string>() + "/notify";
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    };
    EXPECT_EQ(says({{"evSubsUri", "https://pcf.test/1"},
                    {"evNotifs", {{{"event", "SUCCESSFUL_RESOURCES_ALLOCATION"}}}}}),
              204);
    ASSERT_TRUE(told(1, "/v2x/requirements"));
    EXPECT_EQ(peers.told("/v2x/requirements")[0],
              (json{{"resourceUri", need}, {"result", "SUCCESSFUL"}}));

    // The application does not agree at first, so nothing has changed.
    const json worse{{"evSubsUri", "https://pcf.test/1"},
                     {"evNotifs", {{{"event", "QOS_NOTIF"}}}},
                     {"qncReports", {{{"notifType", "NOT_GUARANTEED"}}}}};
    peers.answer("/v2x/control/req-qos-adapt", {{"result", "NEGATIVE"}});
    EXPECT_EQ(says(worse), 204);
    ASSERT_TRUE(told(1, "/v2x/control/req-qos-adapt"));
    const auto id = control.substr(control.rfind('/') + 1);
    EXPECT_EQ(peers.told("/v2x/control/req-qos-adapt")[0],
              (json{{"subscriptionId", id},
                    {"adaptReports",
                     {{{"ueIdsList", {"car-1"}},
                       {"serviceId", "platooning"},
                       {"qosChangeInfo", {{"loa", "2_PARTIAL_AUTOMATION"}}}}}}}));
    peers.answer("/v2x/control/req-qos-adapt", {{"result", "POSITIVE"}});
    EXPECT_EQ(says(worse), 204);
    ASSERT_TRUE(told(1, "/v2x/control/qos-change"));
    EXPECT_EQ(peers.told("/v2x/control/req-qos-adapt").size(), 2U);
    EXPECT_EQ(peers.told("/v2x/control/qos-change").size(), 1U);

    // One target of the three instead of another.
    const auto patched = call("PATCH",
                              control,
                              {{"subscTarget", {{"serviceId", "platooning"}}}},
                              "application/merge-patch+json");
    EXPECT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body).at("subscTarget"), (json{{"serviceId", "platooning"}}));

    // ADR-1004: the CHF hears it once, also when the network says it twice.
    const auto missed = "/chf-admin/v1/facts/" + std::string(kCar) + "/quality-missed";
    ASSERT_TRUE(told(1, missed));
    EXPECT_EQ(says({{"evSubsUri", "https://pcf.test/1"},
                    {"evNotifs", {{{"event", "QOS_NOTIF"}}}},
                    {"qncReports", {{{"notifType", "GUARANTEED"}}}}}),
              204);
    ASSERT_TRUE(told(2, missed));

    EXPECT_EQ(call("DELETE", need).status, 204);
    ASSERT_TRUE(told(1, "/deleted"));
    ASSERT_TRUE(told(3, missed));
    EXPECT_EQ(peers.facts(kCar, "quality-missed"), json::array({true, false, nullptr}));
    EXPECT_TRUE(peers.told(missed)[0].contains("since"));
    EXPECT_EQ(peers.told("/deleted")[0], "1");

    // The PCF refuses: the NEF says so, and it is a failure at once.
    peers.answer(kPcf, {{"status", 403}});
    made(kNeeds, wanted);
    ASSERT_TRUE(told(2, "/v2x/requirements"));
    EXPECT_EQ(peers.told("/v2x/requirements")[1].at("result"), "FAILURE");
    peers.answer(kPcf, nullptr);

    // Nobody says anything: it is there. A vehicle that is not registered has no address.
    made(kNeeds, wanted);
    ASSERT_TRUE(told(3, "/v2x/requirements"));
    EXPECT_EQ(peers.told("/v2x/requirements")[2].at("result"), "SUCCESSFUL");
    auto leaves = about("de-registration-info", "car-1");
    leaves.children.push_back(vae::identity("v2x-service-id", "platooning"));
    ASSERT_EQ(say(car, leaves)->value("result"), "success");
    made(kNeeds, wanted);
    ASSERT_TRUE(told(4, "/v2x/requirements"));
    EXPECT_EQ(peers.told("/v2x/requirements")[3].at("result"), "FAILURE");
    auto low = wanted;
    low["appRequirement"]["serviceLevel"] = "LOW";
    EXPECT_EQ(call("POST", kNeeds, low).status, 400) << "no QoS for it";
}

// TS 32.254 5.4.2.6: the caller pays.
TEST_F(VaeServer, EachRequestIsCharged) {
    charged = true;
    ASSERT_TRUE(nf_test::register_chf());
    start_vae();
    ASSERT_EQ(call("POST", kV2v, {{"serviceId", "platooning"}}).status, 201);
    EXPECT_EQ(call("GET", std::string(kAreas) + "harbour?service-id=platooning").status, 200);
    ASSERT_TRUE(told(1, kCharging));
    const auto event = peers.told(kCharging)[0];
    EXPECT_EQ(event.at("nEFChargingInformation").at("aPIName"), "vae-v2v-config-req");
    EXPECT_EQ(event.at("multipleUnitUsage")[0].at("ratingGroup"), 22);
    EXPECT_EQ(peers.told(kCharging).size(), 1U) << "the other API is free here";
}

} // namespace
