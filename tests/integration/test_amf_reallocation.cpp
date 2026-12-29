// ADR-0933: a UE that asks for a slice its AMF does not serve goes on at another AMF, during its
// registration (TS 23.502 4.2.2.2.3 step 7(A)). Real NRF, NSSF, UDR, UDM, AUSF, PCF and two AMFs;
// the UE and the gNB, with a connection to each AMF, are the test's own.

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "amf_reallocation.hpp"
#include "li_location.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;
using namespace std::chrono_literals;
using Bytes = std::vector<std::uint8_t>;

const amf::ngap::SNssaiBytes kOne{.sst = 1, .sd = std::nullopt};
const amf::ngap::SNssaiBytes kTwo{.sst = 2, .sd = std::nullopt};
const amf::ngap::SNssaiBytes kThree{.sst = 3, .sd = std::nullopt};

json location() {
    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    return {{"nrLocation",
             {{"tai", {{"plmnId", plmn}, {"tac", "0A0B0C"}}},
              {"ncgi", {{"plmnId", plmn}, {"nrCellId", "123456789"}}}}}};
}

amf::ReallocatedUe a_ue() {
    amf::ReallocatedUe ue;
    ue.ue.security.supi = "imsi-999700000000001";
    ue.ue.security.kamf.fill(7);
    ue.ue.security.uplink_count = ue.ue.security.downlink_count = 1;
    ue.ue.security.ue_security_capability = {0xE0, 0xE0};
    ue.ue.security.pei = "imeisv-1234567890123456";
    ue.registration = {0x7E, 0, 0x41};
    ue.ran_ue_id = 9;
    ue.ran_node_id = {{"gNbId", {{"bitLength", 24}, {"gNBValue", "000001"}}}};
    ue.initial_amf_name = "first";
    ue.location = location();
    return ue;
}

TEST(AmfReallocation, OnlyAUeThatNeedsAnotherAmfGoes) {
    const amf::SubscribedNssai subscribed{
        .defaults = {kOne}, .others = {kTwo}, .needs_authentication = {}};
    using amf::needs_other_amf;
    EXPECT_FALSE(needs_other_amf(amf::Nssai{kOne}, subscribed, {kOne}));
    EXPECT_TRUE(needs_other_amf(amf::Nssai{kOne, kTwo}, subscribed, {kOne}));
    EXPECT_FALSE(needs_other_amf(amf::Nssai{kThree}, subscribed, {kOne})); // not subscribed
    EXPECT_FALSE(needs_other_amf(std::nullopt, subscribed, {kOne}));
    EXPECT_TRUE(needs_other_amf(std::nullopt, subscribed, {kTwo})); // its default ones
    EXPECT_TRUE(needs_other_amf(amf::Nssai{kThree}, subscribed, {kTwo}));
    EXPECT_FALSE(needs_other_amf(std::nullopt, {}, {kTwo}));
}

TEST(AmfReallocation, TheNssfHearsBothTheRequestAndTheSubscription) {
    const amf::SubscribedNssai subscribed{
        .defaults = {kOne}, .others = {kTwo}, .needs_authentication = {}};
    EXPECT_EQ(amf::slice_info_for_registration(amf::Nssai{kTwo}, subscribed),
              (json{{"subscribedNssai",
                     json::array({{{"subscribedSnssai", {{"sst", 1}}}, {"defaultIndication", true}},
                                  {{"subscribedSnssai", {{"sst", 2}}}}})},
                    {"requestedNssai", json::array({{{"sst", 2}}})}}));

    // ADR-0934: with the NSSRGs, so that the NSSF decides as this AMF does.
    const auto grouped = amf::slice_info_for_registration(std::nullopt,
                                                          {.defaults = {kTwo},
                                                           .others = {},
                                                           .needs_authentication = {},
                                                           .groups = {{kTwo, {"0001"}}},
                                                           .all_despite_groups = true});
    EXPECT_EQ(grouped,
              (json{{"subscribedNssai",
                     json::array({{{"subscribedSnssai", {{"sst", 2}}},
                                   {"defaultIndication", true},
                                   {"subscribedNsSrgList", {"0001"}}}})},
                    {"suppressNssrgInd", true}}));
}

