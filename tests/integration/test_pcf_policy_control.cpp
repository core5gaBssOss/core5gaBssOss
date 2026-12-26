// Drives nrf and pcf as real, separate OS processes to exercise pcf's Npcf_AMPolicyControl and
// Npcf_SMPolicyControl surfaces (docs/DECISIONS.md ADR-0028) over real TLS 1.3 + mTLS HTTP/2 with
// a real signed OAuth2 token. PCF is standalone this turn (not yet called by AMF/SMF), so this
// test plays the AMF/SMF role directly, same as every other NF's own integration test before its
// callers existed.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <csignal>
#include <memory>
#include <mutex>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "location_path.hpp"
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

} // namespace

TEST(PcfIntegration, AmPolicyAssociationFullLifecycle) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-am-policy-control");
    ASSERT_FALSE(token.empty()) << "failed to obtain OAuth2 token from nrf";

    sbi_gen::PolicyAssociationRequest_Npcf_AMPolicyControl create_data{};
    create_data.notificationUri = "https://example.com/am-policy-notify";
    create_data.supi = "imsi-999700000000001";
    create_data.suppFeat = "";

    sbi_core::http2::ClientRequest create_req;
    create_req.method = "POST";
    create_req.url = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies";
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = json(create_data).dump();

    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    ASSERT_EQ(create_resp->status, 201);
    const auto location_it = create_resp->headers.find("location");
    ASSERT_NE(location_it, create_resp->headers.end());
    const std::string pol_asso_url =
        "https://127.0.0.1:7783" + nf_test::location_path(location_it->second);

    const auto created =
        json::parse(create_resp->body).get<sbi_gen::PolicyAssociation_Npcf_AMPolicyControl>();
    ASSERT_TRUE(created.request.has_value());
    EXPECT_EQ(created.request->supi, create_data.supi);
    ASSERT_TRUE(
        created.ueAmbr.has_value()); // PCF's default session AMBR, request didn't supply one

    sbi_core::http2::ClientRequest get_req;
    get_req.method = "GET";
    get_req.url = pol_asso_url;
    get_req.headers.emplace("authorization", "Bearer " + token);
    auto get_resp = client.send(get_req);
    ASSERT_TRUE(get_resp.has_value());
    EXPECT_EQ(get_resp->status, 200);

    // ReportObservedEventTriggersForIndividualAMPolicyAssociation: report a trigger, get an
    // updated ueAmbr back.
    sbi_gen::PolicyAssociationUpdateRequest_Npcf_AMPolicyControl update_data{};
    sbi_gen::RequestTrigger_Npcf_AMPolicyControl trigger{};
    trigger.value = "RFSP_CH";
    update_data.triggers = std::vector<sbi_gen::RequestTrigger_Npcf_AMPolicyControl>{trigger};
    sbi_gen::Ambr new_ambr{};
    new_ambr.uplink = "500 Mbps";
    new_ambr.downlink = "500 Mbps";
    update_data.ueAmbr = new_ambr;

    sbi_core::http2::ClientRequest update_req;
    update_req.method = "POST";
    update_req.url = pol_asso_url + "/update";
    update_req.headers.emplace("content-type", "application/json");
    update_req.headers.emplace("authorization", "Bearer " + token);
    update_req.body = json(update_data).dump();
    auto update_resp = client.send(update_req);
    ASSERT_TRUE(update_resp.has_value());
    EXPECT_EQ(update_resp->status, 200);
    const auto update_result =
        json::parse(update_resp->body).get<sbi_gen::PolicyUpdate_Npcf_AMPolicyControl>();
    ASSERT_TRUE(update_result.ueAmbr.has_value());
    EXPECT_EQ(update_result.ueAmbr->uplink, "500 Mbps");
    // ADR-0918: "Request Triggers that the PCF subscribes" (TS29507_Npcf_AMPolicyControl.yaml), not
    // the one that was reported.
    EXPECT_FALSE(update_result.triggers.has_value());

    // Confirm the update is really persisted, not just echoed.
    auto get_after_update = client.send(get_req);
    ASSERT_TRUE(get_after_update.has_value());
    const auto after_update =
        json::parse(get_after_update->body).get<sbi_gen::PolicyAssociation_Npcf_AMPolicyControl>();
    ASSERT_TRUE(after_update.ueAmbr.has_value());
    EXPECT_EQ(after_update.ueAmbr->uplink, "500 Mbps");

    sbi_core::http2::ClientRequest delete_req;
    delete_req.method = "DELETE";
    delete_req.url = pol_asso_url;
    delete_req.headers.emplace("authorization", "Bearer " + token);
    auto delete_resp = client.send(delete_req);
    ASSERT_TRUE(delete_resp.has_value());
    EXPECT_EQ(delete_resp->status, 204);

    auto get_again = client.send(get_req);
    ASSERT_TRUE(get_again.has_value());
    EXPECT_EQ(get_again->status, 404);
    EXPECT_EQ(json::parse(get_again->body).value("cause", ""), "POLICY_ASSOCIATION_NOT_FOUND");

    auto delete_again = client.send(delete_req);
    ASSERT_TRUE(delete_again.has_value());
    EXPECT_EQ(delete_again->status, 404);
    EXPECT_EQ(json::parse(delete_again->body).value("cause", ""), "POLICY_ASSOCIATION_NOT_FOUND");
}

