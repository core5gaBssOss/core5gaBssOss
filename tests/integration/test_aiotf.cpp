// ADR-0980, ADR-0981: inventories of and commands to Ambient IoT devices, TS 23.369 6.2.2 to 6.2.5.
// nrf, udr, adm, amf and aiotf are real, over mTLS with OAuth2 and N2 over SCTP; the gNB, its
// readers and the devices are simulated (aiot_tags.hpp).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aiot_tags.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::Tag;
using nlohmann::json;
namespace http2 = sbi_core::http2;
namespace n2 = ngap::aiot;

constexpr const char* kAiotf = "https://127.0.0.1:7853/naiotf-aiot/v1";
constexpr const char* kTransfer = "https://127.0.0.1:7778/namf-aiot/v1/transfer";
constexpr const char* kNef = "https://127.0.0.1:7790/3gpp-aiot/v1";
constexpr const char* kIds[] = {"iJmfcAAAAAE=", "iJmfcAAAAAI=", "iJmfcAAAAAM="};
constexpr std::uint32_t kGnb = 0x100; // as in config/aiotf.json

aiot::Bytes octets(const std::string& base64) {
    return aka_crypto::eap::base64_decode(base64).value();
}
std::string base64(const aiot::Bytes& in) {
    return aka_crypto::eap::base64_encode(in);
}
json area(const char* code) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"aiotAreaCode", code}};
}
std::string written(const std::string& name, const json& content) {
    const auto path =
        std::filesystem::temp_directory_path() / (name + std::to_string(::getpid()) + ".json");
    std::ofstream(path) << content.dump();
    return path;
}
json config(const std::string& nf) {
    std::ifstream in(std::string(CONFIG_DIR) + "/" + nf + ".json");
    return json::parse(in);
}