TEST(AmfReallocation, OnlyAnAmfOfTheSetThatTakesN1MessagesIsAsked) {
    const auto amf = [](const char* id, const char* set, const char* status, const char* type) {
        return json{{"nfInstanceId", id},
                    {"nfStatus", status},
                    {"amfInfo", {{"amfRegionId", "0a"}, {"amfSetId", set}}},
                    {"defaultNotificationSubscriptions",
                     json::array({{{"notificationType", "N1_MESSAGES"},
                                   {"n1MessageClass", type},
                                   {"callbackUri", std::string("https://") + id}}})}};
    };
    const json found{{"nfInstances",
                      {amf("own", "001", "REGISTERED", "5GMM"),
                       amf("good", "001", "REGISTERED", "5GMM"),
                       amf("other-set", "002", "REGISTERED", "5GMM"),
                       amf("away", "001", "SUSPENDED", "5GMM"),
                       amf("lpp", "001", "REGISTERED", "LPP"),
                       {{"nfInstanceId", "none"}, {"nfStatus", "REGISTERED"}}}}};
    EXPECT_EQ(amf::n1_callbacks(found, "999-70-0A-001", {}, "own"),
              std::vector<std::string>{"https://good"});
    EXPECT_EQ(amf::n1_callbacks(found, "", {"other-set"}, "own"),
              std::vector<std::string>{"https://other-set"});
}

TEST(AmfReallocation, TheContextComesOutAsItWentIn) {
    const auto ue = a_ue();
    const auto notice = amf::reallocation_notice(ue);
    const auto read = amf::read_reallocation(notice, ue.registration);
    ASSERT_TRUE(read.has_value()) << read.error();
    EXPECT_EQ(read->ue.security.supi, ue.ue.security.supi);
    EXPECT_EQ(read->ue.security.kamf, ue.ue.security.kamf);
    EXPECT_EQ(read->ue.security.pei, ue.ue.security.pei);
    EXPECT_EQ(read->ue.security.uplink_count, 1U);
    EXPECT_EQ(read->ran_ue_id, 9U);
    EXPECT_EQ(read->ran_node_id, ue.ran_node_id);
    EXPECT_EQ(read->initial_amf_name, "first");
    EXPECT_EQ(read->registration, ue.registration);

    EXPECT_FALSE(amf::read_reallocation(notice, {}).has_value());
    for (const char* bad : {"/n1MessageContainer/n1MessageClass",
                            "/registrationCtxtContainer/anType",
                            "/registrationCtxtContainer/anN2ApId",
                            "/registrationCtxtContainer/ueContext/seafData/keyAmf/keyVal"}) {
        auto broken = notice;
        broken[json::json_pointer(bad)] = "x";
        EXPECT_FALSE(amf::read_reallocation(broken, ue.registration).has_value()) << bad;
    }
    auto count = notice;
    count["registrationCtxtContainer"]["ueContext"]["mmContextList"][0]["nasUplinkCount"] = 0;
    EXPECT_FALSE(amf::read_reallocation(count, ue.registration).has_value());
}

// ADR-0983, TS 23.501 5.41.
TEST(AmfReallocation, TheNextAmfHearsThatThePhoneIsASimpleDevice) {
    const auto told = [](const char* rat) {
        return amf::ue_context_for_transfer(
            a_ue().ue.security, 1, 1, {{"registration", {{"nrRatType", rat}}}}, "");
    };
    EXPECT_EQ(told("NR_REDCAP").at("redCapInd"), true);
    EXPECT_EQ(told("NR_EREDCAP").at("eRedCapInd"), true);
    EXPECT_FALSE(told("NR").contains("redCapInd"));
    EXPECT_FALSE(told("NR").contains("eRedCapInd"));
}

TEST(AmfReallocation, TheLocationComesOutAsItWentIn) {
    const auto ies = amf::location_ies(location());
    ASSERT_NE(ies, nullptr);
    const auto read = amf::user_location_from_ies(ies.get());
    ASSERT_TRUE(read.has_value() && read->nr.has_value());
    EXPECT_EQ(read->nr->tai.tac, (Bytes{0x0A, 0x0B, 0x0C}));
    EXPECT_EQ(read->nr->tai.plmn.mcc, "999");
    EXPECT_EQ(read->nr->tai.plmn.mnc, "70");
    EXPECT_EQ(read->nr->ncgi.nr_cell_id, 0x123456789ULL);
    for (const char* bad : {"/nrLocation/tai/tac", "/nrLocation/ncgi/nrCellId"}) {
        auto broken = location();
        broken[json::json_pointer(bad)] = "12";
        EXPECT_EQ(amf::location_ies(broken), nullptr) << bad;
    }
    EXPECT_EQ(amf::location_ies(json::object()), nullptr);
}

TEST(AmfReallocation, AUeArrivesOnlyWhereItsBaseStationIs) {
    amf::UeArrivals arrivals;
    int taken = 0;
    const int connection = 0;
    arrivals.open(a_ue().ran_node_id, &connection, [&](const amf::ReallocatedUe&) { ++taken; });
    auto elsewhere = a_ue();
    elsewhere.ran_node_id["gNbId"]["gNBValue"] = "000002";
    EXPECT_FALSE(arrivals.offer(elsewhere));
    EXPECT_TRUE(arrivals.offer(a_ue()));
    arrivals.close(&connection);
    EXPECT_FALSE(arrivals.offer(a_ue()));
    EXPECT_EQ(taken, 1);
}