TEST(PcfIntegration, SmPolicyFullLifecycleUsesRequestSuppliedDefaults) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-smpolicycontrol");
    ASSERT_FALSE(token.empty());

    sbi_gen::SmPolicyContextData create_data{};
    create_data.supi = "imsi-999700000000001";
    create_data.pduSessionId = 5;
    create_data.pduSessionType.value = sbi_gen::PduSessionType::IPV4;
    create_data.dnn = "internet";
    create_data.notificationUri = "https://example.com/sm-policy-notify";
    create_data.sliceInfo.sst = 1;
    // Request supplies its own subscribed session AMBR/QoS -- the decision should reflect these,
    // not PCF's fixed defaults (see nfs/pcf/src/main.cpp's build_default_decision).
    sbi_gen::Ambr subs_ambr{};
    subs_ambr.uplink = "200 Mbps";
    subs_ambr.downlink = "100 Mbps";
    create_data.subsSessAmbr = subs_ambr;
    sbi_gen::SubscribedDefaultQos subs_qos{};
    subs_qos.n5qi = 6;
    sbi_gen::Arp arp{};
    arp.priorityLevel = 3;
    arp.preemptCap.value = sbi_gen::PreemptionCapability::MAY_PREEMPT;
    arp.preemptVuln.value = sbi_gen::PreemptionVulnerability::PREEMPTABLE;
    subs_qos.arp = arp;
    create_data.subsDefQos = subs_qos;

    sbi_core::http2::ClientRequest create_req;
    create_req.method = "POST";
    create_req.url = "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies";
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = json(create_data).dump();

    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    ASSERT_EQ(create_resp->status, 201);
    const auto location_it = create_resp->headers.find("location");
    ASSERT_NE(location_it, create_resp->headers.end());
    const std::string sm_policy_url =
        "https://127.0.0.1:7783" + nf_test::location_path(location_it->second);

    const auto decision = json::parse(create_resp->body).get<sbi_gen::SmPolicyDecision>();
    ASSERT_TRUE(decision.sessRules.has_value());
    ASSERT_TRUE(decision.sessRules->contains("default"));
    const auto session_rule = (*decision.sessRules)["default"].get<sbi_gen::SessionRule>();
    ASSERT_TRUE(session_rule.authSessAmbr.has_value());
    EXPECT_EQ(session_rule.authSessAmbr->uplink, "200 Mbps");
    EXPECT_EQ(session_rule.authSessAmbr->downlink, "100 Mbps");
    ASSERT_TRUE(session_rule.authDefQos.has_value());
    ASSERT_TRUE(session_rule.authDefQos->n5qi.has_value());
    EXPECT_EQ(*session_rule.authDefQos->n5qi, 6);

    // GetSMPolicy returns {context, policy} together.
    sbi_core::http2::ClientRequest get_req;
    get_req.method = "GET";
    get_req.url = sm_policy_url;
    get_req.headers.emplace("authorization", "Bearer " + token);
    auto get_resp = client.send(get_req);
    ASSERT_TRUE(get_resp.has_value());
    EXPECT_EQ(get_resp->status, 200);
    const auto control = json::parse(get_resp->body).get<sbi_gen::SmPolicyControl>();
    EXPECT_EQ(control.context.supi, create_data.supi);
    EXPECT_EQ(control.context.dnn, create_data.dnn);

    // UpdateSMPolicy.
    sbi_core::http2::ClientRequest update_req;
    update_req.method = "POST";
    update_req.url = sm_policy_url + "/update";
    update_req.headers.emplace("content-type", "application/json");
    update_req.headers.emplace("authorization", "Bearer " + token);
    update_req.body = json{{"repPolicyCtrlReqTriggers", json::array()}}.dump();
    auto update_resp = client.send(update_req);
    ASSERT_TRUE(update_resp.has_value());
    EXPECT_EQ(update_resp->status, 200);
    const auto updated_decision = json::parse(update_resp->body).get<sbi_gen::SmPolicyDecision>();
    ASSERT_TRUE(updated_decision.sessRules.has_value());
    ASSERT_TRUE(updated_decision.sessRules->contains("default"));

    // DeleteSMPolicy.
    sbi_core::http2::ClientRequest delete_req;
    delete_req.method = "POST";
    delete_req.url = sm_policy_url + "/delete";
    delete_req.headers.emplace("content-type", "application/json");
    delete_req.headers.emplace("authorization", "Bearer " + token);
    delete_req.body = json::object().dump();
    auto delete_resp = client.send(delete_req);
    ASSERT_TRUE(delete_resp.has_value());
    EXPECT_EQ(delete_resp->status, 204);

    auto get_again = client.send(get_req);
    ASSERT_TRUE(get_again.has_value());
    EXPECT_EQ(get_again->status, 404);
    EXPECT_EQ(json::parse(get_again->body).value("cause", ""), "POLICY_ASSOCIATION_NOT_FOUND");

    auto delete_again = client.send(delete_req);
    ASSERT_TRUE(delete_again.has_value());
    EXPECT_EQ(delete_again->status, 404);
    EXPECT_EQ(json::parse(delete_again->body).value("cause", ""), "POLICY_ASSOCIATION_NOT_FOUND");
}

