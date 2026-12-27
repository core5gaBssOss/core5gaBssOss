// ADR-0900: the NSSF asks the NWDAF for the load of its slices (N34, Nnwdaf_AnalyticsInfo) and
// avoids a full one at a registration. Real nrf and nssf; the test is the NWDAF and the AMF.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
namespace http2 = sbi_core::http2;

TEST(NssfSliceLoadIntegration, ARegistrationAvoidsTheFullSlice) {
    const http2::TlsConfig tls{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                               .key_path = CERTS_DIR "/hello-nf/key.pem",
                               .ca_path = CERTS_DIR "/ca/ca.crt",
                               .verify = {}};
    std::mutex mutex;
    int load = 95;
    json asked;
    bool token = false;
    boost::asio::io_context ioc;
    http2::Server nwdaf(ioc, "127.0.0.1", 0, tls);
    nwdaf.add_route("GET", "/nnwdaf-analyticsinfo/v1/analytics", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        asked = json::object();
        asked["event"] = req.query_params.find("event-id")->second;
        asked["filter"] = json::parse(req.query_params.find("event-filter")->second);
        token = req.headers.contains("authorization");
        return http2::Response::json(
            200,
            json{{"sliceLoadLevelInfos",
                  json::array({{{"loadLevelInformation", load},
                                {"snssais", json::array({{{"sst", 1}}})}}})}}
                .dump());
    });
    nwdaf.start();
    struct Runner {
        boost::asio::io_context& ioc;
        std::thread thread{[this] { ioc.run(); }};
        ~Runner() {
            ioc.stop();
            thread.join();
        }
    } runner{ioc};

    std::ifstream in(CONFIG_DIR "/nssf.json");
    auto config = json::parse(in);
    config["slice_load"] = {
        {"enabled", true},
        {"nwdaf_base_url", "https://127.0.0.1:" + std::to_string(nwdaf.local_port())},
        {"max_load_percent", 90},
        {"poll_interval_seconds", 1}};
    const auto file =
        (std::filesystem::temp_directory_path() / ("nssf-load-" + std::to_string(::getpid())))
            .string();
    std::ofstream(file) << config.dump();

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000900", "NWDAF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000000ab", "AMF");
    ::setenv("NSSF_CONFIG_FILE", file.c_str(), 1);
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    ::unsetenv("NSSF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7801));

    http2::Client client(tls);
    nf_test::attach_test_tokens(client);
    // The S-NSSAIs allowed to a phone that asks for sst 1 and 2.
    const auto allowed = [&] {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information"
                  "?nf-type=AMF&nf-id=00000000-0000-4000-8000-0000000000ab"
                  "&slice-info-request-for-registration=" +
                  sbi_core::uri::encode_query_value(
                      json{{"requestedNssai", json::array({{{"sst", 1}}, {{"sst", 2}}})}}.dump());
        const auto resp = client.send(req);
        json out = json::array();
        if (resp.has_value() && resp->status == 200) {
            for (const auto& slice :
                 json::parse(resp->body).at("allowedNssaiList").at(0).at("allowedSnssaiList")) {
                out.push_back(slice.at("allowedSnssai").at("sst"));
            }
        }
        return out;
    };
    using namespace std::chrono_literals;
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return allowed() == json{2}; }, 20s));
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return token;
        },
        20s));
    {
        const std::lock_guard lock(mutex);
        EXPECT_EQ(asked.at("event"), "SLICE_LOAD_LEVEL");
        EXPECT_EQ(asked.at("filter").at("snssais"),
                  json::array({{{"sst", 1}},
                               {{"sst", 2}},
                               {{"sst", 1}, {"sd", "000001"}},
                               {{"sst", 2}, {"sd", "000001"}}}));
        load = 40;
    }
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return allowed() == json({1, 2}); }, 10s));
}