// --- with the real NFs -------------------------------------------------------------------------

constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr const char* kFirstAmf = "127.0.0.5";
constexpr const char* kSecondAmf = "127.0.0.7";
constexpr std::uint16_t kN2 = 38412;
constexpr std::uint32_t kGnb = 0x000933;
constexpr std::uint32_t kRanUeId = 12;

// config/<name>.json with changes, for the program that starts while this object is there.
class Config {
public:
    Config(const std::string& name, const char* variable, const json& changes)
        : variable_(variable) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + name + ".json");
        auto config = json::parse(in);
        config.merge_patch(changes);
        const auto path =
            ::testing::TempDir() + "reallocation_" + changes.value("amf_name", name) + ".json";
        std::ofstream(path) << config.dump(2);
        ::setenv(variable, path.c_str(), 1);
    }
    ~Config() { ::unsetenv(variable_); }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;

private:
    const char* variable_;
};

class AmfReallocationE2E : public ::testing::Test {
protected:
    // The seeded subscriber has slice 1 / 000001; only the second AMF serves it.
    void start(const json& nssf_changes = json::object()) {
        {
            const Config config("nssf", "NSSF_CONFIG_FILE", nssf_changes);
            nssf_.emplace(NSSF_PATH);
        }
        {
            const Config config("amf",
                                "AMF_CONFIG_FILE",
                                {{"amf_name", "first-amf"},
                                 {"supported_slices", json::array({{{"sst", 2}}})},
                                 {"nssf_slices", kSlices}});
            first_.emplace(AMF_PATH);
        }
        {
            const char* const set = std::getenv("AMF_REDIS_URL");
            const std::string given = set != nullptr ? set : "";
            std::ifstream in(CONFIG_DIR "/amf.json");
            const auto server =
                given.empty() ? json::parse(in).at("redis_url").get<std::string>() : given;
            ::setenv("AMF_REDIS_URL", (server + "/1").c_str(), 1); // a database of its own
            const Config config("amf",
                                "AMF_CONFIG_FILE",
                                {{"amf_name", "second-amf"},
                                 {"port", 7978},
                                 {"metrics_bind_address", "0.0.0.0:9565"},
                                 {"ngap_bind_address", kSecondAmf},
                                 {"amf_set_id", 1},
                                 {"state_name", "amf-0933"},
                                 {"nssf_slices", kSlices}});
            second_.emplace(AMF_PATH);
            given.empty() ? ::unsetenv("AMF_REDIS_URL")
                          : ::setenv("AMF_REDIS_URL", given.c_str(), 1);
        }
        for (const std::uint16_t port : {7801, 7781, 7780, 7782, 7783, 7778, 7978}) {
            ASSERT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
        ASSERT_TRUE(nf_test::wait_registered("NSSF", "nnssf-nsselection"));
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-comm"));
        ASSERT_TRUE(nf_test::wait_registered("AUSF", "nausf-auth"));
        ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-ueau")); // the AUSF asks it
        nf_test::attach_test_tokens(client_);
        for (int i = 0; amfs() < 2 && i < 100; ++i) {
            std::this_thread::sleep_for(100ms);
        }
        ASSERT_EQ(amfs(), 2U);
        ASSERT_EQ(amfs("&amf-region-id=00&amf-set-id=001"), 1U);
        ASSERT_EQ(amfs("&amf-region-id=01&amf-set-id=001"), 0U);
    }

    std::size_t amfs(const std::string& more = "") {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7777/nnrf-disc/v1/nf-instances?target-nf-type=AMF"
                  "&requester-nf-type=AMF" +
                  more;
        const auto resp = client_.send(req);
        const auto body =
            resp.has_value() ? json::parse(resp->body, nullptr, false) : json(nullptr);
        return body.is_object() ? body.value("nfInstances", json::array()).size() : 0;
    }

    static void connect(NgapTestGnb& gnb, const char* amf) {
        gnb.slice_sd = {0, 0, 1};
        ASSERT_TRUE(gnb.connect(amf, kN2));
        ASSERT_TRUE(gnb.ng_setup(kGnb, 1));
    }

    // Up to the SECURITY MODE COMPLETE, at the first AMF.
    void register_at_first(NgapTestGnb& gnb) {
        const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
        gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
        NgapTestGnb::DownlinkNas nas;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
        const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
        ASSERT_TRUE(challenge.has_value());
        const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
        ASSERT_TRUE(res_star.has_value());
        gnb.send_raw(gnb.build_uplink_nas_transport(
            nas.amf_ue_id, kRanUeId, nf_test::build_authentication_response(*res_star)));
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
        keys_ = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
        auto whole = request;
        whole.insert(whole.end(), {0x2F, 5, 4, 1, 0, 0, 1}); // Requested NSSAI: 1 / 000001
        gnb.send_raw(gnb.build_uplink_nas_transport(
            nas.amf_ue_id, kRanUeId, nf_test::build_security_mode_complete(keys_, 0, whole)));
    }

    static inline const json kSlices{
        {"report_availability", true}, {"refresh_seconds", 5}, {"ask_at_registration", true}};
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess udr_{UDR_PATH};
    nf_test::SpawnedProcess udm_{UDM_PATH};
    nf_test::SpawnedProcess ausf_{AUSF_PATH};
    nf_test::SpawnedProcess pcf_{PCF_PATH};
    std::optional<nf_test::SpawnedProcess> nssf_, first_, second_;
    nf_test::NasKeys keys_;
    sbi_core::http2::Client client_{{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                     .key_path = CERTS_DIR "/hello-nf/key.pem",
                                     .ca_path = CERTS_DIR "/ca/ca.crt",
                                     .verify = {}}};
};

TEST_F(AmfReallocationE2E, TheUeGoesOnAtTheAmfOfItsSlice) {
    ASSERT_NO_FATAL_FAILURE(start());
    NgapTestGnb to_first;
    NgapTestGnb to_second;
    ASSERT_NO_FATAL_FAILURE(connect(to_first, kFirstAmf));
    ASSERT_NO_FATAL_FAILURE(connect(to_second, kSecondAmf));
    std::this_thread::sleep_for(1s); // the second AMF's report reaches the NSSF
    ASSERT_NO_FATAL_FAILURE(register_at_first(to_first));

    // The answer comes from the second AMF, for the same UE of the gNB, and names the first.
    const auto answer = to_second.receive_raw();
    NgapTestGnb::InitialContextSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(answer, setup));
    EXPECT_EQ(setup.ran_ue_id, kRanUeId);
    EXPECT_EQ(setup.old_amf, "first-amf");
    EXPECT_EQ(setup.sst, 1);
    const auto accept = nf_test::open_secured_downlink(keys_, 1, setup.nas_pdu);
    ASSERT_TRUE(accept.has_value()) << "not the security context of the first AMF";
    EXPECT_EQ(accept->at(2), 0x42) << "expected a REGISTRATION ACCEPT";
    const auto guti = nf_test::extract_guti_from_registration_accept(*accept);
    ASSERT_TRUE(guti.has_value());
    EXPECT_EQ(guti->at(5) << 2 | guti->at(6) >> 6, 1) << "the 5G-GUTI is of the second AMF's set";

