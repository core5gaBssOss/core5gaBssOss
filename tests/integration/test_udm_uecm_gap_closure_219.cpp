// Drives nrf and udm as real, separate OS processes to exercise UDM's own Nudm_UECM NWDAF
// registration group (ADR-0219, docs/CAPABILITY_GAP_ANALYSIS.md's own UDM audit):
// NwdafRegistration/GetNwdafRegistration/NwdafDeregistration/UpdateNwdafRegistration -- over real
// TLS 1.3 + mTLS HTTP/2 with a real signed OAuth2 token, per TS29503_Nudm_UECM.yaml. Real, real
// spec finding exercised here: no individual GET operation exists for a single NWDAF registration
// at all -- only the collection GET (`/{ueId}/registrations/nwdaf-registrations`) is defined, so
// this test verifies PUT/PATCH/DELETE state changes through the collection GET, not an individual
// one.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

#include "TS26510_CommonData_grp.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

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
        "&scope=" + scope + "&targetNfType=UDM";
    auto resp = nf_test::send_token_request(req);
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

struct Duo {
    nf_test::SpawnedProcess nrf;
    nf_test::SpawnedProcess udm;
};

Duo spawn_nrf_udm() {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    nf_test::SpawnedProcess udm(UDM_PATH);
    return Duo{std::move(nrf), std::move(udm)};
}

} // namespace

TEST(UdmNwdafGapClosureIntegration, NwdafRegistrationFullLifecycle) {
    auto d = spawn_nrf_udm();
    auto client = make_client();
    const std::string ue_id = "imsi-999700000000001";
    const std::string nwdaf_registration_id = "nwdaf-reg-1";
    const std::string base_url =
        "https://127.0.0.1:7780/nudm-uecm/v1/" + ue_id + "/registrations/nwdaf-registrations";
    const std::string individual_url = base_url + "/" + nwdaf_registration_id;
    ASSERT_TRUE(wait_reachable(client, base_url, 200)) << "udm never became reachable";

    const std::string token = fetch_token(client, "nudm-uecm");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    sbi_core::http2::ClientRequest list_req;
    list_req.method = "GET";
    list_req.url = base_url;
    list_req.headers.emplace("authorization", "Bearer " + token);
    auto list_before_resp = client.send(list_req);
    ASSERT_TRUE(list_before_resp.has_value());
    EXPECT_EQ(list_before_resp->status, 404);

    sbi_gen::NwdafRegistration create_data{};
    create_data.nwdafInstanceId = "9c8a1e2e-1111-2222-3333-000000000001";
    sbi_gen::EventId analytics_id{};
    analytics_id.value = sbi_gen::EventId::NF_LOAD;
    create_data.analyticsIds = {analytics_id};

    sbi_core::http2::ClientRequest create_req;
    create_req.method = "PUT";
    create_req.url = individual_url;
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = json(create_data).dump();
    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    EXPECT_EQ(create_resp->status, 201) << create_resp->body;
    EXPECT_NE(create_resp->headers.find("location"), create_resp->headers.end());

    auto update_resp = client.send(create_req);
    ASSERT_TRUE(update_resp.has_value());
    EXPECT_EQ(update_resp->status, 200) << update_resp->body;

    auto list_resp = client.send(list_req);
    ASSERT_TRUE(list_resp.has_value());
    EXPECT_EQ(list_resp->status, 200) << list_resp->body;
    if (list_resp->status == 200) {
        auto arr = json::parse(list_resp->body);
        ASSERT_EQ(arr.size(), 1u);
        EXPECT_EQ(arr.at(0).at("nwdafInstanceId").get<std::string>(),
                  "9c8a1e2e-1111-2222-3333-000000000001");
    }

    json patch_body;
    patch_body["nwdafInstanceId"] = "9c8a1e2e-1111-2222-3333-000000000001";
    patch_body["nwdafSetId"] = "setxyz.set.5gc.mnc012.mcc345";

    sbi_core::http2::ClientRequest patch_req;
    patch_req.method = "PATCH";
    patch_req.url = individual_url;
    patch_req.headers.emplace("content-type", "application/merge-patch+json");
    patch_req.headers.emplace("authorization", "Bearer " + token);
    patch_req.body = patch_body.dump();
    auto patch_resp = client.send(patch_req);
    ASSERT_TRUE(patch_resp.has_value());
    EXPECT_EQ(patch_resp->status, 204) << patch_resp->body;

    auto list_after_patch_resp = client.send(list_req);
    ASSERT_TRUE(list_after_patch_resp.has_value());
    EXPECT_EQ(list_after_patch_resp->status, 200);
    if (list_after_patch_resp->status == 200) {
        auto arr = json::parse(list_after_patch_resp->body);
        ASSERT_EQ(arr.size(), 1u);
        EXPECT_EQ(arr.at(0).at("nwdafSetId").get<std::string>(), "setxyz.set.5gc.mnc012.mcc345");
    }

    sbi_core::http2::ClientRequest delete_req;
    delete_req.method = "DELETE";
    delete_req.url = individual_url;
    delete_req.headers.emplace("authorization", "Bearer " + token);
    auto delete_resp = client.send(delete_req);
    ASSERT_TRUE(delete_resp.has_value());
    EXPECT_EQ(delete_resp->status, 204);

    auto list_after_delete_resp = client.send(list_req);
    ASSERT_TRUE(list_after_delete_resp.has_value());
    EXPECT_EQ(list_after_delete_resp->status, 404);

    auto delete_again_resp = client.send(delete_req);
    ASSERT_TRUE(delete_again_resp.has_value());
    EXPECT_EQ(delete_again_resp->status, 404);
}