TEST(PcfIntegration, SmPolicyWithoutSubscribedDefaultsUsesFixedFallback) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-smpolicycontrol");
    ASSERT_FALSE(token.empty());

    sbi_gen::SmPolicyContextData create_data{};
    create_data.supi = "imsi-999700000000002";
    create_data.pduSessionId = 7;
    create_data.pduSessionType.value = sbi_gen::PduSessionType::IPV4V6;
    create_data.dnn = "internet";
    create_data.notificationUri = "https://example.com/sm-policy-notify";
    create_data.sliceInfo.sst = 1;
    // No subsSessAmbr/subsDefQos supplied -- decision must fall back to PCF's fixed defaults.

    sbi_core::http2::ClientRequest create_req;
    create_req.method = "POST";
    create_req.url = "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies";
    create_req.headers.emplace("content-type", "application/json");
    create_req.headers.emplace("authorization", "Bearer " + token);
    create_req.body = json(create_data).dump();

    auto create_resp = client.send(create_req);
    ASSERT_TRUE(create_resp.has_value());
    ASSERT_EQ(create_resp->status, 201);
    const auto decision = json::parse(create_resp->body).get<sbi_gen::SmPolicyDecision>();
    ASSERT_TRUE(decision.sessRules.has_value());
    const auto session_rule = (*decision.sessRules)["default"].get<sbi_gen::SessionRule>();
    ASSERT_TRUE(session_rule.authSessAmbr.has_value());
    EXPECT_EQ(session_rule.authSessAmbr->uplink, "1 Gbps");
    ASSERT_TRUE(session_rule.authDefQos.has_value());
    ASSERT_TRUE(session_rule.authDefQos->n5qi.has_value());
    EXPECT_EQ(*session_rule.authDefQos->n5qi, 9);
}

TEST(PcfIntegration, MissingResourceIs404AndTamperedTokenIs401) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50))
        << "pcf never became reachable";

    const std::string token = fetch_token(client, "npcf-am-policy-control");
    ASSERT_FALSE(token.empty());

    sbi_core::http2::ClientRequest get_req;
    get_req.method = "GET";
    get_req.url = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent";
    get_req.headers.emplace("authorization", "Bearer " + token);
    auto get_resp = client.send(get_req);
    ASSERT_TRUE(get_resp.has_value());
    EXPECT_EQ(get_resp->status, 404);
    EXPECT_EQ(json::parse(get_resp->body).value("cause", ""), "POLICY_ASSOCIATION_NOT_FOUND");

    // TS 29.514 table 5.7.3-1: an unknown Individual Application Session Context (ADR-0587).
    const std::string pa_token = fetch_token(client, "npcf-policyauthorization");
    ASSERT_FALSE(pa_token.empty());
    sbi_core::http2::ClientRequest app_req;
    app_req.method = "GET";
    app_req.url = "https://127.0.0.1:7783/npcf-policyauthorization/v1/app-sessions/nonexistent";
    app_req.headers.emplace("authorization", "Bearer " + pa_token);
    auto app_resp = client.send(app_req);
    ASSERT_TRUE(app_resp.has_value());
    EXPECT_EQ(app_resp->status, 404);
    EXPECT_EQ(json::parse(app_resp->body).value("cause", ""),
              "APPLICATION_SESSION_CONTEXT_NOT_FOUND");

    sbi_core::http2::ClientRequest tampered_req = get_req;
    tampered_req.headers.erase("authorization");
    tampered_req.headers.emplace("authorization", "Bearer " + token + "tampered");
    auto tampered_resp = client.send(tampered_req);
    ASSERT_TRUE(tampered_resp.has_value());
    EXPECT_EQ(tampered_resp->status, 401);
}

