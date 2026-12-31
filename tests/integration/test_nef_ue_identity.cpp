// ADR-1063: an application function asks the NEF who the phone at an address is
// (TS 23.502 4.15.10), with the real NRF, BSF, UDR, UDM and NEF.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

// `name`'s settings with `changes`, for the program that is started next.
std::string
changed_config(const std::filesystem::path& dir, const std::string& name, json changes) {
    auto config = json::parse(std::ifstream(std::string(CONFIG_DIR "/") + name + ".json"));
    config.merge_patch(changes);
    const auto path = dir / (name + ".json");
    std::ofstream(path) << config.dump();
    return path.string();
}

TEST(NefUeIdentity, EachApplicationFunctionGetsItsOwnNameForThePhoneAtAnAddress) {
    const auto dir =
        std::filesystem::temp_directory_path() / ("nef-ue-identity-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "key") << std::string(128, 'a');
    ::setenv("UDM_CONFIG_FILE",
             changed_config(
                 dir,
                 "udm",
                 {{"af_identifiers", {{"realm", "op.test"}, {"key_file", (dir / "key").string()}}}})
                 .c_str(),
             1);
    ::setenv(
        "NEF_CONFIG_FILE",
        changed_config(dir, "nef", {{"ue_identity_callers", {nf_test::kTestAfInstanceId}}}).c_str(),
        1);
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess bsf(BSF_PATH);
    nf_test::SpawnedProcess nef(NEF_PATH);
    ::unsetenv("UDM_CONFIG_FILE");
    ::unsetenv("NEF_CONFIG_FILE");

    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    const auto call = [&](const char* method, const std::string& url, const json& body = nullptr) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp.has_value() ? std::pair(static_cast<int>(resp->status), resp->body)
                                : std::pair(0, resp.error());
    };
    const std::string bindings = "https://127.0.0.1:7789/nbsf-management/v1/pcfBindings";
    const std::string sdm = "https://127.0.0.1:7780/nudm-sdm/v2/";
    constexpr const char* kSupi = "imsi-999700000000001";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return call("GET", bindings + "?ipv4Addr=10.45.9.9").first == 204 &&
                   call("GET", sdm + kSupi + "/id-translation-result").first == 200;
        },
        std::chrono::seconds(30)));
    // What the PCF tells the BSF when the phone opens its data session.
    const auto bound = call("POST",
                            bindings,
                            {{"supi", kSupi},
                             {"ipv4Addr", "10.45.0.7"},
                             {"dnn", "internet"},
                             {"snssai", {{"sst", 1}}},
                             {"pcfFqdn", "pcf.test"}});
    ASSERT_EQ(bound.first, 201) << bound.second;

    const auto ask = [&](const std::string& af, const std::string& address) {
        return call("POST",
                    "https://127.0.0.1:7790/3gpp-ueid/v1/retrieve",
                    {{"afId", af}, {"ueIpAddr", {{"ipv4Addr", address}}}});
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return ask("game", "10.45.0.7").first == 200; },
                                          std::chrono::seconds(20)))
        << ask("game", "10.45.0.7").second;
    const auto game = json::parse(ask("game", "10.45.0.7").second);
    const auto name = game.at("externalId").get<std::string>();
    EXPECT_TRUE(name.ends_with("@op.test")) << name;
    EXPECT_EQ(name.find("999700000000001"), std::string::npos);
    EXPECT_EQ(json::parse(ask("game", "10.45.0.7").second), game) << "always the same";
    EXPECT_NE(json::parse(ask("shop", "10.45.0.7").second), game) << "another one for another AF";

    // The core knows the phone by this name.
    const auto back =
        call("GET",
             sdm + sbi_core::uri::encode_path_segment("extid-" + name) + "/id-translation-result");
    ASSERT_EQ(back.first, 200) << back.second;
    EXPECT_EQ(json::parse(back.second).at("supi"), kSupi);

    const auto nobody = ask("game", "10.45.0.8");
    EXPECT_EQ(nobody.first, 404);
    EXPECT_EQ(json::parse(nobody.second).at("cause"), "UE_NOT_FOUND");
    std::filesystem::remove_all(dir);
}

// The settings of the repository: nobody may ask.
TEST(NefUeIdentity, ACallerThatIsNotNamedLearnsNothing) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess nef(NEF_PATH);
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7790/3gpp-ueid/v1/retrieve";
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"afId", "game"}, {"ueIpAddr", {{"ipv4Addr", "10.45.0.7"}}}}.dump();
    tl::expected<sbi_core::http2::ClientResponse, std::string> resp;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            resp = client.send(req);
            return resp.has_value() && resp->status != 401;
        },
        std::chrono::seconds(20)));
    EXPECT_EQ(resp->status, 403);
    EXPECT_EQ(json::parse(resp->body).at("cause"), "REQUEST_NOT_AUTHORIZED");
}

} // namespace
