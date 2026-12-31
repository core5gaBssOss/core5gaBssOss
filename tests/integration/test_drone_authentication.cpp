// UUAA-MM: a drone is authenticated by its USS when it registers (TS 23.256 V19.5.0 5.2.2), and the
// USS asks again or takes the authorization back (5.2.4.3, 5.2.7). The drone, its gNB and the USS
// are scripted, the core is real.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <vector>

#include "ngap_test_gnb.hpp"
#include "no_charging.hpp"
#include "scripted_chf.hpp"
#include "scripted_upf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"
#include "uss_test_double.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nf_test::UssTestDouble;
using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

constexpr const char* kNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr std::uint32_t kRanUeId = 1;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes text(const std::string& s) {
    return {s.begin(), s.end()};
}
// TS 24.501 table 9.11.2.10.1.
Bytes payload(const std::string& s) {
    return Bytes{0x40, 1, 1, 0x70, 0, static_cast<std::uint8_t>(s.size())} + text(s);
}
Bytes c2(const std::string& s) { // the same for C2 authorization
    return Bytes{0x40, 1, 2, 0x70, 0, static_cast<std::uint8_t>(s.size())} + text(s);
}
Bytes device(const std::string& s) {
    return Bytes{0x10, static_cast<std::uint8_t>(s.size())} + text(s);
}
Bytes tlv_e(std::uint8_t iei, const Bytes& value) {
    return Bytes{iei, 0, static_cast<std::uint8_t>(value.size())} + value;
}
bool holds(const Bytes& message, const Bytes& part) {
    return !std::ranges::search(message, part).empty();
}

// The Access and Mobility data of the test's subscriber while it lives.
class Subscription {
public:
    explicit Subscription(const std::string& aerial_ue_indication) {
        before_ = exchange(std::nullopt);
        auto data = json::parse(before_);
        data["aerialUeSubInfo"] = {{"aerialUeInd", aerial_ue_indication}};
        data["gpsis"] = json::array({"msisdn-9997000001"});
        exchange(data.dump());
    }
    ~Subscription() { exchange(before_); }
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;

private:
    static std::string exchange(const std::optional<std::string>& data) {
        const char* env = std::getenv("UDR_DATABASE_URL");
        pqxx::connection connection(env != nullptr ? env
                                                   : "postgresql://udr:udr@localhost:5437/udr");
        pqxx::work txn(connection);
        const auto was = txn.exec("SELECT am_data::text FROM udr_provisioned_data WHERE ue_id = $1",
                                  pqxx::params{nf_test::kTestSupi})
                             .one_field()
                             .as<std::string>();
        if (data.has_value()) {
            txn.exec("UPDATE udr_provisioned_data SET am_data = $2::jsonb WHERE ue_id = $1",
                     pqxx::params{nf_test::kTestSupi, *data});
        }
        txn.commit();
        return was;
    }
    std::string before_;
};