// ADR-0745 phase 1: an SM policy for DNN "ims" carries the configured voice PCC rule, its QoS
// decision (5QI 1) and its charging decision (its own rating group) -- TS 29.512 4.2.2, shapes
// from TS29512_Npcf_SMPolicyControl.yaml -- and one for "internet" carries none.
TEST(PcfIntegration, ImsSmPolicyCarriesTheConfiguredVoicePccRule) {
    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50))
        << "pcf never became reachable";
    const std::string token = fetch_token(client, "npcf-smpolicycontrol");
    ASSERT_FALSE(token.empty());

    const auto create = [&](const std::string& dnn, int session_id) {
        sbi_gen::SmPolicyContextData data{};
        data.supi = "imsi-999700000000003";
        data.pduSessionId = session_id;
        data.pduSessionType.value = sbi_gen::PduSessionType::IPV4;
        data.dnn = dnn;
        data.notificationUri = "https://example.com/sm-policy-notify";
        data.sliceInfo.sst = 1;
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies";
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace("authorization", "Bearer " + token);
        req.body = json(data).dump();
        return client.send(req);
    };

    auto ims = create("ims", 8);
    ASSERT_TRUE(ims.has_value());
    ASSERT_EQ(ims->status, 201) << ims->body;
    const auto decision = json::parse(ims->body).get<sbi_gen::SmPolicyDecision>();
    ASSERT_TRUE(decision.pccRules.has_value());
    const auto rule = decision.pccRules->at("ims-voice-media").get<sbi_gen::PccRule>();
    ASSERT_TRUE(rule.flowInfos.has_value());
    ASSERT_FALSE(rule.flowInfos->empty());
    EXPECT_TRUE(rule.flowInfos->front().flowDescription.has_value());
    ASSERT_TRUE(rule.refQosData.has_value());
    ASSERT_TRUE(rule.refChgData.has_value());
    ASSERT_TRUE(decision.qosDecs.has_value());
    EXPECT_EQ(decision.qosDecs->at(rule.refQosData->front()).at("5qi"), 1);
    ASSERT_TRUE(decision.chgDecs.has_value());
    const auto chg = decision.chgDecs->at(rule.refChgData->front()).get<sbi_gen::ChargingData>();
    ASSERT_TRUE(chg.ratingGroup.has_value());
    EXPECT_NE(*chg.ratingGroup, 1u) << "voice must not share the data rating group";
    ASSERT_TRUE(decision.sessRules.has_value()) << "the default session rule stays";

    auto internet = create("internet", 9);
    ASSERT_TRUE(internet.has_value());
    ASSERT_EQ(internet->status, 201);
    const auto plain = json::parse(internet->body).get<sbi_gen::SmPolicyDecision>();
    EXPECT_FALSE(plain.pccRules.has_value());
}

