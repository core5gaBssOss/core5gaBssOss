// Drives nrf and pcf as real, separate OS processes to exercise pcf's Npcf_PDTQPolicyControl
// (TS29543) and Npcf_BDTPolicyControl (TS29554) surfaces (ADR-0206, gap-closure task #163, third
// and final PCF slice) over real TLS 1.3 + mTLS HTTP/2 with a real signed OAuth2 token.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

#include "TS26510_CommonData_grp.hpp"
#include "location_path.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_test_provisioning.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

bool wait_reachable(sbi_core::http2::Client& client, const std::string& url, int max_attempts) {
    // Readiness bound: max_attempts x 100 ms, scaled for sanitizer builds (ADR-0617) by
    // nf_test::wait_until_ready, so ASan/TSan start-up is not reported as 'never became reachable'.
    return nf_test::wait_until_ready(
        [&] {
            sbi_core::http2::ClientRequest req;
            req.method = "GET";
            req.url = url;
            return client.send(req).has_value();
        },
        std::chrono::milliseconds(100) * max_attempts);
}

std::string fetch_token(sbi_core::http2::Client& client, const std::string& scope) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=" + scope + "&targetNfType=PCF";
    auto resp = nf_test::send_token_request(req);
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

struct Duo {
    nf_test::SpawnedProcess nrf;
    nf_test::SpawnedProcess pcf;
};

Duo spawn_all() {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    nf_test::SpawnedProcess pcf(PCF_PATH);
    return Duo{std::move(nrf), std::move(pcf)};
}

json make_time_window() {
    return json{{"startTime", "2026-08-25T00:00:00Z"}, {"stopTime", "2026-08-26T00:00:00Z"}};
}

} // namespace

TEST(PdtqPolicyControlIntegration, CreateReadUpdateDeleteLifecycle) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-pdtq-policy-control");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    const json create_body = json{
        {"aspId", "asp-1"},
        {"desTimeInts", json::array({make_time_window()})},
        {"numOfUes", 5},
        {"qosReference", "qos-ref-1"},
    };
    sbi_core::http2::ClientRequest create_req;
    create_req.method = "POST";
    create_req.url = "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies";
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = create_body.dump();
    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    EXPECT_EQ(create_resp->status, 201) << create_resp->body;

    std::string policy_id;
    if (create_resp->status == 201) {
        auto loc = create_resp->headers.find("location");
        EXPECT_NE(loc, create_resp->headers.end());
        if (loc != create_resp->headers.end()) {
            policy_id = loc->second.substr(loc->second.rfind('/') + 1);
        }
        const auto created = json::parse(create_resp->body);
        EXPECT_EQ(created.at("aspId"), "asp-1");
    }
    ASSERT_FALSE(policy_id.empty());

    sbi_core::http2::ClientRequest get_req;
    get_req.method = "GET";
    get_req.url = "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies/" + policy_id;
    get_req.headers.emplace("authorization", "Bearer " + token);
    auto get_resp = client.send(get_req);
    ASSERT_TRUE(get_resp.has_value());
    EXPECT_EQ(get_resp->status, 200);

    sbi_core::http2::ClientRequest patch_req;
    patch_req.method = "PATCH";
    patch_req.url = "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies/" + policy_id;
    patch_req.headers.emplace("content-type", "application/merge-patch+json");
    patch_req.headers.emplace("authorization", "Bearer " + token);
    patch_req.body = json{{"selPdtqPolicyId", 3}}.dump();
    auto patch_resp = client.send(patch_req);
    ASSERT_TRUE(patch_resp.has_value());
    EXPECT_EQ(patch_resp->status, 200) << patch_resp->body;
    if (patch_resp->status == 200) {
        const auto patched = json::parse(patch_resp->body);
        EXPECT_EQ(patched.at("selPdtqPolicyId"), 3);
    }

    sbi_core::http2::ClientRequest delete_req;
    delete_req.method = "DELETE";
    delete_req.url =
        "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies/" + policy_id;
    delete_req.headers.emplace("authorization", "Bearer " + token);
    auto delete_resp = client.send(delete_req);
    ASSERT_TRUE(delete_resp.has_value());
    EXPECT_EQ(delete_resp->status, 204);

    auto delete_again_resp = client.send(delete_req);
    ASSERT_TRUE(delete_again_resp.has_value());
    EXPECT_EQ(delete_again_resp->status, 404);
    EXPECT_EQ(json::parse(delete_again_resp->body).value("cause", ""), "PDTQ_POLICY_NOT_FOUND");
}