// The application, or an AIOTF for the AMF: keeps what it is told.
class Listener {
public:
    Listener()
        : server_(ioc_,
                  "127.0.0.1",
                  0,
                  {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                   .ca_path = CERTS_DIR "/ca/ca.crt",
                   .verify = {}}) {
        server_.add_route("POST", "/told", [this](const http2::Request& req) {
            const auto type = req.headers.find("content-type")->second;
            {
                const std::lock_guard lock(mutex_);
                if (sbi_core::multipart::is_multipart_related(type)) {
                    const auto parts = sbi_core::multipart::parse(type, req.body).value();
                    auto told = json::parse(parts.at(0).body);
                    told["n2"] =
                        std::vector<std::uint8_t>(parts.at(1).body.begin(), parts.at(1).body.end());
                    told_.push_back(told);
                } else {
                    told_.push_back(json::parse(req.body));
                }
            }
            changed_.notify_all();
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Listener() {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    std::string uri() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port()) + "/told";
    }
    std::vector<json> wait_for(const std::function<bool(const std::vector<json>&)>& enough) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, std::chrono::seconds(15), [&] { return enough(told_); });
        return told_;
    }
    // All of one operation, up to its last report.
    std::vector<json> of(const std::string& id, const char* name = "transId") {
        std::vector<json> out;
        wait_for([&](const auto& all) {
            out.clear();
            for (const auto& told : all) {
                if (told.value(name, "") == id) {
                    out.push_back(told);
                }
            }
            return !out.empty() && out.back().value("lastRepInd", false);
        });
        return out;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<json> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::thread thread_;
};

class Aiotf : public ::testing::Test {
protected:
    void SetUp() override {
        auto adm = config("adm");
        json keys;
        for (int i = 0; i < 3; ++i) {
            keys[kIds[i]] = aka_crypto::to_hex(key(i));
        }
        adm["device_keys_file"] = written("aiotf-keys-", keys);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        udr_.emplace(UDR_PATH);
        spawn(adm_, ADM_PATH, "ADM", adm);
        amf_.emplace(AMF_PATH);
        start_aiotf();
        ASSERT_TRUE(nf_test::wait_registered("UDR", "nudr-dr"));
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-aiot"));
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(gnb_.start({Tag{.id = octets(kIds[0]), .root_key = key(0)},
                                Tag{.id = octets(kIds[1]), .root_key = key(1)},
                                Tag{.id = octets(kIds[2]), .root_key = key(2), .reader = 2}}));
    }
    void TearDown() override {
        nef_.reset();
        aiotf_.reset();
        amf_.reset(); // the gNB's thread ends with its association
        gnb_.stop();
    }
    static aiot::Bytes key(int i) { return aiot::Bytes(16, static_cast<std::uint8_t>(0x40 + i)); }
    static void spawn(std::optional<nf_test::SpawnedProcess>& nf,
                      const char* path,
                      const std::string& name,
                      const json& cfg) {
        const auto variable = name + "_CONFIG_FILE";
        ::setenv(variable.c_str(), written("aiotf-" + name + "-", cfg).c_str(), 1);
        nf.emplace(path);
        ::unsetenv(variable.c_str());
    }
    void start_aiotf(int time_limit = 60) {
        auto cfg = config("aiotf");
        cfg["session_timeout_seconds"] = time_limit;
        const char* const valkey = std::getenv("AIOTF_REDIS_URL");
        cfg["redis_url"] = valkey != nullptr ? valkey : "";
        cfg["state_name"] = state_name_;
        cfg["ng_ran_nodes"][0]["readers"].push_back({{"index", 2}, {"areas", {area("000003")}}});
        aiotf_.reset();
        spawn(aiotf_, AIOTF_PATH, "AIOTF", cfg);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7853));
        ASSERT_TRUE(nf_test::wait_registered("AIOTF", "naiotf-aiot"));
    }

    http2::ClientResponse post(const std::string& url, const json& body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client_.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    json request(const json& members) {
        json out{{"afId", "af-app-1"}, {"notifUri", application_.uri()}};
        out.update(members);
        return out;
    }
    // What the application is told of the operation that is asked for.
    std::vector<json> done(const std::string& operation, const json& members) {
        // The first request may come before the AIOTF's own tokens can be had.
        http2::ClientResponse resp;
        nf_test::wait_until_ready(
            [&] {
                resp = post(std::string(kAiotf) + operation, request(members));
                return resp.status == 200;
            },
            std::chrono::seconds(10));
        EXPECT_EQ(resp.status, 200) << resp.body;
        return resp.status == 200
                   ? application_.of(json::parse(resp.body).at("transId").get<std::string>())
                   : std::vector<json>{};
    }
    // The devices of all these reports, by their identifiers.
    static json devices(const std::vector<json>& reports) {
        json out = json::object();
        for (const auto& report : reports) {
            for (auto device : report.value("devicesRepData", json::array())) {
                const auto id = device.at("deviceId").get<std::string>();
                EXPECT_FALSE(out.contains(id)) << id << " is told of twice";
                device.erase("deviceId");
                out[id] = device;
            }
        }
        return out;
    }
    std::string cause(const http2::ClientResponse& resp) {
        return std::to_string(resp.status) + " " +
               json::parse(resp.body, nullptr, false).value("cause", "");
    }

    const std::string state_name_ =
        "aiotf-test-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    nf_test::TagReader gnb_{kGnb};
    Listener application_;
    http2::Client client_{{.cert_path = CERTS_DIR "/af/cert.pem",
                           .key_path = CERTS_DIR "/af/key.pem",
                           .ca_path = CERTS_DIR "/ca/ca.crt",
                           .verify = {}}};
    std::optional<nf_test::SpawnedProcess> nrf_, udr_, adm_, amf_, aiotf_, nef_;
};

const json kEverywhere{
    {"targetArea", {{"areaIds", json::array({area("000001"), area("000002"), area("000003")})}}}};