class DroneAuthentication : public ::testing::Test {
protected:
    void begin(const json& uas = json::object(),
               const std::string& aerial_ue_indication = "AERIAL_UE_ALLOWED") {
        // Its question has one right answer.
        uss.set_script([this](const UssTestDouble::Received& request) {
            if (silent) {
                return sbi_core::http2::Response::json(500, "{}");
            }
            const auto said =
                request.binary_parts.empty() ? std::string{} : request.binary_parts.front().body;
            json root{{"gpsi", request.root.at("gpsi")}};
            const auto asked = request.root.value("authContainer", json::array());
            if (!asked.empty() && asked.back().value("authMsgType", "") == "C2AUTH") {
                corr_id = request.root.at("notifyCorrId").get<std::string>();
                const auto pair =
                    request.binary_parts.empty() ? "pair" : request.binary_parts.back().body;
                json paired{{"authMsgType", "C2AUTH"},
                            {"authMsgPayload", {{"contentId", "a"}}},
                            {"authResult", pair == "pair" ? "AUTH_SUCCESS" : "AUTH_FAIL"}};
                root["authContainer"] = json::array({paired});
                if (asked.size() > 1) { // the first of them is for UUAA, and right at once
                    root["authContainer"].push_back(
                        {{"authMsgType", "UUAA"}, {"authResult", "AUTH_SUCCESS"}});
                }
                return UssTestDouble::multipart_response(200, root, "a", "keys");
            }
            const auto answer = [&](const char* result, const std::string& message) {
                json one{{"authMsgPayload", {{"contentId", "a"}}}};
                if (result != nullptr) {
                    one["authResult"] = result;
                }
                root["authContainer"] = json::array({one});
                return UssTestDouble::multipart_response(200, root, "a", message);
            };
            if (said == "plan" || said.empty()) {
                notify_uri = request.root.at("notifyUri").get<std::string>();
                corr_id = request.root.at("notifyCorrId").get<std::string>();
                ++logins;
                return answer(nullptr, "question");
            }
            if (said == "right") {
                root["serviceLevelId"] = "uav-7";
                return answer("AUTH_SUCCESS", "map");
            }
            return answer("AUTH_FAIL", "no");
        });
        ::setenv("NEF_USS_DEFAULT_BASE_URL", uss.base().c_str(), 1);
        ::setenv("NEF_USS_CERTIFICATE_NAMES", json{{uss.base(), "hello-nf"}}.dump().c_str(), 1);
        ::setenv("NEF_USS_RESPONSE_TIMEOUT_MS", "1500", 1);

        const std::string name = at_session ? "smf" : "amf";
        std::ifstream in(std::string(CONFIG_DIR) + "/" + name + ".json");
        auto config = json::parse(in);
        config["uas"]["enabled"] = true;
        config["uas"]["services"] = json::array({{{"dnn", "internet"}}});
        if (uas.is_object()) {
            config["uas"].update(uas);
        }
        const auto file = ::testing::TempDir() + "drone_" + name + ".json";
        std::ofstream(file) << config.dump(2);

        nrf.emplace(NRF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        udr.emplace(UDR_PATH);
        udm.emplace(UDM_PATH);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        if (at_session) { // the AMF only has to know which DNN is for drones
            std::ifstream amf_in(std::string(CONFIG_DIR) + "/amf.json");
            auto amf_config = json::parse(amf_in);
            amf_config["uas"]["services"] = json::array({{{"dnn", "internet"}}});
            const auto amf_file = ::testing::TempDir() + "drone_amf.json";
            std::ofstream(amf_file) << amf_config.dump(2);
            ::setenv("AMF_CONFIG_FILE", amf_file.c_str(), 1);
            ::setenv("SMF_CONFIG_FILE", file.c_str(), 1);
        } else {
            ::setenv("AMF_CONFIG_FILE", file.c_str(), 1);
        }
        before_smf();
        smf.emplace(SMF_PATH);
        nef.emplace(NEF_PATH);
        amf.emplace(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
        ::unsetenv("SMF_CONFIG_FILE");
        for (const auto& [type, scope] : {std::pair{"UDR", "nudr-dr"},
                                          std::pair{"UDM", "nudm-ueau"},
                                          std::pair{"AUSF", "nausf-auth"},
                                          std::pair{"PCF", "npcf-am-policy-control"},
                                          std::pair{"SMF", "nsmf-pdusession"},
                                          std::pair{"NEF", "nnef-authentication"},
                                          std::pair{"AMF", "namf-comm"}}) {
            ASSERT_TRUE(nf_test::wait_registered(type, scope)) << type;
        }
        subscription.emplace(aerial_ue_indication); // the UDR writes its test subscribers first
        ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb.ng_setup(0x000971));
    }
    ~DroneAuthentication() override {
        ::unsetenv("NEF_USS_DEFAULT_BASE_URL");
        ::unsetenv("NEF_USS_CERTIFICATE_NAMES");
        ::unsetenv("NEF_USS_RESPONSE_TIMEOUT_MS");
    }

    virtual void before_smf() {}

    // Up to the answer to the registration, which it returns.
    Bytes register_drone(const Bytes& container = device("uav-1") + payload("plan")) {
        const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
        gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
        NgapTestGnb::DownlinkNas dl;
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        amf_ue_id = dl.amf_ue_id;
        const auto challenge = nf_test::parse_authentication_request(dl.nas_pdu);
        if (!challenge.has_value()) {
            ADD_FAILURE() << "no AUTHENTICATION REQUEST";
            return {};
        }
        const auto res = nf_test::compute_res_star(*challenge, kNetworkName);
        send_plain(nf_test::build_authentication_response(res.value()));
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kNetworkName);
        const auto whole = container.empty() ? request : request + tlv_e(0x72, container);
        send_plain(nf_test::build_security_mode_complete(keys, 0, whole));
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        const auto accept = nf_test::open_secured_downlink(keys, 1, dl.nas_pdu);
        if (!accept.has_value()) {
            ADD_FAILURE() << "no protected answer";
            return {};
        }
        if (accept->at(2) == 0x42) {
            guti = nf_test::extract_guti_from_registration_accept(*accept).value();
            say({0x7E, 0, 0x43}); // REGISTRATION COMPLETE
        }
        return *accept;
    }

