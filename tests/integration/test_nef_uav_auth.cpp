// ADR-0798: the NEF's UUAA mapping between Nnef_Authentication (TS29256) and Naf_Authentication
// (TS29255). Pure logic. JSON attribute names are checked against the two YAMLs.
#include <nlohmann/json.hpp>

#include "uav_auth.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

sbi_gen::UAVAuthInfo_Nnef_Authentication nnef_info() {
    return json{
        {"gpsi", "msisdn-447700900123"},
        {"serviceLevelId", "caa-uav-0001"},
        {"nfType", "AMF"},
        {"authServerAddress", "uss.example.test"},
        {"authNotificationURI", "https://amf.example/notify"},
        {"pei", "imei-490154203237518"},
        {"dnn", "uas.example"},
        {"authContainer",
         json::array({{{"authMsgType", "AQ=="}, {"authMsgPayload", {{"contentId", "aa1"}}}}})}}
        .get<sbi_gen::UAVAuthInfo_Nnef_Authentication>();
}

} // namespace

TEST(NefUavAuth, UssRequestCarriesOnlyTs29255Attributes) {
    const json out =
        nef::uav::to_uss_request(nnef_info(), "https://nef/nnef-callback/v1/uav-auth-notify", "c1");
    EXPECT_EQ(out.at("gpsi"), "msisdn-447700900123");
    EXPECT_EQ(out.at("serviceLevelId"), "caa-uav-0001");
    EXPECT_EQ(out.at("notifyUri"), "https://nef/nnef-callback/v1/uav-auth-notify");
    EXPECT_EQ(out.at("notifyCorrId"), "c1");
    EXPECT_EQ(out.at("pei"), "imei-490154203237518");
    EXPECT_EQ(out.at("authContainer")[0].at("authMsgPayload").at("contentId"), "aa1");
    // The octet of TS 24.501 9.11.2.15 (TS 29.256) and its name (TS 29.255).
    EXPECT_EQ(out.at("authContainer")[0].at("authMsgType"), "UUAA");
    for (const char* k :
         {"authServerAddress", "authNotificationURI", "nfType", "dnn", "sNssai", "ueLocInfo"}) {
        EXPECT_FALSE(out.contains(k)) << k << " is not a TS29255 UAVAuthInfo attribute";
    }
}

TEST(NefUavAuth, FinalResultComesFromTheAuthContainerOrTheDeprecatedAttribute) {
    auto r = json{{"gpsi", "g"},
                  {"authContainer", json::array({{{"authMsgPayload", {{"contentId", "u1"}}}}})}}
                 .get<sbi_gen::UAVAuthResponse_Naf_Authentication>();
    EXPECT_FALSE(nef::uav::final_auth_result(r).has_value()) << "intermediate";
    r = json{{"authContainer", json::array({{{"authResult", "AUTH_SUCCESS"}}})}}
            .get<sbi_gen::UAVAuthResponse_Naf_Authentication>();
    EXPECT_EQ(nef::uav::final_auth_result(r).value_or(""), "AUTH_SUCCESS");
    r = json{{"authResult", "AUTH_FAIL"}}.get<sbi_gen::UAVAuthResponse_Naf_Authentication>();
    EXPECT_EQ(nef::uav::final_auth_result(r).value_or(""), "AUTH_FAIL");
}

TEST(NefUavAuth, ConsumerResponseDropsUnmappableAttributes) {
    const auto uss = json{{"gpsi", "msisdn-447700900123"},
                          {"serviceLevelId", "caa-uav-0001"},
                          {"authSessAmbr", "10 Mbps"},
                          {"authProfIndex", "p1"},
                          {"authContainer",
                           json::array({{{"authMsgType", "UUAA"},
                                         {"authMsgPayload", {{"contentId", "u2"}}},
                                         {"authResult", "AUTH_SUCCESS"}}})}}
                         .get<sbi_gen::UAVAuthResponse_Naf_Authentication>();
    const json out =
        nef::uav::to_consumer_response(uss, "msisdn-447700900123", "caa-uav-0001", "c1");
    EXPECT_EQ(out.at("notifyCorrId"), "c1");
    EXPECT_EQ(out.at("authProfIndex"), "p1");
    EXPECT_EQ(out.at("authContainer")[0].at("authResult"), "AUTH_SUCCESS");
    EXPECT_EQ(out.at("authContainer")[0].at("authMsgType"), "AQ==");
    // BitRate (TS 29.255) vs Ambr {uplink, downlink} (TS 29.256): no mapping -- not carried.
    EXPECT_FALSE(out.contains("authSessAmbr"));
}

