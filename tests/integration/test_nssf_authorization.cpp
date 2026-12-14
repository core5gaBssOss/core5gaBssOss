// ADR-0499 phase 4: the NSSF enforces access tokens (oauth2_required, default true) on
// Nnssf_NSSelection and Nnssf_NSSAIAvailability (TS29531_Nnssf_NSSelection.yaml /
// _NSSAIAvailability.yaml). Real nrf + nssf processes.

#include "sbi_core/uri.hpp"

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(NssfAuthorization, BothServicesNeedATokenForTheNssfAndTheirOwnScope) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    ASSERT_GT(nssf.pid(), 0) << "failed to fork nssf";

    // An empty body: once authorized, the handler's own validation answers 400.
    nf_test::expect_oauth2_enforced({
        .method = "POST",
        .url = "https://127.0.0.1:7801/nnssf-nssaiavailability/v1/nssai-availability/subscriptions",
        .body = "{}",
        .scope = "nnssf-nssaiavailability",
        .nf_type = "NSSF",
        .other_scope = "nnssf-nsselection",
        .authorized_status = 400,
    });
    // No query parameters: once authorized, the handler answers 400 (nf-type/nf-id are required).
    nf_test::expect_oauth2_enforced({
        .method = "GET",
        .url = "https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information",
        .scope = "nnssf-nsselection",
        .nf_type = "NSSF",
        .other_scope = "nnssf-nssaiavailability",
        .authorized_status = 400,
    });
}

// ADR-0592: DELETE of the NSSAI availability of an nfId the NSSF holds nothing for answers 404
// with cause RESOURCE_NOT_FOUND (TS 29.531 table 6.2.3.2.3.3-2, table 6.2.7.3-1).
TEST(NssfAuthorization, NssaiAvailabilityDeleteOfUnknownNfIdIs404ResourceNotFound) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    ASSERT_GT(nssf.pid(), 0) << "failed to fork nssf";

    const nf_test::EnforcedRoute route{
        .method = "DELETE",
        .url = "https://127.0.0.1:7801/nnssf-nssaiavailability/v1/nssai-availability/"
               "00000000-0000-4000-8000-0000000000aa",
        .scope = "nnssf-nssaiavailability",
        .nf_type = "NSSF",
    };
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientResponse resp;
    for (int attempt = 0; attempt < 100 && resp.status == 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        resp = nf_test::send_to(client, route, "");
    }
    const auto token = nf_test::oauth2_test_token(client, route.scope, route.nf_type);
    resp = nf_test::send_to(client, route, token);
    ASSERT_EQ(resp.status, 404) << resp.body;
    EXPECT_EQ(nlohmann::json::parse(resp.body).value("cause", std::string()), "RESOURCE_NOT_FOUND");
}

// ADR-0640, against real nrf + nssf: an AMF's NSSAIAvailabilityPut says TA 000001 supports only
// SST 1, so a PDU-session selection for SST 2 in that TA answers 403 SNSSAI_NOT_SUPPORTED (TS
// 29.531 5.2.2.2.3 step 2b), not 200. SST 1 answers 200 with nsiInformation (step 2a).
TEST(NssfAuthorization, NsSelectionConsultsNssaiAvailabilityAndAnswers403WhenNoSlice) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    ASSERT_GT(nssf.pid(), 0) << "failed to fork nssf";

    const nlohmann::json tai = {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}};
    const nf_test::EnforcedRoute put{
        .method = "PUT",
        .url = "https://127.0.0.1:7801/nnssf-nssaiavailability/v1/nssai-availability/"
               "00000000-0000-4000-8000-0000000000ab",
        .body = nlohmann::json{{"supportedNssaiAvailabilityData",
                                nlohmann::json::array({{{"tai", tai},
                                                        {"supportedSnssaiList",
                                                         nlohmann::json::array({{{"sst", 1}}})}}})}}
                    .dump(),
        .scope = "nnssf-nssaiavailability",
        .nf_type = "NSSF",
    };
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientResponse resp;
    for (int attempt = 0; attempt < 100 && resp.status == 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        resp = nf_test::send_to(client, put, "");
    }
    resp =
        nf_test::send_to(client, put, nf_test::oauth2_test_token(client, put.scope, put.nf_type));
    ASSERT_EQ(resp.status, 200) << resp.body;

    const auto selection = [&](int sst) {
        const std::string pdu =
            nlohmann::json{{"sNssai", {{"sst", sst}}}, {"roamingIndication", "NON_ROAMING"}}.dump();
        return nf_test::EnforcedRoute{
            .method = "GET",
            .url = "https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information"
                   "?nf-type=AMF&nf-id=00000000-0000-4000-8000-0000000000ab"
                   "&slice-info-request-for-pdu-session=" +
                   sbi_core::uri::encode_query_value(pdu) +
                   "&tai=" + sbi_core::uri::encode_query_value(tai.dump()),
            .scope = "nnssf-nsselection",
            .nf_type = "NSSF",
        };
    };
    const auto sel_token = nf_test::oauth2_test_token(client, "nnssf-nsselection", "NSSF");

    resp = nf_test::send_to(client, selection(2), sel_token);
    ASSERT_EQ(resp.status, 403) << resp.body;
    EXPECT_EQ(nlohmann::json::parse(resp.body).value("cause", std::string()),
              "SNSSAI_NOT_SUPPORTED");

    resp = nf_test::send_to(client, selection(1), sel_token);
    ASSERT_EQ(resp.status, 200) << resp.body;
    const auto body = nlohmann::json::parse(resp.body);
    ASSERT_TRUE(body.contains("nsiInformation")) << resp.body;
    EXPECT_TRUE(body["nsiInformation"].contains("nrfId"));
}