    void send_plain(const Bytes& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(amf_ue_id, kRanUeId, nas));
    }
    void say(const Bytes& message) { send_plain(nf_test::protect_uplink(keys, uplink++, message)); }
    Bytes hear() {
        const auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        if (pdu.empty() || !NgapTestGnb::extract_downlink_nas(pdu, dl)) {
            return {};
        }
        amf_ue_id = dl.amf_ue_id;
        return nf_test::open_secured_downlink(keys, downlink++, dl.nas_pdu).value_or(Bytes{});
    }
    // NAS TRANSPORT (0x68 to the UE, 0x67 from it) with a Service-level-AA container.
    static Bytes transport(std::uint8_t type, const std::string& message) {
        const auto contents = payload(message);
        return Bytes{0x7E, 0, type, 9, 0, static_cast<std::uint8_t>(contents.size())} + contents;
    }
    void answer(const std::string& message) { say(transport(0x67, message)); }
    // CONFIGURATION UPDATE COMMAND with an acknowledgement requested.
    static Bytes update(const Bytes& contents) {
        return Bytes{0x7E, 0, 0x54, 0xD1} + tlv_e(0x72, contents);
    }
    static Bytes authorized() {
        return update(device("uav-7") + Bytes{0x30, 1, 1} + payload("map"));
    }
    static Bytes refused() { return update({0x30, 1, 2}); }
    void acknowledge() { say({0x7E, 0, 0x55}); }

    void log_in() {
        ASSERT_EQ(hear(), transport(0x68, "question"));
        answer("right");
        ASSERT_EQ(hear(), authorized());
        acknowledge();
    }
    Bytes ask_for_session(std::uint8_t id) {
        send_plain(nf_test::build_pdu_session_establishment_request(
            keys, uplink++, id, 1, "internet", 1, 0x000001));
        return hear();
    }
    static Bytes not_allowed(std::uint8_t id) { return {0x12, id, 0x58, 79}; }
    static bool is_session_message(const Bytes& message, std::uint8_t type) {
        const auto sm = nf_test::extract_dl_nas_payload_container(message).value_or(Bytes{});
        return sm.size() > 3 && sm[3] == type;
    }

    void go_idle() {
        gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
            amf_ue_id, kRanUeId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
        ASSERT_FALSE(gnb.receive_raw().empty());
        gnb.send_raw(gnb.build_ue_context_release_complete(amf_ue_id, kRanUeId));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    Bytes come_back() {
        gnb.send_raw(gnb.build_initial_ue_message(
            kRanUeId, nf_test::build_service_request(keys, uplink++, guti, /*service_type=*/0)));
        return hear();
    }

    // What the USS wants, by the NEF.
    long uss_wants(const char* what, const std::string& message = {}) {
        return UssTestDouble::notify(notify_uri,
                                     {{"gpsi", "msisdn-9997000001"},
                                      {"serviceLevelId", "uav-1"},
                                      {"notifyCorrId", corr_id},
                                      {"notifyType", what}},
                                     message)
            .status;
    }

    bool at_session = false; // UUAA-SM in place of UUAA-MM
    UssTestDouble uss;
    std::atomic<bool> silent = false;
    std::atomic<int> logins = 0;
    std::string notify_uri, corr_id;
    std::optional<Subscription> subscription;
    std::optional<nf_test::SpawnedProcess> nrf, udr, udm, ausf, pcf, smf, nef, amf;
    NgapTestGnb gnb;
    nf_test::NasKeys keys;
    std::uint64_t amf_ue_id = 0;
    std::uint32_t uplink = 1, downlink = 2;
    Bytes guti;
};

} // namespace

