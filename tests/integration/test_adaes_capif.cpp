// ADR-1079: the analytics server as an API management function at the real CAPIF core function. It
// may read the log of another API provider domain only when the operator of CAPIF says so.
#include "sbi_core/datetime.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sw/redis++/redis++.h>
#include <thread>

#include "capif_test_actors.hpp"
#include "test_tokens.hpp"

namespace {

using namespace capif_test;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

json file_in(const fs::path& path) {
    std::ifstream in(path);
    return json::parse(in, nullptr, false);
}

TEST(AdaesCapif, AnApiProviderHearsHowItsApiIsUsed) {
    const char* env = std::getenv("ADAES_REDIS_URL");
    const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
    try {
        sw::redis::Redis(url).ping();
    } catch (const std::exception&) {
        GTEST_SKIP() << "no Valkey at " << url;
    }
    ::setenv("ADAES_REDIS_URL", url.c_str(), 1);
    ::setenv("CAPIF_REDIS_URL", url.c_str(), 1);
    const auto dir = fs::temp_directory_path() / ("adaes-capif-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    const auto start = [&](std::unique_ptr<nf_test::SpawnedProcess>& nf,
                           const char* path,
                           const std::string& name,
                           const char* variable,
                           int port,
                           const json& change) {
        auto config = file_in(fs::path(CONFIG_TEMPLATES) / (name + ".json"));
        config.merge_patch(change);
        std::ofstream(dir / (name + ".json")) << config.dump();
        ::setenv(variable, (dir / (name + ".json")).c_str(), 1);
        nf.reset();
        nf = std::make_unique<nf_test::SpawnedProcess>(path);
        ::unsetenv(variable);
        ASSERT_TRUE(nf_test::wait_tcp_listening(port));
    };
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    std::unique_ptr<nf_test::SpawnedProcess> capif;
    std::unique_ptr<nf_test::SpawnedProcess> adaes;
    start(capif, CAPIF_PATH, "capif", "CAPIF_CONFIG_FILE", 7826, json::object());
    ASSERT_TRUE(nf_test::wait_tcp_listening(7827));
    start(adaes,
          ADAES_PATH,
          "adaes",
          "ADAES_CONFIG_FILE",
          7860,
          {{"state_name", "adaes-test-capif-" + std::to_string(::getpid())},
           {"nef_base_url", ""},
           {"collection_period_seconds", 1},
           {"capif", {{"enabled", true}, {"state_dir", (dir / "state").string()}}}});
    json mine;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            mine = file_in(dir / "state" / "domain.json");
            return mine.is_object() && mine.contains("apiProvDomId");
        },
        15s));
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adae-sa"));

    const Domain maps("adaes-maps");
    const std::string api = "maps-" + std::to_string(::getpid());
    const auto api_id = maps.publish(api);
    const Invoker caller({api});
    const auto log = [&](const char* result) {
        return json{{"apiId", api_id},
                    {"apiName", api},
                    {"apiVersion", "v1"},
                    {"resourceName", "tiles"},
                    {"protocol", "HTTP_2"},
                    {"result", result},
                    {"invocationTime", sbi_core::format_rfc3339(std::chrono::system_clock::now())}};
    };
    ASSERT_EQ(send(*maps.aef.client,
                   "POST",
                   std::string(kCcf) + "/api-invocation-logs/v1/" + maps.aef.id + "/logs",
                   json{{"aefId", maps.aef.id},
                        {"apiInvokerId", caller.id},
                        {"logs", {log("200"), log("200"), log("500")}}}
                       .dump())
                  .status,
              201);

    Receiver consumer;
    http2::Client client(http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                          .verify = {}});
    http2::ClientRequest ask;
    ask.method = "POST";
    ask.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    ask.headers.emplace("content-type", "application/x-www-form-urlencoded");
    ask.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=ss-adae-sa&targetNfType=AF";
    const auto token = nf_test::send_token_request(ask);
    ASSERT_TRUE(token.has_value() && token->status == 200);
    const auto created =
        send(client,
             "POST",
             "https://127.0.0.1:7860/ss-adae-sa/v1/service-api",
             json{{"analyticsType", {{"category", "STATISTICS"}}},
                  {"notifUri", "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/events"},
                  {"eventCriteria", "FAILURES"},
                  {"serviceApiName", api}}
                 .dump(),
             "application/json",
             json::parse(token->body).at("access_token").get<std::string>());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto any = [](const json&) { return true; };
    EXPECT_TRUE(consumer.wait("/events", any).is_null()) << "it may not read that log";

    start(capif,
          CAPIF_PATH,
          "capif",
          "CAPIF_CONFIG_FILE",
          7826,
          {{"log_readers",
            {{{"api_provider_domain", mine.at("apiProvDomId")}, {"reads", {maps.id}}}}}});
    json told;
    for (int i = 0; i < 4 && told.is_null(); ++i) {
        told = consumer.wait("/events", any);
    }
    ASSERT_TRUE(told.is_object());
    EXPECT_FALSE(told.at("requestorId").get<std::string>().empty());
    const auto output = json::parse(told.at("output").get<std::string>());
    EXPECT_EQ(output.at("serviceApiName"), api);
    EXPECT_EQ(output.at("invocations"), 3);
    EXPECT_EQ(output.at("failures"), 1);
    EXPECT_EQ(told.dump().find(caller.id), std::string::npos) << "who called is not told";

    adaes.reset();
    const http2::TlsConfig own{.cert_path = (dir / "state" / "AMF.pem").string(),
                               .key_path = (dir / "state" / "AMF.key").string(),
                               .ca_path = CERTS_DIR "/ca/ca.crt",
                               .verify = {}};
    http2::Client management(own);
    EXPECT_EQ(send(management,
                   "DELETE",
                   std::string(kRegistrations) + "/" + mine.value("apiProvDomId", ""))
                  .status,
              204);
    fs::remove_all(dir);
}

} // namespace