// TS 23.369 6.2.2, TS 33.369 5.2.2.
TEST_F(Aiotf, FindsTheDevicesOfAnArea) {
    auto asked = kEverywhere;
    asked["devLocReqInd"] = true;
    asked["numDevices"] = 3;
    asked["timeInterval"] = 2;
    const auto all = done("/request-inv", asked);
    ASSERT_FALSE(all.empty());
    const json here{{"deviceLocInfo", {{"customLocInfo", "Warehouse 1, gate 1"}}}};
    EXPECT_EQ(devices(all), (json{{kIds[0], here}, {kIds[1], here}, {kIds[2], json::object()}}));
    EXPECT_EQ(all.back().at("lastRepInd"), true);
    EXPECT_FALSE(all.back().contains("failCause"));

    // What the gNB was asked (TS 38.413 9.3.6.1), and that its session has ended.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return gnb_.count(n2::Kind::SessionReleaseCommand) == 1; }, std::chrono::seconds(5)));
    const auto taken = gnb_.taken();
    const auto inventory = std::get<n2::InventoryRequest>(
        n2::read_transfer(taken.at(0).kind, taken.at(0).transfer).value());
    EXPECT_EQ(inventory.whom.whom, n2::Identification::kAll);
    EXPECT_EQ(inventory.readers.size(), 2U);
    EXPECT_EQ(inventory.areas, (std::vector<n2::Area>{{{"999", "70"}, 1}}));
    EXPECT_EQ(inventory.devices, 3);
    EXPECT_EQ(inventory.tenth_seconds, 20);
    EXPECT_FALSE(inventory.command_follows);

    // At one reader; with a filter; one that is named, two of which one is not there.
    EXPECT_EQ(devices(done("/request-inv", {{"targetArea", {{"areaIds", {area("000003")}}}}})),
              (json{{kIds[2], json::object()}}));
    const auto filter = base64({0x13, 0x33, 0x3e, 0xe0}); // PLMN 999-70
    EXPECT_EQ(
        devices(done("/request-inv", {{"targetDevices", {{"filteringInfo", filter}}}})).size(), 3U);
    gnb_.tags[1].disabled = true;
    const auto two = done("/request-inv", {{"targetDevices", {{"devices", {kIds[0], kIds[1]}}}}});
    EXPECT_EQ(devices(two), (json{{kIds[0], json::object()}}));

    const auto none = done("/request-inv", {{"targetDevices", {{"devices", {kIds[1]}}}}});
    ASSERT_EQ(none.size(), 1U);
    EXPECT_EQ(none[0].at("failCause"), "NO_SUCC_INV_RESP");
    EXPECT_FALSE(none[0].contains("devicesRepData"));
}

// A counterfeit has the identifier of a device, but not its key.
TEST_F(Aiotf, ACounterfeitIsNotADevice) {
    gnb_.tags[0].root_key.back() ^= 1;
    EXPECT_EQ(devices(done("/request-inv", kEverywhere)),
              (json{{kIds[1], json::object()}, {kIds[2], json::object()}}));
    gnb_.tags[0].names_itself = true;
    const auto named = done("/request-inv", {{"targetDevices", {{"devices", {kIds[0]}}}}});
    ASSERT_EQ(named.size(), 1U);
    EXPECT_EQ(named[0].at("failCause"), "AUTH_FAILURE");
    // It is sent no command.
    gnb_.hears_twice = true; // and what two readers hear is one device
    gnb_.tags[1].names_itself = true;
    auto read = kEverywhere;
    read.update({{"commandType", "READ"}, {"offset", 0}, {"length", 4}});
    EXPECT_EQ(devices(done("/request-cmd", read)).size(), 2U);
    EXPECT_EQ(gnb_.count(n2::Kind::CommandRequest), 2U);
}