TEST_F(DroneAuthentication, TheDroneGetsItsServicesAndItsUssTakesThemBack) {
    ASSERT_NO_FATAL_FAILURE(begin());
    const auto accept = register_drone();
    ASSERT_EQ(accept.at(2), 0x42);
    EXPECT_TRUE(holds(accept, tlv_e(0x7B, {0xA1}))) << "the UUAA is not named as pending";
    ASSERT_EQ(hear(), transport(0x68, "question"));
    EXPECT_TRUE(holds(ask_for_session(5), not_allowed(5))) << "a session before the USS agreed";

    answer("right");
    ASSERT_EQ(hear(), authorized());
    acknowledge();
    const auto first = uss.received().front();
    EXPECT_EQ(first.root.at("serviceLevelId"), "uav-1");
    EXPECT_EQ(first.root.at("gpsi"), "msisdn-9997000001");
    EXPECT_EQ(first.binary_parts.at(0).body, "plan");
    EXPECT_TRUE(is_session_message(ask_for_session(6), 0xC2)) << "no session after it";

    EXPECT_EQ(uss_wants("REVOKE"), 204);
    // The session ends and the drone is told; in either order.
    bool ended = false, told = false;
    for (int i = 0; i < 2; ++i) {
        const auto message = hear();
        ended = ended || is_session_message(message, 0xD3);
        if (message == refused()) {
            told = true;
            acknowledge();
        }
    }
    EXPECT_TRUE(ended);
    EXPECT_TRUE(told);
    EXPECT_TRUE(holds(ask_for_session(7), not_allowed(7)));
    EXPECT_EQ(uss_wants("REVOKE"), 404) << "there is nothing left to take back";
}

TEST_F(DroneAuthentication, AWrongAnswerLeavesThePhoneWithoutAerialServices) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_drone();
    ASSERT_EQ(hear(), transport(0x68, "question"));
    answer("wrong");
    EXPECT_EQ(hear(), refused());
    acknowledge();
    EXPECT_TRUE(holds(ask_for_session(5), not_allowed(5)));
}

TEST_F(DroneAuthentication, OrItIsDeregistered) {
    ASSERT_NO_FATAL_FAILURE(begin({{"on_failure", "deregister"}}));
    register_drone();
    ASSERT_EQ(hear(), transport(0x68, "question"));
    answer("wrong");
    EXPECT_EQ(hear(), (Bytes{0x7E, 0, 0x47, 0x01, 0x58, 79}));
}

TEST_F(DroneAuthentication, APhoneWithoutAnAerialSubscriptionIsRejected) {
    ASSERT_NO_FATAL_FAILURE(begin({}, "AERIAL_UE_NOT_ALLOWED"));
    EXPECT_EQ(register_drone(), (Bytes{0x7E, 0, 0x44, 79}));
    EXPECT_EQ(logins, 0);
}