// ADR-0802, against real nrf + nssf: NSSAIAvailabilityPatch on an existing nfId with a JSON Patch
// that cannot be applied (a "replace" of a member that does not exist, RFC 6902 4.3) answers 400
// INVALID_MSG_FORMAT, not 404; an unknown nfId stays 404 RESOURCE_NOT_FOUND (TS 29.531 table
// 6.2.7.3-1), and an appliable patch answers 200.
TEST(NssfAuthorization, AnUnappliablePatchIsInvalidMsgFormatAndAnUnknownNfIdIsNotFound) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    ASSERT_GT(nssf.pid(), 0) << "failed to fork nssf";

    const std::string base =
        "https://127.0.0.1:7801/nnssf-nssaiavailability/v1/nssai-availability/";
    const std::string nf_id = "00000000-0000-4000-8000-0000000000ac";
    const nlohmann::json tai = {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}};
    const auto route = [&](const std::string& method, const std::string& id, nlohmann::json body) {
        return nf_test::EnforcedRoute{
            .method = method,
            .url = base + id,
            .body = body.dump(),
            .scope = "nnssf-nssaiavailability",
            .nf_type = "NSSF",
        };
    };
    const auto put = route(
        "PUT",
        nf_id,
        {{"supportedNssaiAvailabilityData",
          nlohmann::json::array(
              {{{"tai", tai}, {"supportedSnssaiList", nlohmann::json::array({{{"sst", 1}}})}}})}});
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientResponse resp;
    for (int attempt = 0; attempt < 100 && resp.status == 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        resp = nf_test::send_to(client, put, "");
    }
    const auto token = nf_test::oauth2_test_token(client, put.scope, put.nf_type);
    resp = nf_test::send_to(client, put, token);
    ASSERT_EQ(resp.status, 200) << resp.body;

    const auto unappliable =
        nlohmann::json::array({{{"op", "replace"}, {"path", "/doesNotExist"}, {"value", 1}}});
    resp = nf_test::send_to(client, route("PATCH", nf_id, unappliable), token);
    ASSERT_EQ(resp.status, 400) << resp.body;
    EXPECT_EQ(nlohmann::json::parse(resp.body).value("cause", std::string()), "INVALID_MSG_FORMAT");

    resp = nf_test::send_to(
        client, route("PATCH", "00000000-0000-4000-8000-0000000000ad", unappliable), token);
    ASSERT_EQ(resp.status, 404) << resp.body;
    EXPECT_EQ(nlohmann::json::parse(resp.body).value("cause", std::string()), "RESOURCE_NOT_FOUND");

    const auto appliable = nlohmann::json::array(
        {{{"op", "replace"},
          {"path", "/supportedNssaiAvailabilityData/0/supportedSnssaiList/0/sst"},
          {"value", 2}}});
    resp = nf_test::send_to(client, route("PATCH", nf_id, appliable), token);
    ASSERT_EQ(resp.status, 200) << resp.body;
}