// ADR-0837, TS 23.502 4.16.5.2: a call's PCC rules follow its AF session. Two calls on one PDU
// session, one changes its port and then ends; a scripted SMF takes the notifications.
TEST(PcfIntegration, PccRulesFollowTheAfSessionThroughChangeAndDelete) {
    boost::asio::io_context smf_ioc;
    sbi_core::http2::Server smf(smf_ioc,
                                "127.0.0.1",
                                7779,
                                sbi_core::http2::TlsConfig{
                                    .cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                    .key_path = CERTS_DIR "/hello-nf/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {},
                                });
    std::mutex mutex;
    std::vector<json> updates;
    smf.add_route("POST", "/policy/update", [&](const sbi_core::http2::Request& req) {
        std::lock_guard lock(mutex);
        updates.push_back(json::parse(req.body).at("smPolicyDecision"));
        sbi_core::http2::Response resp;
        resp.status = 204;
        return resp;
    });
    smf.start();
    std::jthread smf_thread([&smf_ioc] { smf_ioc.run(); });
    const auto stop = std::unique_ptr<boost::asio::io_context, void (*)(boost::asio::io_context*)>(
        &smf_ioc, [](boost::asio::io_context* ioc) { ioc->stop(); });
    const auto received = [&] {
        std::lock_guard lock(mutex);
        return updates;
    };

    auto d = spawn_all();
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(
        client, "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent", 50));
    const auto sm_token = fetch_token(client, "npcf-smpolicycontrol");
    const auto af_token = fetch_token(client, "npcf-policyauthorization");
    ASSERT_FALSE(sm_token.empty());
    ASSERT_FALSE(af_token.empty());
    const auto send = [&client](const std::string& method,
                                const std::string& path,
                                const std::string& token,
                                const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = "https://127.0.0.1:7783" + path;
        req.headers.emplace("content-type",
                            method == "PATCH" ? "application/merge-patch+json"
                                              : "application/json");
        req.headers.emplace("authorization", "Bearer " + token);
        req.body = body.dump();
        return client.send(req);
    };

    sbi_gen::SmPolicyContextData data{};
    data.supi = "imsi-999700000000004";
    data.pduSessionId = 8;
    data.pduSessionType.value = sbi_gen::PduSessionType::IPV4;
    data.dnn = "ims";
    data.notificationUri = "https://127.0.0.1:7779/policy";
    data.sliceInfo.sst = 1;
    data.ipv4Address = "10.45.0.7";
    const auto policy = send("POST", "/npcf-smpolicycontrol/v1/sm-policies", sm_token, json(data));
    ASSERT_TRUE(policy.has_value());
    ASSERT_EQ(policy->status, 201) << policy->body;

    const auto media = [](int port) {
        return json{{"1",
                     {{"medCompN", 1},
                      {"medType", "AUDIO"},
                      {"medSubComps",
                       {{"1",
                         {{"fNum", 1},
                          {"fDescs",
                           {"permit out 17 from 192.0.2.10 " + std::to_string(port) +
                            " to 10.45.0.7 50000"}}}}}}}}};
    };
    const std::string app_sessions = "/npcf-policyauthorization/v1/app-sessions";
    const auto call = [&](int port) {
        const auto resp = send("POST",
                               app_sessions,
                               af_token,
                               json{{"ascReqData",
                                     {{"ueIpv4", "10.45.0.7"},
                                      {"dnn", "ims"},
                                      {"notifUri", "https://127.0.0.1:7779/af"},
                                      {"suppFeat", "0"},
                                      {"medComponents", media(port)}}}});
        EXPECT_TRUE(resp.has_value() && resp->status == 201) << (resp ? resp->body : resp.error());
        const auto location = resp->headers.find("location")->second;
        return location.substr(location.rfind('/') + 1);
    };
    const auto first = call(49000);
    const auto second = call(49100);
    const auto first_rule = "af-" + first + "-1";
    ASSERT_EQ(received().size(), 2U);
    EXPECT_EQ(received()[0].at("pccRules").at(first_rule).at("precedence"), 20);
    EXPECT_EQ(received()[1].at("pccRules").at("af-" + second + "-1").at("precedence"), 21)
        << "the UE takes two QoS rules with one precedence as an error (TS 24.501 6.3.2.4)";

    const auto patch = send("PATCH",
                            app_sessions + "/" + first,
                            af_token,
                            json{{"ascReqData", {{"medComponents", media(49002)}}}});
    ASSERT_TRUE(patch.has_value());
    EXPECT_EQ(patch->status, 200) << patch->body;
    ASSERT_EQ(received().size(), 3U);
    const auto changed = received()[2].at("pccRules").at(first_rule);
    EXPECT_EQ(changed.at("precedence"), 20);
    EXPECT_EQ(changed.at("flowInfos")[0].at("flowDescription"),
              "permit out 17 from 192.0.2.10 49002 to assigned 50000");

    const auto ended =
        send("POST", app_sessions + "/" + first + "/delete", af_token, json::object());
    ASSERT_TRUE(ended.has_value());
    EXPECT_EQ(ended->status, 204);
    ASSERT_EQ(received().size(), 4U);
    EXPECT_EQ(received()[3].at("pccRules"), (json{{first_rule, nullptr}}))
        << "only this call's rule goes";
}