TEST_F(DroneAuthentication, APhoneThatNamesNoDroneIsNoDrone) {
    ASSERT_NO_FATAL_FAILURE(begin());
    const auto accept = register_drone({});
    ASSERT_EQ(accept.at(2), 0x42);
    EXPECT_FALSE(holds(accept, tlv_e(0x7B, {0xA1})));
    EXPECT_TRUE(holds(ask_for_session(5), not_allowed(5)));
    EXPECT_EQ(logins, 0);
}

TEST_F(DroneAuthentication, TheUssAsksAgain) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_drone();
    ASSERT_NO_FATAL_FAILURE(log_in());
    EXPECT_TRUE(is_session_message(ask_for_session(5), 0xC2));
    EXPECT_EQ(uss_wants("REAUTHENTICATE"), 204);
    ASSERT_NO_FATAL_FAILURE(log_in());
    EXPECT_EQ(logins, 2);
    EXPECT_TRUE(is_session_message(ask_for_session(6), 0xC2));
}

TEST_F(DroneAuthentication, TheUssAsksAgainWithAQuestion) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_drone();
    ASSERT_NO_FATAL_FAILURE(log_in());
    EXPECT_EQ(uss_wants("REAUTHENTICATE", "who?"), 204);
    ASSERT_EQ(hear(), transport(0x68, "who?"));
    answer("right");
    EXPECT_EQ(hear(), authorized());
    EXPECT_EQ(logins, 1) << "the USS was asked for a question it had asked";
}

TEST_F(DroneAuthentication, AnIdleDroneHearsOfItWhenItComesBack) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_drone();
    ASSERT_NO_FATAL_FAILURE(log_in());
    ASSERT_NO_FATAL_FAILURE(go_idle());
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(come_back().at(2), 0x4E);
    EXPECT_EQ(hear(), refused());
}

TEST_F(DroneAuthentication, WithoutItsUssItWaitsAndTriesAgain) {
    ASSERT_NO_FATAL_FAILURE(begin({{"retry_seconds", 1}}));
    silent = true;
    register_drone();
    std::this_thread::sleep_for(std::chrono::seconds(2));
    EXPECT_TRUE(holds(ask_for_session(5), not_allowed(5)));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    silent = false;
    ASSERT_NO_FATAL_FAILURE(go_idle());
    EXPECT_EQ(come_back().at(2), 0x4E);
    ASSERT_NO_FATAL_FAILURE(log_in());
}

TEST_F(DroneAuthentication, ASilentDroneIsToldFiveTimes) {
    ASSERT_NO_FATAL_FAILURE(begin({{"t3555_ms", 200}}));
    register_drone();
    ASSERT_EQ(hear(), transport(0x68, "question"));
    answer("right");
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(hear(), authorized());
    }
}

// UUAA-SM, TS 23.256 5.2.3.2: the drone is authenticated when it sets up its session.
class DroneSession : public DroneAuthentication {
protected:
    DroneSession() { at_session = true; }