// TS 23.369 6.2.3, TS 33.369 5.3.2.
TEST_F(Aiotf, ReadsWritesAndDisables) {
    const json one{{"targetDevices", {{"devices", {kIds[0]}}}}};
    const auto with = [](json target, const json& more) {
        target.update(more);
        return target;
    };
    const auto data = base64({1, 2, 3, 4});
    const json write{{"commandType", "WRITE"}, {"offset", 6}, {"length", 4}, {"data", data}};
    const auto written = done("/request-cmd", with(one, write));
    EXPECT_EQ(devices(written), (json{{kIds[0], json::object()}}));
    EXPECT_EQ(written.back().at("lastRepInd"), true);
    const json read{{"commandType", "READ"}, {"offset", 6}, {"length", 4}};
    EXPECT_EQ(devices(done("/request-cmd", with(one, read))),
              (json{{kIds[0], {{"readCmdRep", data}}}}));

    // The gNB sees neither the data nor the key.
    for (const auto& message : gnb_.taken()) {
        if (message.kind == n2::Kind::CommandRequest) {
            const auto command = std::get<n2::CommandRequest>(
                n2::read_transfer(message.kind, message.transfer).value());
            const aiot::Bytes plain{1, 2, 3, 4};
            EXPECT_TRUE(std::ranges::search(command.nas, plain).empty());
        }
    }

    // What the devices refuse, or do not answer.
    gnb_.tags[1].low_energy = true;
    gnb_.tags[2].silent = true;
    start_aiotf(2);
    const auto some = done("/request-cmd", with(kEverywhere, write));
    EXPECT_EQ(devices(some),
              (json{{kIds[0], json::object()},
                    {kIds[1], {{"failCause", "LOW_ENERGY"}}},
                    {kIds[2], {{"failCause", "ERROR_UNSPECIFIED"}}}}));
    EXPECT_GE(some.size(), 2U) << "the first two did not wait for the third";
    EXPECT_FALSE(some.back().contains("failCause"));
    EXPECT_EQ(devices(done("/request-cmd",
                           with(one, {{"commandType", "READ"}, {"offset", 60000}, {"length", 4}}))),
              (json{{kIds[0], {{"failCause", "COMMAND_TYPE_SPECIFIC_PARAMETERS_INVALID"}}}}));

    EXPECT_EQ(devices(done("/request-cmd", with(one, {{"commandType", "PERMANENT_DISABLE"}}))),
              (json{{kIds[0], json::object()}}));
    EXPECT_EQ(done("/request-inv", one).back().at("failCause"), "NO_SUCC_INV_RESP");
}

// TS 23.369 5.6, TS 29.569 5.2.2.2.2 and 5.2.2.3.2 step 2b.
TEST_F(Aiotf, AnApplicationGetsWhatItMayHave) {
    ASSERT_FALSE(done("/request-inv", kEverywhere).empty()); // all NFs are there
    const std::string inventory = std::string(kAiotf) + "/request-inv";
    const std::string command = std::string(kAiotf) + "/request-cmd";
    const auto as = [&](const char* af, const json& members) {
        auto out = request(members);
        out["afId"] = af;
        return out;
    };
    const json one{{"targetDevices", {{"devices", {kIds[0]}}}}};
    EXPECT_EQ(cause(post(inventory, as("nobody", one))), "403 AF_NOT_AUTHORIZED");
    EXPECT_EQ(cause(post(inventory, as("warehouse-app", kEverywhere))), "403 AF_NOT_AUTHORIZED");
    auto disable = one;
    disable["commandType"] = "PERMANENT_DISABLE";
    EXPECT_EQ(cause(post(command, as("warehouse-app", disable))), "403 AF_NOT_AUTHORIZED");
    EXPECT_EQ(
        cause(post(inventory, as("warehouse-app", {{"targetDevices", {{"devices", {kIds[2]}}}}}))),
        "403 AIOT_TARGETS_ERROR");
    // All that are there, at the gate that it may use; the third is not shown even there.
    gnb_.tags[2].reader = 1;
    const auto filter = base64({0x13, 0x33, 0x3e, 0xe0});
    EXPECT_EQ(
        devices(done("/request-inv",
                     {{"afId", "warehouse-app"}, {"targetDevices", {{"filteringInfo", filter}}}})),
        (json{{kIds[0], json::object()}, {kIds[1], json::object()}}));

    // What cannot be done for anybody.
    EXPECT_EQ(cause(post(inventory, request(json::object()))), "400 MANDATORY_IE_MISSING");
    EXPECT_EQ(cause(post(inventory, request({{"targetArea", {{"areaIds", {area("0000ff")}}}}}))),
              "500 UNSPECIFIED_FAILURE");
    EXPECT_EQ(cause(post(inventory, request({{"targetDevices", {{"devices", {"AAAA"}}}}}))),
              "403 AIOT_TARGETS_ERROR");
    auto soon = one;
    soon["timeInterval"] = 0;
    EXPECT_EQ(cause(post(inventory, request(soon))), "403 INVALID_AGGR_TIME_INVERTAVAL");
    auto read = one;
    read.update({{"commandType", "READ"}, {"offset", 0}, {"length", 85}});
    EXPECT_EQ(cause(post(command, request(read))), "403 APP_DATA_TOO_LONG");
    read.erase("length");
    EXPECT_EQ(cause(post(command, request(read))), "400 MANDATORY_IE_MISSING");
}

