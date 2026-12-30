// ADR-0883: an AF asks the NEF that the traffic with its server leaves at a location, and the SMF
// of the PDU session is told, with the real NRF, UDR, PCF, BSF and NEF. Once with direct
// communication and once over the real SCP (TS 29.500 6.10): the NEF then does not know where the
// BSF is, and the PCF's notification has the SCP's name in it when it reaches the SMF.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/indirect.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;

constexpr const char* kScp = "https://127.0.0.1:7791";
constexpr const char* kUe = "10.45.77.7";

sbi_core::http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/smf/cert.pem",
            .key_path = CERTS_DIR "/smf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

// Sets an environment variable for the programs started meanwhile.
struct Env {
    std::string name;
    Env(std::string n, const std::string& value) : name(std::move(n)) {
        ::setenv(name.c_str(), value.c_str(), 1);
    }
    ~Env() { ::unsetenv(name.c_str()); }
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;
};

// The SMF, as far as the PCF knows it.
class Smf {
public:
    struct Told {
        json rules;
        std::string via;
        std::string callback;
    };
    Smf() : server_(ioc_, "127.0.0.1", 0, tls()) {
        server_.add_route(
            "POST",
            "/smf/policy/update",
            [this](const sbi_core::http2::Request& req) {
                const auto header = [&req](const char* name) {
                    const auto it = req.headers.find(name);
                    return it == req.headers.end() ? std::string{} : it->second;
                };
                const auto rules =
                    json::parse(req.body).at("smPolicyDecision").value("pccRules", json::object());
                const std::lock_guard lock(mutex_);
                told_.push_back({rules, header("via"), header("3gpp-sbi-callback")});
                arrived_.notify_all();
                sbi_core::http2::Response r;
                r.status = 204;
                return r;
            },
            sbi_core::http2::RouteAuth::None);
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~Smf() { ioc_.stop(); }
    std::string uri() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port()) + "/smf/policy";
    }
    std::optional<Told> next() {
        std::unique_lock lock(mutex_);
        if (!arrived_.wait_for(lock, std::chrono::seconds(20), [this] { return !told_.empty(); })) {
            return std::nullopt;
        }
        auto t = told_.front();
        told_.pop_front();
        return t;
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::deque<Told> told_;
    std::jthread thread_;
};

ClientResponse send(sbi_core::http2::Client& client,
                    const std::string& method,
                    const std::string& url,
                    const json& body = nullptr) {
    ClientRequest r;
    r.method = method;
    r.url = url;
    if (!body.is_null()) {
        r.headers.emplace("content-type", "application/json");
        r.body = body.dump();
    }
    auto said = client.send(r);
    return said.has_value() ? *said : ClientResponse{};
}

class InfluencePath : public testing::TestWithParam<bool> {};

} // namespace

TEST_P(InfluencePath, TheAfsRequestReachesTheSmfAndItsEndToo) {
    const bool indirect = GetParam();
    ASSERT_TRUE(sbi_core::http2::indirect::settings()->scp_api_root.empty()) << "of this test";
    // The NEF's own configuration, with the SCP where the BSF's address would be.
    json config = json::parse(std::ifstream(NEF_CONFIG_TEMPLATE));
    if (indirect) {
        config["bsf_base_url"] = kScp;
        config["scp_base_url"] = kScp;
    }
    const auto file = std::filesystem::temp_directory_path() /
                      ("nef-influence-" + std::to_string(::getpid()) + ".json");
    std::ofstream(file) << config.dump();

    nf_test::SpawnedProcess nrf(NRF_PATH);
    std::unique_ptr<nf_test::SpawnedProcess> scp;
    if (indirect) {
        scp = std::make_unique<nf_test::SpawnedProcess>(SCP_PATH);
    }
    std::optional<Env> all;
    if (indirect) {
        all.emplace("SBI_SCP_API_ROOT", kScp);
    }
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess bsf(BSF_PATH);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    std::optional<Env> nef_config(std::in_place, "NEF_CONFIG_FILE", file.string());
    nf_test::SpawnedProcess nef(NEF_PATH);
    nef_config.reset();
    all.reset();

    sbi_core::http2::Client client(tls());
    nf_test::attach_test_tokens(client);
    ASSERT_TRUE(nf_test::wait_registered("UDR", "nudr-dr"));
    ASSERT_TRUE(nf_test::wait_registered("BSF", "nbsf-management"));
    ASSERT_TRUE(nf_test::wait_registered("PCF", "npcf-smpolicycontrol"));
    ASSERT_TRUE(nf_test::wait_registered("NEF", "nnef-eventexposure"));

    Smf smf;
    const json slice{{"sst", 1}, {"sd", "000001"}};
    const auto session = send(client,
                              "POST",
                              "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies",
                              {{"supi", "imsi-999700000000077"},
                               {"pduSessionId", 1},
                               {"pduSessionType", "IPV4"},
                               {"dnn", "internet"},
                               {"sliceInfo", slice},
                               {"ipv4Address", kUe},
                               {"notificationUri", smf.uri()}});
    ASSERT_EQ(session.status, 201) << session.body;
    // The PCF tells the BSF in the background.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return send(client,
                        "GET",
                        "https://127.0.0.1:7789/nbsf-management/v1/pcfBindings?ipv4Addr=" +
                            std::string(kUe))
                       .status == 200;
        },
        std::chrono::seconds(20)));

    const std::string af = "https://127.0.0.1:7790/3gpp-traffic-influence/v1/edge/subscriptions";
    json one{{"afServiceId", "edge"},
             {"dnn", "internet"},
             {"snssai", slice},
             {"trafficFilters",
              json::array({{{"flowId", 1},
                            {"flowDescriptions",
                             json::array({"permit out ip from 192.0.2.9 to assigned"})}}})},
             {"trafficRoutes", json::array({{{"dnai", "site-1"}, {"routeProfId", "n6"}}})}};
    json everybody = one;
    one["ipv4Addr"] = kUe;
    everybody["anyUeInd"] = true;
    // By address: BSF and PCF. For any UE: UDR, and the PCF is notified by it.
    for (const auto& request : {one, everybody}) {
        const auto made = send(client, "POST", af, request);
        ASSERT_EQ(made.status, 201) << made.body;
        const auto told = smf.next();
        ASSERT_TRUE(told.has_value()) << request.dump();
        ASSERT_EQ(told->rules.size(), 1U);
        EXPECT_TRUE(told->rules.begin()->contains("refTcData")) << told->rules.dump();
        EXPECT_EQ(told->via, indirect ? "2.0 SCP-scp.5gc.mnc070.mcc999.3gppnetwork.org" : "");
        EXPECT_EQ(told->callback, "Npcf_SMPolicyControl_SmPolicyUpdateNotification");
        const auto location = made.headers.find("location");
        ASSERT_NE(location, made.headers.end());
        const auto id = location->second.substr(location->second.rfind('/'));
        EXPECT_EQ(send(client, "DELETE", af + id).status, 204);
        const auto ended = smf.next();
        ASSERT_TRUE(ended.has_value());
        EXPECT_TRUE(ended->rules.begin()->is_null()) << ended->rules.dump();
    }
    std::filesystem::remove(file);
}

INSTANTIATE_TEST_SUITE_P(Communication, InfluencePath, testing::Bool(), [](const auto& info) {
    return info.param ? "Indirect" : "Direct";
});