    void register_as_a_phone(const json& uas = json::object()) {
        ASSERT_NO_FATAL_FAILURE(begin(uas));
        ASSERT_EQ(register_drone({}).at(2), 0x42);
    }
    // The 5GSM message of the next DL NAS TRANSPORT.
    Bytes hear_sm() { return nf_test::extract_dl_nas_payload_container(hear()).value_or(Bytes{}); }
    Bytes ask_with(const Bytes& container) {
        send_plain(nf_test::build_pdu_session_establishment_request(
            keys, uplink++, 5, 1, "internet", 1, 0x000001, tlv_e(0x72, container)));
        return hear_sm();
    }
    static Bytes lv_e(const Bytes& value) {
        return Bytes{0, static_cast<std::uint8_t>(value.size())} + value;
    }
    static Bytes question(const std::string& message) { // SERVICE-LEVEL AUTHENTICATION COMMAND
        return Bytes{0x2E, 5, 0, 0xD8} + lv_e(payload(message));
    }
    // PDU SESSION MODIFICATION REQUEST, PTI 9.
    Bytes modify_with(const Bytes& container) {
        send_plain(nf_test::build_ul_nas_transport_sm(
            keys, uplink++, 5, Bytes{0x2E, 5, 9, 0xC9, 0x59, 36} + tlv_e(0x72, container)));
        return hear_sm();
    }
    void reply(const std::string& message) { // ... COMPLETE
        send_plain(nf_test::build_ul_nas_transport_sm(
            keys, uplink++, 5, Bytes{0x2E, 5, 0, 0xD9} + lv_e(payload(message))));
    }
    static Bytes agreed() { return device("uav-7") + Bytes{0x30, 1, 1} + payload("map"); }
    static Bytes refusal() { // PDU SESSION ESTABLISHMENT REJECT, #29
        return Bytes{0x2E, 5, 1, 0xC3, 29} + tlv_e(0x72, {0x30, 1, 2});
    }
    void set_up() {
        ASSERT_EQ(ask_with(device("uav-1") + payload("plan")), question("question"));
        reply("right");
        const auto accept = hear_sm();
        ASSERT_GT(accept.size(), 4U);
        ASSERT_EQ(accept[3], 0xC2);
        ASSERT_TRUE(holds(accept, tlv_e(0x72, agreed())));
    }
    static Bytes released() { // PDU SESSION RELEASE COMMAND, #29
        return Bytes{0x2E, 5, 0, 0xD3, 29} + tlv_e(0x72, {0x30, 1, 2});
    }
};

TEST_F(DroneSession, IsSetUpWhenTheUssAgreesAndEndsWhenItRevokes) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    ASSERT_NO_FATAL_FAILURE(set_up());
    const auto first = uss.received().front().root;
    EXPECT_EQ(first.at("serviceLevelId"), "uav-1");
    EXPECT_EQ(first.at("gpsi"), "msisdn-9997000001");
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    EXPECT_EQ(hear_sm(), released());
    EXPECT_EQ(uss_wants("REVOKE"), 404);
}

TEST_F(DroneSession, IsRefusedWhenTheUssRefuses) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    ASSERT_EQ(ask_with(device("uav-1") + payload("plan")), question("question"));
    reply("wrong");
    EXPECT_EQ(hear_sm(), refusal());
    // And the same session may be asked for again.
    ASSERT_NO_FATAL_FAILURE(set_up());
}

TEST_F(DroneSession, NeedsAnIdentity) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    const auto message = nf_test::extract_dl_nas_payload_container(ask_for_session(5));
    EXPECT_EQ(message, (Bytes{0x2E, 5, 1, 0xC3, 86}));
    EXPECT_EQ(logins, 0);
}

TEST_F(DroneSession, IsRefusedWhenTheUssIsAway) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    silent = true;
    EXPECT_EQ(ask_with(device("uav-1")), refusal());
}

TEST_F(DroneSession, IsRefusedAfterFiveQuestionsWithoutAnAnswer) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone({{"t3594_ms", 200}}));
    ASSERT_EQ(ask_with(device("uav-1")), question("question"));
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(hear_sm(), question("question"));
    }
    EXPECT_EQ(hear_sm(), refusal());
}

TEST_F(DroneSession, IsAuthenticatedAgain) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    ASSERT_NO_FATAL_FAILURE(set_up());
    EXPECT_EQ(uss_wants("REAUTHENTICATE"), 204);
    EXPECT_EQ(hear_sm(), question("question"));
    reply("right");
    EXPECT_EQ(hear_sm(), (Bytes{0x2E, 5, 0, 0xCB} + tlv_e(0x72, agreed())));
    EXPECT_EQ(uss_wants("REAUTHENTICATE", "who?"), 204);
    EXPECT_EQ(hear_sm(), question("who?"));
    reply("wrong");
    EXPECT_EQ(hear_sm(), released());
}