// TS 23.369 6.2.5, and nodes that do not do what they should.
TEST_F(Aiotf, SessionsEnd) {
    gnb_.refuses = true;
    const auto refused = done("/request-inv", kEverywhere);
    ASSERT_EQ(refused.size(), 1U);
    EXPECT_EQ(refused[0].at("failCause"), "NO_SUCC_INV_RESP");
    EXPECT_EQ(gnb_.count(n2::Kind::SessionReleaseCommand), 0U);

    // The gNB does not say that it is ready: time ends it, and it is told so.
    gnb_.refuses = false;
    gnb_.completes = false;
    start_aiotf(2);
    const auto late = done("/request-inv", kEverywhere);
    EXPECT_EQ(devices(late).size(), 3U);
    EXPECT_EQ(late.size(), 2U) << "the devices at once, the end later";
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return gnb_.count(n2::Kind::SessionReleaseCommand) == 1; }, std::chrono::seconds(5)));

    // The gNB ends it.
    start_aiotf(60);
    const auto before = gnb_.taken().size();
    std::thread ends([&] {
        nf_test::wait_until_ready([&] { return gnb_.taken().size() > before; },
                                  std::chrono::seconds(10));
        const auto session = gnb_.taken().at(before);
        const n2::Because because{session.correlation, std::nullopt, {n2::Cause::kRadioNetwork, 0}};
        gnb_.send({n2::Kind::SessionReleaseRequest,
                   session.aiotf,
                   session.correlation,
                   {},
                   {},
                   n2::encode_transfer(n2::Kind::SessionReleaseRequest, because)});
    });
    EXPECT_EQ(devices(done("/request-inv", kEverywhere)).size(), 3U);
    ends.join();
}

// ADR-0999: the AIOTF ends while devices still have their command. The next start takes their
// answers and tells the application, as if nothing had been.
TEST_F(Aiotf, ARestartEndsNoOperation) {
    if (std::getenv("AIOTF_REDIS_URL") == nullptr) {
        GTEST_SKIP() << "AIOTF_REDIS_URL is not set";
    }
    ASSERT_EQ(devices(done("/request-inv", kEverywhere)).size(), 3U); // all NFs are there
    gnb_.holds = true;
    auto read = kEverywhere;
    read.update({{"commandType", "READ"}, {"offset", 0}, {"length", 4}});
    const auto resp = post(std::string(kAiotf) + "/request-cmd", request(read));
    ASSERT_EQ(resp.status, 200) << resp.body;
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return gnb_.count(n2::Kind::CommandRequest) == 3; },
                                          std::chrono::seconds(5)));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    ASSERT_NO_FATAL_FAILURE(start_aiotf());
    gnb_.let_go();
    const auto told = application_.of(json::parse(resp.body).at("transId").get<std::string>());
    const json read_it{{"readCmdRep", base64({0, 0, 0, 0})}};
    EXPECT_EQ(devices(told), (json{{kIds[0], read_it}, {kIds[1], read_it}, {kIds[2], read_it}}));
    ASSERT_FALSE(told.empty());
    EXPECT_EQ(told.back().at("lastRepInd"), true);

    // Also one that nobody answers ends in time, after a restart.
    gnb_.completes = false;
    ASSERT_NO_FATAL_FAILURE(start_aiotf(3));
    const auto slow = post(std::string(kAiotf) + "/request-inv", request(kEverywhere));
    ASSERT_EQ(slow.status, 200) << slow.body;
    std::this_thread::sleep_for(std::chrono::seconds(1));
    ASSERT_NO_FATAL_FAILURE(start_aiotf(3));
    const auto ended = application_.of(json::parse(slow.body).at("transId").get<std::string>());
    EXPECT_EQ(devices(ended).size(), 3U);
}