    // And it goes on there.
    to_second.send_raw(
        NgapTestGnb::build_initial_context_setup_response(setup.amf_ue_id, kRanUeId));
    to_second.send_raw(to_second.build_uplink_nas_transport(
        setup.amf_ue_id, kRanUeId, nf_test::build_registration_complete(keys_, 1)));
    std::this_thread::sleep_for(500ms);
    to_second.send_raw(to_second.build_initial_ue_message(
        kRanUeId + 1,
        nf_test::build_service_request(keys_, 2, *guti, /*service_type: signalling*/ 0)));
    NgapTestGnb::DownlinkNas again;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(to_second.receive_raw(), again));
    const auto served = nf_test::open_secured_downlink(keys_, 2, again.nas_pdu);
    ASSERT_TRUE(served.has_value());
    EXPECT_EQ(served->at(2), 0x4E) << "expected a SERVICE ACCEPT";
}

TEST_F(AmfReallocationE2E, ItStaysWhenTheOtherAmfHasNoWayToItsBaseStation) {
    // The operator says that the second AMF's set serves the slice, everywhere.
    ASSERT_NO_FATAL_FAILURE(
        start({{"network_slices",
                json::array({{{"sNssai", {{"sst", 1}, {"sd", "000001"}}},
                              {"amf_sets", json::array({"999-70-00-001"})}}})}}));
    NgapTestGnb gnb;
    ASSERT_NO_FATAL_FAILURE(connect(gnb, kFirstAmf));
    ASSERT_NO_FATAL_FAILURE(register_at_first(gnb));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto plain = nf_test::open_secured_downlink(keys_, 1, nas.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->at(2), 0x44) << "expected a REGISTRATION REJECT";
    EXPECT_EQ(plain->at(3), 62) << "expected 'no network slices available'";
}

} // namespace