// TS 23.256 5.2.5.2: the USS decides about C2 communication too.
TEST_F(DroneSession, IsAuthorizedForC2TogetherWithItsAuthentication) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    const auto accept = ask_with(device("uav-1") + payload("plan") + c2("pair"));
    ASSERT_GT(accept.size(), 4U);
    ASSERT_EQ(accept[3], 0xC2);
    EXPECT_TRUE(holds(accept, tlv_e(0x72, device("uav-1") + Bytes{0x30, 1, 0x05} + c2("keys"))));
}

TEST_F(DroneSession, KeepsItsAuthenticationWhenOnlyC2IsRefused) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    const auto accept = ask_with(device("uav-1") + payload("plan") + c2("stranger"));
    ASSERT_GT(accept.size(), 4U);
    ASSERT_EQ(accept[3], 0xC2);
    EXPECT_TRUE(holds(accept, tlv_e(0x72, device("uav-1") + Bytes{0x30, 1, 0x09} + c2("keys"))));
}

TEST_F(DroneSession, IsChangedForC2) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    ASSERT_NO_FATAL_FAILURE(set_up());
    const auto authorized =
        Bytes{0x2E, 5, 9, 0xCB} + tlv_e(0x72, device("uav-7") + Bytes{0x30, 1, 4} + c2("keys"));
    EXPECT_EQ(modify_with(device("uav-7") + c2("pair")), authorized);
    EXPECT_TRUE(uss.received().back().root.at("ipAddr").contains("ipv4Addr"));
    EXPECT_EQ(modify_with(device("uav-7")), authorized) << "the USS knows the pair";
    EXPECT_EQ(modify_with(device("uav-7") + c2("stranger")), (Bytes{0x2E, 5, 9, 0xCA, 29}));
    EXPECT_EQ(modify_with(c2("pair")), (Bytes{0x2E, 5, 9, 0xCA, 31})) << "which UAV?";
    // The session and its authentication are still there.
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    EXPECT_EQ(hear_sm(), released());
}

TEST_F(DroneSession, NeedsAnAuthenticationBeforeC2Alone) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    EXPECT_EQ(ask_with(device("uav-1") + c2("pair")),
              (Bytes{0x2E, 5, 1, 0xC3, 29} + tlv_e(0x72, {0x30, 1, 8})));
    EXPECT_TRUE(uss.received().empty()) << "the NEF does not ask it";
}

TEST_F(DroneSession, HasASessionOfItsOwnForC2) {
    ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
    ASSERT_NO_FATAL_FAILURE(set_up());
    const auto of_uss = corr_id;
    send_plain(nf_test::build_pdu_session_establishment_request(
        keys, uplink++, 6, 1, "internet", 1, 0x000001, tlv_e(0x72, device("uav-7") + c2("pair"))));
    const auto accept = hear_sm();
    ASSERT_GT(accept.size(), 4U);
    ASSERT_EQ(accept[1], 6);
    ASSERT_EQ(accept[3], 0xC2);
    EXPECT_TRUE(holds(accept, tlv_e(0x72, device("uav-7") + Bytes{0x30, 1, 4} + c2("keys"))));
    // Each session has its own authorization.
    ASSERT_NE(corr_id, of_uss);
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    EXPECT_EQ(hear_sm(), (Bytes{0x2E, 6, 0, 0xD3, 29} + tlv_e(0x72, {0x30, 1, 8})));
    corr_id = of_uss;
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    EXPECT_EQ(hear_sm(), released());
}