TEST(PdtqPolicyControlIntegration, CreateWithMissingRequiredFieldIs400) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-pdtq-policy-control");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    // numOfUes is required and missing.
    const json bad_body =
        json{{"aspId", "asp-1"}, {"desTimeInts", json::array({make_time_window()})}};
    sbi_core::http2::ClientRequest bad_req;
    bad_req.method = "POST";
    bad_req.url = "https://127.0.0.1:7783/npcf-pdtq-policy-control/v1/pdtq-policies";
    bad_req.headers.emplace("content-type", "application/json");
    bad_req.headers.emplace("authorization", "Bearer " + token);
    bad_req.body = bad_body.dump();
    auto bad_resp = client.send(bad_req);
    ASSERT_TRUE(bad_resp.has_value());
    EXPECT_EQ(bad_resp->status, 400);
}

TEST(BdtPolicyControlIntegration, CreateReadUpdateDeleteLifecycle) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-bdtpolicycontrol");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    const json create_body = json{
        {"aspId", "asp-1"},
        {"desTimeInt", make_time_window()},
        {"numOfUes", 5},
        {"volPerUe", json::object()},
    };
    sbi_core::http2::ClientRequest create_req;
    create_req.method = "POST";
    create_req.url = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies";
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = create_body.dump();
    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    EXPECT_EQ(create_resp->status, 201) << create_resp->body;

    std::string policy_id;
    if (create_resp->status == 201) {
        auto loc = create_resp->headers.find("location");
        EXPECT_NE(loc, create_resp->headers.end());
        if (loc != create_resp->headers.end()) {
            policy_id = loc->second.substr(loc->second.rfind('/') + 1);
        }
        const auto created = json::parse(create_resp->body);
        EXPECT_EQ(created.at("bdtReqData").at("aspId"), "asp-1");
        // As shipped the PCF has no windows, so it offers none (ADR-1015).
        EXPECT_FALSE(created.contains("bdtPolData"));
    }
    ASSERT_FALSE(policy_id.empty());

    sbi_core::http2::ClientRequest get_req;
    get_req.method = "GET";
    get_req.url = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies/" + policy_id;
    get_req.headers.emplace("authorization", "Bearer " + token);
    auto get_resp = client.send(get_req);
    ASSERT_TRUE(get_resp.has_value());
    EXPECT_EQ(get_resp->status, 200);

    sbi_core::http2::ClientRequest patch_req;
    patch_req.method = "PATCH";
    patch_req.url = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies/" + policy_id;
    patch_req.headers.emplace("content-type", "application/merge-patch+json");
    patch_req.headers.emplace("authorization", "Bearer " + token);
    patch_req.body = json{{"bdtReqData", json{{"warnNotifReq", true}}}}.dump();
    auto patch_resp = client.send(patch_req);
    ASSERT_TRUE(patch_resp.has_value());
    EXPECT_EQ(patch_resp->status, 200) << patch_resp->body;
    if (patch_resp->status == 200) {
        const auto patched = json::parse(patch_resp->body);
        EXPECT_EQ(patched.at("bdtReqData").at("warnNotifReq"), true);
    }

    // Nothing was offered, so nothing can be chosen.
    sbi_core::http2::ClientRequest select_req;
    select_req.method = "PATCH";
    select_req.url = patch_req.url;
    select_req.headers.emplace("content-type", "application/merge-patch+json");
    select_req.headers.emplace("authorization", "Bearer " + token);
    select_req.body = json{{"bdtPolData", json{{"selTransPolicyId", 1}}}}.dump();
    auto select_resp = client.send(select_req);
    ASSERT_TRUE(select_resp.has_value());
    EXPECT_EQ(select_resp->status, 400);

    sbi_core::http2::ClientRequest delete_req;
    delete_req.method = "DELETE";
    delete_req.url = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies/" + policy_id;
    delete_req.headers.emplace("authorization", "Bearer " + token);
    auto delete_resp = client.send(delete_req);
    ASSERT_TRUE(delete_resp.has_value());
    EXPECT_EQ(delete_resp->status, 204);

    auto delete_again_resp = client.send(delete_req);
    ASSERT_TRUE(delete_again_resp.has_value());
    EXPECT_EQ(delete_again_resp->status, 404);
    EXPECT_EQ(json::parse(delete_again_resp->body).value("cause", ""), "BDT_POLICY_NOT_FOUND");
}