TEST(NefUavAuth, NotifyTypeMapsToNotifType) {
    EXPECT_EQ(nef::uav::to_notif_type("REAUTHENTICATE").value_or(""), "REAUTH");
    EXPECT_EQ(nef::uav::to_notif_type("REAUTHORIZE").value_or(""), "UPDATEAUTH");
    EXPECT_EQ(nef::uav::to_notif_type("REVOKE").value_or(""), "REVOKE");
    EXPECT_FALSE(nef::uav::to_notif_type("SOMETHING_ELSE").has_value());
    const auto n = json{{"gpsi", "g"},
                        {"serviceLevelId", "s"},
                        {"notifyCorrId", "the-uss-copy"},
                        {"notifyType", "REAUTHENTICATE"}}
                       .get<sbi_gen::ReauthRevokeNotify>();
    const json out = *nef::uav::to_auth_notification(n, "c1");
    EXPECT_EQ(out.at("notifType"), "REAUTH");
    EXPECT_EQ(out.at("notifyCorrId"), "c1");
}

TEST(NefUavAuth, UssResolutionPrefersTheNamedUssAndNeverSubstitutesAnother) {
    nef::uav::UssRouting routing{{{"uss.example.test", "https://uss:1"}}, "https://default:1"};
    EXPECT_EQ(nef::uav::resolve_uss(routing, "uss.example.test", std::nullopt).value_or(""),
              "https://uss:1");
    EXPECT_FALSE(nef::uav::resolve_uss(routing, "other.example", std::nullopt).has_value());
    EXPECT_EQ(nef::uav::resolve_uss(routing, std::nullopt, "https://ongoing:1").value_or(""),
              "https://ongoing:1");
    EXPECT_EQ(nef::uav::resolve_uss(routing, std::nullopt, std::nullopt).value_or(""),
              "https://default:1");
    routing.default_base_url.clear();
    EXPECT_FALSE(nef::uav::resolve_uss(routing, std::nullopt, std::nullopt).has_value());
}

TEST(NefUavAuth, MultipartRoundTripAndMissingPartIsAnError) {
    nef::uav::Message m;
    m.root = json{{"gpsi", "g"},
                  {"authContainer", json::array({{{"authMsgPayload", {{"contentId", "a"}}}}})}};
    sbi_core::multipart::Part p;
    p.content_type = "application/octet-stream";
    p.content_id = "a";
    p.body = std::string("\x01\x02\x00\x03", 4);
    m.binary_parts.push_back(p);
    const auto e = nef::uav::encode(m);
    auto back = nef::uav::decode(e.content_type, e.body);
    ASSERT_TRUE(back.has_value()) << back.error();
    EXPECT_EQ(back->root, m.root);
    ASSERT_EQ(back->binary_parts.size(), 1U);
    EXPECT_EQ(back->binary_parts[0].body, p.body);
    EXPECT_FALSE(nef::uav::decode("application/json", m.root.dump()).has_value())
        << "authMsgPayload references a part that is not there";
    EXPECT_EQ(nef::uav::encode(nef::uav::Message{json{{"gpsi", "g"}}, {}}).content_type,
              "application/json");
}

TEST(NefUavAuth, ContextStoreIsBounded) {
    nef::uav::ContextStore store(1);
    nef::uav::Context a{
        .notify_corr_id = "c1", .uss_base_url = "u", .gpsi = "g1", .service_level_id = "s"};
    nef::uav::Context b = a;
    b.gpsi = "g2";
    b.notify_corr_id = "c2";
    EXPECT_TRUE(store.put(a));
    EXPECT_FALSE(store.put(b)) << "full";
    EXPECT_TRUE(store.put(a)) << "replacing an existing context is not growth";
    EXPECT_EQ(store.find_by_corr("c1")->gpsi, "g1");
    store.erase(a);
    EXPECT_EQ(store.size(), 0U);
}