// TS 29.522 4.4.49: an application outside the operator's network, through the NEF. The second
// AIOTF of the NEF's configuration is not there.
TEST_F(Aiotf, AnApplicationAsksTheNef) {
    auto cfg = config("nef");
    cfg["application_functions"] = {{nf_test::kTestAfInstanceId, {"af-app-1", "warehouse-app"}}};
    cfg["ambient_iot"]["external_areas"]["both"] = {area("000001"), area("0000aa")};
    cfg["ambient_iot"]["external_areas"]["nowhere"] = {area("0000aa")};
    cfg["ambient_iot"]["aiotfs"].push_back(
        {{"base_url", "https://127.0.0.1:1"}, {"areas", {area("0000aa")}}});
    spawn(nef_, NEF_PATH, "NEF", cfg);
    nf_test::wait_tcp_listening(7790);
    const auto at = [&](const char* external) {
        return json{{"extTargetArea", {{"extAreaIds", {external}}}}};
    };
    const auto through = [&](const std::string& operation, const json& members) {
        http2::ClientResponse resp;
        nf_test::wait_until_ready(
            [&] {
                resp = post(kNef + operation, request(members));
                return resp.status == 200;
            },
            std::chrono::seconds(10));
        EXPECT_EQ(resp.status, 200) << resp.body;
        return resp.status == 200
                   ? application_.of(json::parse(resp.body).at("afTransId").get<std::string>(),
                                     "afTransId")
                   : std::vector<json>{};
    };
    // Its warehouse has the devices 1 and 2.
    const auto stock = through("/request-inv", at("warehouse-1"));
    EXPECT_EQ(devices(stock), (json{{kIds[0], json::object()}, {kIds[1], json::object()}}));
    ASSERT_FALSE(stock.empty());
    EXPECT_FALSE(stock.back().contains("transId")) << "that is the AIOTF's";
    // One AIOTF of two does it.
    gnb_.tags[2].reader = 1;
    EXPECT_FALSE(through("/request-inv", at("both")).empty());
    auto read = at("warehouse-1");
    read.update({{"commandType", "READ"}, {"offset", 0}, {"length", 2}, {"afId", "warehouse-app"}});
    EXPECT_EQ(devices(through("/request-cmd", read)),
              (json{{kIds[0], {{"readCmdRep", "AAA="}}}, {kIds[1], {{"readCmdRep", "AAA="}}}}));

    const std::string inventory = std::string(kNef) + "/request-inv";
    EXPECT_EQ(cause(post(inventory, request(at("nowhere")))), "500 UNSPECIFIED_FAILURE");
    EXPECT_EQ(cause(post(inventory, request(at("unknown")))), "500 UNSPECIFIED_FAILURE");
    EXPECT_EQ(cause(post(inventory, request(json::object()))), "400 MANDATORY_IE_MISSING");
    auto disable = at("warehouse-1");
    disable.update({{"commandType", "PERMANENT_DISABLE"}, {"afId", "warehouse-app"}});
    EXPECT_EQ(cause(post(std::string(kNef) + "/request-cmd", request(disable))),
              "403 AF_NOT_AUTHORIZED");
    auto other = at("warehouse-1");
    other["afId"] = "of somebody else";
    EXPECT_EQ(cause(post(inventory, request(other))), "403 REQUEST_NOT_AUTHORIZED");
}

