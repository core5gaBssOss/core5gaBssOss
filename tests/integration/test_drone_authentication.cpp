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
#include <memory>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <vector>

#include "ngap_test_gnb.hpp"
#include "no_charging.hpp"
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
        ::setenv("NEF_USS_RESPONSE_TIMEOUT_MS", "1500", 1);

        std::ifstream in(std::string(CONFIG_DIR) + "/amf.json");
        auto config = json::parse(in);
        config["uas"]["enabled"] = true;
        config["uas"]["services"] = json::array({{{"dnn", "internet"}}});
        if (uas.is_object()) {
            config["uas"].update(uas);
        }
        const auto file = ::testing::TempDir() + "drone_amf.json";
        std::ofstream(file) << config.dump(2);

        nrf.emplace(NRF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        udr.emplace(UDR_PATH);
        udm.emplace(UDM_PATH);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        smf.emplace(SMF_PATH);
        nef.emplace(NEF_PATH);
        ::setenv("AMF_CONFIG_FILE", file.c_str(), 1);
        amf.emplace(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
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
        ::unsetenv("NEF_USS_RESPONSE_TIMEOUT_MS");
    }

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
    long uss_wants(const char* what) {
        return UssTestDouble::notify(notify_uri,
                                     {{"gpsi", "msisdn-9997000001"},
                                      {"serviceLevelId", "uav-1"},
                                      {"notifyCorrId", corr_id},
                                      {"notifyType", what}})
            .status;
    }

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