TEST(BdtPolicyControlIntegration, CreateWithMissingRequiredFieldIs400) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-bdtpolicycontrol");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    // volPerUe is required and missing.
    const json bad_body =
        json{{"aspId", "asp-1"}, {"desTimeInt", make_time_window()}, {"numOfUes", 5}};
    sbi_core::http2::ClientRequest bad_req;
    bad_req.method = "POST";
    bad_req.url = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies";
    bad_req.headers.emplace("content-type", "application/json");
    bad_req.headers.emplace("authorization", "Bearer " + token);
    bad_req.body = bad_body.dump();
    auto bad_resp = client.send(bad_req);
    ASSERT_TRUE(bad_resp.has_value());
    EXPECT_EQ(bad_resp->status, 400);
}

// ADR-1015, TS 29.554 4.2.2.2 and 4.2.3.2: the PCF offers windows with room, the chosen one is kept
// in the UDR, and the CHF knows while it is open.
TEST(BdtPolicyControlIntegration, OffersBooksAndTellsWhenAWindowIsOpen) {
    using namespace std::chrono_literals;
    const auto now = std::chrono::system_clock::now();
    const auto clock = [&](std::chrono::minutes later) {
        return std::format("{:%H:%M}", std::chrono::floor<std::chrono::minutes>(now + later));
    };
    const int own = 100'000 + ::getpid() * 2; // what an earlier run has booked does not count
    const auto sd = std::format("{:06x}", ::getpid() & 0xFFFFFF);
    std::ifstream in(PCF_CONFIG_TEMPLATE);
    json config = json::parse(in);
    config["charging_facts"]["enabled"] = true;
    const auto window = [&](std::chrono::minutes from, std::chrono::minutes to, int group) {
        return json{{"from", clock(from)},
                    {"to", clock(to)},
                    {"rating_group", group},
                    {"max_volume_bytes", 1'500'000'000},
                    {"max_bit_rate_dl", "10 Mbps"}};
    };
    config["background_data"]["windows"] = {window(-60min, 60min, own),
                                            window(120min, 180min, own + 1)};
    const auto file = std::filesystem::temp_directory_path() / ("pcf-bdt-" + sd + ".json");
    std::ofstream(file) << config.dump();

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::wait_tcp_listening(7777);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH);
    nf_test::wait_tcp_listening(7781);
    nf_test::wait_tcp_listening(7784);
    ::setenv("PCF_CONFIG_FILE", file.c_str(), 1);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ::unsetenv("PCF_CONFIG_FILE");
    nf_test::wait_tcp_listening(7783);
    std::filesystem::remove(file);
    auto client = make_client();
    std::string token;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return !(token = fetch_token(client, "npcf-bdtpolicycontrol")).empty(); }, 20s));

    const std::string root = "https://127.0.0.1:7783/npcf-bdtpolicycontrol/v1/bdtpolicies";
    const auto call = [&](const char* method, const std::string& url, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("authorization", "Bearer " + token);
        req.headers.emplace("content-type",
                            std::string(method) == "PATCH" ? "application/merge-patch+json"
                                                           : "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp ? *resp : sbi_core::http2::ClientResponse{};
    };
    const json wanted{{"aspId", "meters"},
                      {"desTimeInt",
                       {{"startTime", sbi_core::format_rfc3339(now)},
                        {"stopTime", sbi_core::format_rfc3339(now + 210min)}}},
                      {"numOfUes", 10},
                      {"volPerUe", {{"totalVolume", 100'000'000}}},
                      {"snssai", {{"sst", 1}, {"sd", sd}}}};
    sbi_core::http2::ClientResponse first;
    ASSERT_TRUE(nf_test::wait_until_ready( // until the PCF has its token for the UDR
        [&] { return (first = call("POST", root, wanted)).status == 201; },
        20s))
        << first.status << " " << first.body;
    const auto at = [](const sbi_core::http2::ClientResponse& resp) {
        const auto location = resp.headers.find("location")->second;
        return location.substr(location.rfind('/'));
    };
    const auto offered = json::parse(first.body).at("bdtPolData");
    ASSERT_EQ(offered.at("transfPolicies").size(), 2U) << offered;
    EXPECT_FALSE(offered.contains("selTransPolicyId")) << "the application has to choose";
    EXPECT_EQ(offered.at("transfPolicies")[0].at("ratingGroup"), own);
    EXPECT_EQ(offered.at("transfPolicies")[0].at("transPolicyId"), 1);
    EXPECT_EQ(offered.at("transfPolicies")[0].at("maxBitRateDl"), "10 Mbps");
    EXPECT_EQ(offered.at("transfPolicies")[1].at("ratingGroup"), own + 1);

    sbi_core::OAuth2Client admin(nf_test::test_af_client(),
                                 std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                 nf_test::kTestAfInstanceId,
                                 "chf-admin",
                                 "CHF");
    const auto open = [&]() -> json {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7784/chf-admin/v1/facts/slice-1-" + sd;
        req.headers.emplace("authorization", "Bearer " + admin.get_bearer_token().value_or(""));
        const auto resp = client.send(req);
        const auto facts = json::parse(resp ? resp->body : "", nullptr, false);
        return facts.is_object() ? facts.value("window", json()) : json("no answer");
    };
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open().is_null(); }, 10s)) << open();

    const auto choose = [](int id) { return json{{"bdtPolData", {{"selTransPolicyId", id}}}}; };
    EXPECT_EQ(call("PATCH", root + at(first), choose(3)).status, 400) << "never offered";
    const auto chosen = call("PATCH", root + at(first), choose(1));
    ASSERT_EQ(chosen.status, 200) << chosen.body;
    EXPECT_EQ(json::parse(chosen.body).at("bdtPolData").at("selTransPolicyId"), 1);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open() == true; }, 10s)) << open();

    // The first window is full, so there is one offer, which counts at once. Then there is none.
    const auto second = call("POST", root, wanted);
    ASSERT_EQ(second.status, 201) << second.body;
    const auto rest = json::parse(second.body).at("bdtPolData");
    ASSERT_EQ(rest.at("transfPolicies").size(), 1U) << rest;
    EXPECT_EQ(rest.at("transfPolicies")[0].at("ratingGroup"), own + 1);
    EXPECT_EQ(rest.at("selTransPolicyId"), 1);
    EXPECT_EQ(call("POST", root, wanted).status, 403);

    // Given back: closed for the CHF, and there is room again.
    EXPECT_EQ(call("PATCH", root + at(first), choose(0)).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open() == false; }, 10s)) << open();
    const auto third = call("POST", root, wanted);
    EXPECT_EQ(third.status, 201) << third.body;
    EXPECT_EQ(call("PATCH", root + at(second), choose(0)).status, 200);
    if (third.status == 201) {
        EXPECT_EQ(call("PATCH", root + at(third), choose(0)).status, 200);
    }
    auto wrong = wanted;
    wrong["desTimeInt"]["stopTime"] = wrong["desTimeInt"]["startTime"];
    EXPECT_EQ(call("POST", root, wrong).status, 400);
}