// TS 29.518 5.8: what the AMF takes, and what it does with a session.
TEST_F(Aiotf, TheAmfDeliversBothWays) {
    Listener aiotf;
    const n2::InventoryRequest inventory{
        .correlation = 9, .whom = {}, .readers = {}, .areas = {}, .rand_n = aiot::Bytes(16, 1)};
    const auto send = [&](json members, const n2::Kind kind, const n2::Transfer& transfer) {
        json body{{"ranNodeId",
                   {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                    {"gNbId", {{"bitLength", 32}, {"gNBValue", "00000100"}}}}},
                  {"aiotMessage",
                   {{"ngapMessageType", n2::procedure_of(kind)},
                    {"aiotNgapData", {{"contentId", "n2"}}}}},
                  {"aiotMessageType", n2::name_of(kind)},
                  {"notifUri", aiotf.uri()},
                  {"aiotfId", nf_test::kTestAfInstanceId},
                  {"correlationId", 9}};
        body.merge_patch(members);
        const auto octets = n2::encode_transfer(kind, transfer);
        const auto parts = sbi_core::multipart::encode(
            {{"application/json", std::nullopt, body.dump()},
             {"application/vnd.3gpp.ngap", "n2", std::string(octets.begin(), octets.end())}});
        http2::ClientRequest req;
        req.method = "POST";
        req.url = kTransfer;
        req.headers.emplace("content-type", parts.content_type_header);
        req.body = parts.body;
        const auto resp = client_.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    };
    using enum n2::Kind;
    EXPECT_EQ(cause(send({{"ranNodeId", {{"gNbId", {{"gNBValue", "00000101"}}}}}},
                         InventoryRequest,
                         inventory)),
              "504 TARGET_NF_NOT_REACHABLE");
    EXPECT_EQ(
        cause(send({{"aiotMessage", {{"ngapMessageType", 84}}}}, InventoryRequest, inventory)),
        "400 MANDATORY_IE_INCORRECT");
    EXPECT_EQ(cause(send({{"aiotMessageType", "INVENTORY_REPORT"}}, InventoryRequest, inventory)),
              "400 MANDATORY_IE_INCORRECT");
    const n2::CommandRequest command{9, 1, {1}, 1};
    EXPECT_EQ(cause(send(json::object(), CommandRequest, command)), "400 MANDATORY_IE_INCORRECT")
        << "to which device?";
    const auto taken = send(json::object(), InventoryRequest, inventory);
    ASSERT_EQ(taken.status, 204) << taken.body;
    const auto told = aiotf.wait_for([](const auto& all) { return all.size() >= 2; });
    ASSERT_EQ(told.size(), 2U);
    EXPECT_EQ(told[0].at("aiotMessageType"), "INVENTORY_REPONSE"); // as the YAML spells it
    EXPECT_EQ(told[1].at("aiotMessageType"), "INVENTORY_REPORT");
    EXPECT_EQ(told[1].at("aiotMessage").at("ngapMessageType"), 83);
    const auto report = std::get<n2::InventoryReport>(
        n2::read_transfer(InventoryReport, told[1].at("n2").get<aiot::Bytes>()).value());
    EXPECT_EQ(report.readers.size(), 2U);
    EXPECT_TRUE(report.complete);

    // After the release nothing of this session is told.
    const n2::Because release{9, std::nullopt, {n2::Cause::kNas, 0}};
    ASSERT_EQ(send(json::object(), SessionReleaseCommand, release).status, 204);
    EXPECT_EQ(aiotf.wait_for([](const auto& all) { return all.size() >= 3; }).size(), 3U);
    const auto session = gnb_.taken().back();
    gnb_.send(
        {InventoryReport, session.aiotf, 9, {}, {}, n2::encode_transfer(InventoryReport, report)});
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(aiotf.wait_for([](const auto&) { return true; }).size(), 3U);
}

} // namespace