TEST(NefUavAuth, EachConsumerHasItsOwnContext) {
    nef::uav::ContextStore store(3);
    nef::uav::Context amf{
        .notify_corr_id = "c1", .uss_base_url = "u", .gpsi = "g", .service_level_id = "s"};
    amf.consumer_notify_uri = "https://amf/1";
    auto smf = amf;
    smf.notify_corr_id = "c2";
    smf.consumer_notify_uri = "https://smf/1";
    smf.authorized = true;
    ASSERT_TRUE(store.put(amf));
    ASSERT_TRUE(store.put(smf));
    EXPECT_EQ(store.find("g", "s", "https://amf/1")->notify_corr_id, "c1");
    EXPECT_FALSE(store.find("g", "s", std::nullopt).has_value());
    EXPECT_EQ(store.find_any("g", "s")->notify_corr_id, "c2") << "the authorized one";
    EXPECT_FALSE(store.find_any("g", "").has_value());
    store.erase(smf);
    EXPECT_EQ(store.find_any("g", "s")->notify_corr_id, "c1");
}

TEST(NefUavAuth, C2AuthorizationHasItsOwnTypeAndResult) {
    auto info = nnef_info();
    EXPECT_FALSE(nef::uav::only_c2(info));
    info.authContainer->front().authMsgType = "Ag==";
    EXPECT_TRUE(nef::uav::only_c2(info));
    const json out = nef::uav::to_uss_request(info, "https://nef/n", "c1");
    EXPECT_EQ(out.at("authContainer")[0].at("authMsgType"), "C2AUTH");
    info.authContainer.reset();
    EXPECT_FALSE(nef::uav::only_c2(info));

    // A refused C2 authorization leaves the UUAA beside it successful, in either order.
    const json uuaa{{"authMsgType", "UUAA"}, {"authResult", "AUTH_SUCCESS"}};
    const json c2{{"authMsgType", "C2AUTH"}, {"authResult", "AUTH_FAIL"}};
    for (const auto& both : {json::array({uuaa, c2}), json::array({c2, uuaa})}) {
        EXPECT_EQ(nef::uav::final_auth_result(json{
                      {"authContainer", both}}.get<sbi_gen::UAVAuthResponse_Naf_Authentication>()),
                  "AUTH_SUCCESS");
    }
    EXPECT_EQ(nef::uav::final_auth_result(json{{"authContainer", json::array({c2})}}
                                              .get<sbi_gen::UAVAuthResponse_Naf_Authentication>()),
              "AUTH_FAIL");
}

// TS 33.256 5.2.1.4 note 1: the identity in the certificate.
TEST(NefUavAuth, AUssIsKnownByItsCertificate) {
    nef::uav::UssRouting routing;
    EXPECT_TRUE(nef::uav::is_uss(routing, "https://USS.example.test:8443", {"uss.example.test"}));
    EXPECT_TRUE(nef::uav::is_uss(routing, "https://uss.example.test/x", {"a", "uss.example.test"}));
    EXPECT_FALSE(nef::uav::is_uss(routing, "https://uss.example.test", {"example.test", "smf"}));
    EXPECT_FALSE(nef::uav::is_uss(routing, "https://uss.example.test", {}));
    // Every certificate of the lab has this name.
    EXPECT_FALSE(nef::uav::is_uss(routing, "https://localhost:1", {"localhost"}));
    routing.certificate_name_by_base_url["https://10.0.0.7:1"] = "uss-2";
    EXPECT_TRUE(nef::uav::is_uss(routing, "https://10.0.0.7:1", {"uss-2"}));
    EXPECT_FALSE(nef::uav::is_uss(routing, "https://10.0.0.7:1", {"localhost", "10.0.0.7"}));
}