// The same with a UPF and a CHF: what a drone's session costs its customer.
class ChargedDroneSession : public DroneSession {
protected:
    void before_smf() override {
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000082f6", "CHF");
    }
    // Registered, and the SMF has its UPF: without one it sets the session up without user plane.
    void begin_with_upf() {
        ASSERT_NO_FATAL_FAILURE(register_as_a_phone());
        ASSERT_TRUE(eventually([&] { return upf.association_node_id().has_value(); }));
        std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the UPF's answer
    }
    static constexpr std::uint64_t kGrant = 10'000;
    static bool eventually(const std::function<bool()>& holds) {
        return nf_test::wait_until_ready(holds, std::chrono::seconds(10));
    }
    static std::uint64_t used_in(const json& request) {
        std::uint64_t octets = 0;
        for (const auto& usage : request.value("multipleUnitUsage", json::array())) {
            for (const auto& used : usage.value("usedUnitContainer", json::array())) {
                octets += used.value("totalVolume", std::uint64_t{0});
            }
        }
        return octets;
    }

    nf_test::WithCharging with_charging;
    nf_test::ScriptedChf chf{json{{"grantedUnit", {{"totalVolume", kGrant}}}}};
    nf_test::ScriptedUpf upf;
};

TEST_F(ChargedDroneSession, IsChargedOnceItsUssAgreed) {
    ASSERT_NO_FATAL_FAILURE(begin_with_upf());
    ASSERT_EQ(ask_with(device("uav-1") + payload("plan")), question("question"));
    EXPECT_TRUE(chf.creates().empty()) << "no money is held for a drone that nobody authorized";
    EXPECT_EQ(upf.establishments(), 0U);
    reply("right");
    const auto accept = hear_sm();
    ASSERT_GT(accept.size(), 4U);
    ASSERT_EQ(accept[3], 0xC2);
    const auto creates = chf.creates();
    ASSERT_EQ(creates.size(), 1U);
    EXPECT_EQ(creates[0].at("subscriberIdentifier"), nf_test::kTestSupi);
    EXPECT_EQ(upf.establishments(), 1U);

    chf.next({{"resultCode", "SUCCESS"}, {"grantedUnit", {{"totalVolume", kGrant}}}});
    ASSERT_TRUE(upf.cp_seid().has_value());
    upf.send_usage_report(*upf.cp_seid(), 1, 0, 9'000);
    ASSERT_TRUE(eventually([&] { return !chf.updates().empty(); }));
    EXPECT_EQ(used_in(chf.updates()[0]), 9'000U);
    EXPECT_TRUE(chf.releases().empty());
}

TEST_F(ChargedDroneSession, CostsNothingWhenItsUssRefuses) {
    ASSERT_NO_FATAL_FAILURE(begin_with_upf());
    ASSERT_EQ(ask_with(device("uav-1") + payload("plan")), question("question"));
    reply("wrong");
    EXPECT_EQ(hear_sm(), refusal());
    std::this_thread::sleep_for(std::chrono::seconds(1));
    EXPECT_TRUE(chf.creates().empty());
    EXPECT_EQ(upf.establishments(), 0U);
}

TEST_F(ChargedDroneSession, PaysForWhatItUsedUntilItsUssTakesTheAuthorizationBack) {
    ASSERT_NO_FATAL_FAILURE(begin_with_upf());
    ASSERT_NO_FATAL_FAILURE(set_up());
    ASSERT_EQ(chf.creates().size(), 1U);
    upf.final_usage({{1, 4'321}});
    EXPECT_EQ(uss_wants("REVOKE"), 204);
    ASSERT_TRUE(eventually([&] { return !chf.releases().empty(); }));
    EXPECT_EQ(upf.deletions(), 1U);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    ASSERT_EQ(chf.releases().size(), 1U);
    std::uint64_t used = used_in(chf.releases()[0]);
    for (const auto& update : chf.updates()) {
        used += used_in(update);
    }
    EXPECT_EQ(used, 4'321U);
}