// ADR-1016, TS 29.522 4.4.4 and 4.4.16: "It can wait". An application asks the NEF for a time
// window, takes one and applies it to one customer; the CHF knows while it is open for them.
TEST(BdtPolicyControlIntegration, AnApplicationAppliesAWindowToOneCustomer) {
    using namespace std::chrono_literals;
    const auto now = std::chrono::system_clock::now();
    const auto clock = [&](std::chrono::minutes later) {
        return std::format("{:%H:%M}", std::chrono::floor<std::chrono::minutes>(now + later));
    };
    const int own = 9'000'000 + ::getpid() * 2;
    const auto digits = std::format("{:08d}", ::getpid());
    const auto supi = "imsi-9997072" + digits;
    const auto gpsi = "msisdn-9997072" + digits;
    const auto changed = [&](const char* from, const char* name, const json& changes) {
        std::ifstream in(from);
        json config = json::parse(in);
        config.merge_patch(changes);
        const auto file =
            std::filesystem::temp_directory_path() / (std::string(name) + digits + ".json");
        std::ofstream(file) << config.dump();
        return file.string();
    };
    const auto window = [&](std::chrono::minutes from, std::chrono::minutes to, int group) {
        return json{{"from", clock(from)},
                    {"to", clock(to)},
                    {"rating_group", group},
                    {"max_volume_bytes", 1'500'000'000},
                    {"max_bit_rate_dl", "2.5 Mbps"}};
    };
    const auto pcf_config =
        changed(PCF_CONFIG_TEMPLATE,
                "pcf-waits",
                {{"charging_facts", {{"enabled", true}}},
                 {"background_data",
                  {{"look_every_seconds", 1},
                   {"windows", {window(-60min, 60min, own), window(120min, 180min, own + 1)}}}}});
    const auto nef_config =
        changed(NEF_CONFIG_TEMPLATE, "nef-waits", {{"background_data_at_pcf", true}});

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::wait_tcp_listening(7777);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::setenv("PCF_CONFIG_FILE", pcf_config.c_str(), 1);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ::unsetenv("PCF_CONFIG_FILE");
    ::setenv("NEF_CONFIG_FILE", nef_config.c_str(), 1);
    nf_test::SpawnedProcess nef(NEF_PATH);
    ::unsetenv("NEF_CONFIG_FILE");
    for (const int port : {7781, 7780, 7784, 7783, 7790}) {
        nf_test::wait_tcp_listening(port);
    }
    std::filesystem::remove(pcf_config);
    std::filesystem::remove(nef_config);
    auto client = make_client();
    nf_test::attach_test_tokens(client);
    const auto call = [&](const char* method, const std::string& url, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type",
                                std::string(method) != "PATCH" ? "application/json"
                                : body.is_array()              ? "application/json-patch+json"
                                                               : "application/merge-patch+json");
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp ? *resp : sbi_core::http2::ClientResponse{};
    };
    const auto provisioned = nf_test::provision_subscriber(supi, gpsi.substr(7));
    ASSERT_TRUE(provisioned.has_value()) << provisioned.error();
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto status =
                call("PATCH",
                     "https://127.0.0.1:7781/nudr-dr/v2/subscription-data/" + gpsi +
                         "/identity-data",
                     json::array(
                         {{{"op", "add"}, {"path", "/supiList"}, {"value", json::array({supi})}}}))
                    .status;
            return status == 200 || status == 204;
        },
        20s));

    const std::string nef_base = "https://127.0.0.1:7790";
    const auto negotiations = nef_base + "/3gpp-bdt/v1/game-shop/subscriptions";
    const json wanted{{"volumePerUE", {{"totalVolume", 1'000'000'000}}},
                      {"numberOfUEs", 1},
                      {"desiredTimeWindow",
                       {{"startTime", sbi_core::format_rfc3339(now)},
                        {"stopTime", sbi_core::format_rfc3339(now + 210min)}}}};
    sbi_core::http2::ClientResponse made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return (made = call("POST", negotiations, wanted)).status == 201; }, 20s))
        << made.status << " " << made.body;
    const auto bdt = json::parse(made.body);
    ASSERT_EQ(bdt.at("transferPolicies").size(), 2U) << bdt;
    const auto& soonest = bdt.at("transferPolicies")[0];
    EXPECT_EQ(soonest.at("bdtPolicyId"), 1);
    EXPECT_EQ(soonest.at("ratingGroup"), own) << "the price is known before";
    EXPECT_EQ(soonest.at("maxDownlinkBandwidth"), 2'500'000);
    EXPECT_FALSE(bdt.contains("selectedPolicy"));
    const auto reference = bdt.at("referenceId").get<std::string>();
    const auto at = [&](const sbi_core::http2::ClientResponse& resp) {
        const auto location = resp.headers.find("location");
        return location == resp.headers.end()      ? std::string{}
               : location->second.starts_with('/') ? nef_base + location->second
                                                   : location->second;
    };
    EXPECT_EQ(call("PATCH", at(made), {{"selectedPolicy", 7}}).status, 400);
    const auto chosen = call("PATCH", at(made), {{"selectedPolicy", 1}});
    ASSERT_EQ(chosen.status, 200) << chosen.body;
    EXPECT_EQ(json::parse(chosen.body).at("selectedPolicy"), 1);

    sbi_core::OAuth2Client admin(nf_test::test_af_client(),
                                 std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                 nf_test::kTestAfInstanceId,
                                 "chf-admin",
                                 "CHF");
    const auto open = [&](const std::string& whose) -> json {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7784/chf-admin/v1/facts/" + whose;
        req.headers.emplace("authorization", "Bearer " + admin.get_bearer_token().value_or(""));
        const auto resp = client.send(req);
        const auto facts = json::parse(resp ? resp->body : "", nullptr, false);
        return facts.is_object() ? facts.value("window", json()) : json("no answer");
    };
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open(supi).is_null(); }, 10s)) << open(supi);
    const auto applying = nef_base + "/3gpp-applying-bdt-policy/v1/game-shop/subscriptions";
    EXPECT_EQ(
        call("POST", applying, {{"gpsi", "msisdn-1"}, {"bdtRefId", reference}, {"suppFeat", "0"}})
            .status,
        404)
        << "nobody has this number";
    EXPECT_EQ(call("POST", applying, {{"bdtRefId", reference}, {"suppFeat", "0"}}).status, 400);
    const auto applied =
        call("POST", applying, {{"gpsi", gpsi}, {"bdtRefId", reference}, {"suppFeat", "0"}});
    ASSERT_EQ(applied.status, 201) << applied.body;
    EXPECT_EQ(applied.body.find(supi), std::string::npos) << "an application sees no SUPI";
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open(supi) == true; }, 10s)) << open(supi);

    // Not for them any more; then the negotiation ends, and nothing of it is left at the NEF.
    EXPECT_EQ(call("DELETE", at(applied), nullptr).status, 204);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open(supi) == false; }, 10s)) << open(supi);
    EXPECT_EQ(call("DELETE", at(applied), nullptr).status, 404);
    EXPECT_EQ(call("PATCH", at(made), {{"selectedPolicy", 0}}).status, 200);
    EXPECT_EQ(call("DELETE", at(made), nullptr).status, 204);
    EXPECT_EQ(call("GET", at(made), nullptr).status, 404);
}
