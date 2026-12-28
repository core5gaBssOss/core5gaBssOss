// ADR-0935: a slice subnet of the 5G core, from the order at nssms to a phone that uses it: real
// NRF, NSSF, NSACF, UDR, UDM, AUSF, PCF, AMF and nssms. The test is the consumer, the gNB, the
// phone and the one who gets the notifications. The seeded subscriber has slice 1 / 000001, which
// no function has at first. ADR-0936: the same from a TMF640 Service, through provisioning and
// nsms.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "mns_core/prov_mns.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;
using namespace std::chrono_literals;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr const char* kManager = "https://127.0.0.1:7847";
constexpr const char* kProfiles = "https://127.0.0.1:7847/NSSProvMnS/v18/SliceProfiles";
constexpr unsigned short kReceiverPort = 17935;
const json kOnlySliceTwo = json::array({{{"sst", 2}}});

json slice_profile() {
    return {{"plmnInfoList",
             json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                           {"snssai", {{"sst", 1}, {"sd", "000001"}}}}})},
            {"cNSliceSubnetProfile",
             {{"maxNumberofUEs", {{"3GPPNoOfUEs", 10}}}, {"maxNumberOfPDUSessions", 20}}}};
}

// config/<name>.json with changes, for the program that starts while this object is there.
class Config {
public:
    Config(const std::string& name, const char* variable, const json& changes)
        : variable_(variable) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + name + ".json");
        auto config = json::parse(in);
        config.merge_patch(changes);
        const auto path = ::testing::TempDir() + "slice_management_" + name + ".json";
        std::ofstream(path) << config.dump(2);
        ::setenv(variable, path.c_str(), 1);
    }
    ~Config() { ::unsetenv(variable_); }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;

private:
    const char* variable_;
};

// notificationRecipientAddress.
class Receiver {
public:
    Receiver()
        : server_(ioc_,
                  "127.0.0.1",
                  kReceiverPort,
                  {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                   .ca_path = CERTS_DIR "/ca/ca.crt",
                   .verify = {}}) {
        server_.add_route("POST", "/notes", [this](const Request& req) {
            const std::lock_guard lock(mutex_);
            notes_.push_back(json::parse(req.body));
            Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    std::vector<json> notes(const std::string& type) {
        const std::lock_guard lock(mutex_);
        std::vector<json> out;
        std::ranges::copy_if(notes_, std::back_inserter(out), [&](const json& note) {
            return note.at("notificationType") == json(type);
        });
        return out;
    }

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_{
        ioc_.get_executor()};
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    std::vector<json> notes_;
    std::thread thread_;
};

sbi_core::http2::Client client_of(const std::string& name) {
    return sbi_core::http2::Client({.cert_path = std::string(CERTS_DIR) + "/" + name + "/cert.pem",
                                    .key_path = std::string(CERTS_DIR) + "/" + name + "/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
}

class SliceManagementE2E : public ::testing::Test {
protected:
    void SetUp() override {
        {
            const Config config("nssf",
                                "NSSF_CONFIG_FILE",
                                {{"network_slices", json::array({{{"sNssai", {{"sst", 2}}}}})}});
            nssf_.emplace(NSSF_PATH);
        }
        {
            const Config config(
                "nsacf",
                "NSACF_CONFIG_FILE",
                {{"slices", json::array({{{"sst", 2}, {"max_ues", 5}, {"max_pdus", 5}}})}});
            nsacf_.emplace(NSACF_PATH);
        }
        {
            const Config config("amf",
                                "AMF_CONFIG_FILE",
                                {{"supported_slices", kOnlySliceTwo},
                                 {"nssf_slices", {{"ask_at_registration", false}}}});
            amf_.emplace(AMF_PATH);
        }
        start_manager();
        for (const int port : {7801, 7797, 7781, 7780, 7782, 7783, 7778, 7847}) {
            ASSERT_TRUE(nf_test::wait_tcp_listening(static_cast<std::uint16_t>(port))) << port;
        }
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-comm"));
        ASSERT_TRUE(nf_test::wait_registered("NSACF", "nnsacf-nsac"));
        ASSERT_TRUE(nf_test::wait_registered("AUSF", "nausf-auth"));
        // The AUSF gets a token for the UDM only then.
        ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-ueau"));
    }
    void start_manager() {
        const Config config("nssms",
                            "NSSMS_CONFIG_FILE",
                            {{"state_name",
                              "nssms-test-" + std::to_string(::getpid()) + "-" +
                                  ::testing::UnitTest::GetInstance()->current_test_info()->name()},
                             {"reapply_seconds", 1},
                             {"manager_certificate_names", json::array({"hello-nf", "nsms"})}});
        nssms_.emplace(NSSMS_PATH);
    }

    std::pair<long, json> call(const std::string& method,
                               const std::string& url,
                               const json& body = nullptr,
                               const std::string& type = "application/json") {
        ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        EXPECT_TRUE(resp.has_value()) << method << " " << url << ": " << resp.error();
        if (!resp.has_value()) {
            return {0, nullptr};
        }
        const auto location = resp->headers.find("location");
        location_ = location == resp->headers.end() ? "" : location->second;
        return {resp->status, json::parse(resp->body, nullptr, false)};
    }
    static std::string object(const std::string& path) {
        return std::string(kManager) + mns::kProvRoot + "/" + path;
    }
    // The controller of a profile, once its status is `status`.
    json controller(const std::string& profile_id, const char* status) {
        const auto url = object("SubNetwork=core?scope=") +
                         sbi_core::uri::encode_query_value(
                             json{{"scopeType", "BASE_NTH_LEVEL"}, {"scopeLevel", 1}}.dump()) +
                         "&attributes=sliceProfileId,processMonitor,networkSliceSubnetRef";
        json last;
        for (int i = 0; i < 100; ++i) {
            last = call("GET", url).second;
            for (const auto& each : last.value("NetworkSliceSubnetController", json::array())) {
                if (each.at("attributes").at("sliceProfileId") == json(profile_id) &&
                    each.at("attributes").at("processMonitor").at("status") == json(status)) {
                    return each;
                }
            }
            std::this_thread::sleep_for(100ms);
        }
        ADD_FAILURE() << "no " << status << " in " << last.dump();
        return {};
    }

    // The next AMF CONFIGURATION UPDATE; its SSTs.
    std::vector<std::uint8_t> told_to_gnb() {
        for (int i = 0; i < 10; ++i) {
            const auto pdu = gnb_.receive_raw();
            if (pdu.empty()) {
                break;
            }
            if (const auto ssts = NgapTestGnb::ssts_of_amf_configuration_update(pdu)) {
                gnb_.send_raw(NgapTestGnb::build_amf_configuration_update_acknowledge());
                return *ssts;
            }
        }
        ADD_FAILURE() << "no AMF CONFIGURATION UPDATE";
        return {};
    }
    // The 5GMM message type that answers the registration, and its first octet after that.
    std::pair<int, int> register_phone(std::uint32_t ran_ue_id) {
        const auto next = [&]() -> std::optional<NgapTestGnb::DownlinkNas> {
            for (int i = 0; i < 10; ++i) {
                const auto pdu = gnb_.receive_raw();
                NgapTestGnb::DownlinkNas nas;
                if (pdu.empty()) {
                    return std::nullopt;
                }
                if (NgapTestGnb::extract_downlink_nas(pdu, nas)) {
                    return nas;
                }
            }
            return std::nullopt;
        };
        const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
        gnb_.send_raw(gnb_.build_initial_ue_message(ran_ue_id, request));
        auto nas = next();
        const auto challenge =
            nas.has_value() ? nf_test::parse_authentication_request(nas->nas_pdu) : std::nullopt;
        if (!challenge.has_value()) {
            return {};
        }
        gnb_.send_raw(gnb_.build_uplink_nas_transport(
            nas->amf_ue_id,
            ran_ue_id,
            nf_test::build_authentication_response(
                nf_test::compute_res_star(*challenge, kServingNetworkName).value())));
        nas = next();
        if (!nas.has_value()) {
            return {};
        }
        const auto keys =
            nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
        auto whole = request;
        whole.insert(whole.end(), {0x2F, 5, 4, 1, 0, 0, 1}); // Requested NSSAI: 1 / 000001
        gnb_.send_raw(gnb_.build_uplink_nas_transport(
            nas->amf_ue_id, ran_ue_id, nf_test::build_security_mode_complete(keys, 0, whole)));
        nas = next();
        const auto plain =
            nas.has_value() ? nf_test::open_secured_downlink(keys, 1, nas->nas_pdu) : std::nullopt;
        return plain.has_value() ? std::pair<int, int>{plain->at(2), plain->at(3)}
                                 : std::pair<int, int>{};
    }

    Receiver receiver_;
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess udr_{UDR_PATH};
    nf_test::SpawnedProcess udm_{UDM_PATH};
    nf_test::SpawnedProcess ausf_{AUSF_PATH};
    nf_test::SpawnedProcess pcf_{PCF_PATH};
    std::optional<nf_test::SpawnedProcess> nssf_, nsacf_, amf_, nssms_;
    sbi_core::http2::Client client_ = client_of("hello-nf");
    std::string location_;
    NgapTestGnb gnb_;
};

TEST_F(SliceManagementE2E, APhoneUsesASliceFromItsOrderToItsEnd) {
    ASSERT_TRUE(gnb_.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb_.ng_setup(0x935));
    EXPECT_EQ(register_phone(1), std::pair(0x44, 62)) << "expected 'no network slices available'";

    // Somebody listens to all that happens.
    ASSERT_EQ(call("POST",
                   object("SubNetwork=core"),
                   {{"id", nullptr},
                    {"objectClass", "NtfSubscriptionControl"},
                    {"attributes",
                     {{"notificationRecipientAddress",
                       "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/notes"}}}})
                  .first,
              201);
    EXPECT_EQ(location_.rfind(object("SubNetwork=core/NtfSubscriptionControl="), 0), 0U)
        << location_;
    ASSERT_EQ(call("GET", location_).first, 200);

    // The order: the NSSF, the NSACF and the AMF get the slice, and the AMF tells the gNB.
    const auto [status, id] = call("POST", kProfiles, slice_profile());
    ASSERT_EQ(status, 201) << id;
    ASSERT_TRUE(id.is_string());
    EXPECT_EQ(location_, std::string(kProfiles) + "/" + id.get<std::string>());
    EXPECT_EQ(told_to_gnb(), (std::vector<std::uint8_t>{2, 1}));
    const auto done = controller(id, "FINSHED");
    ASSERT_FALSE(done.is_null());
    EXPECT_EQ(register_phone(2).first, 0x42) << "expected a REGISTRATION ACCEPT";

    // Another start of the manager still knows it.
    nssms_.reset();
    start_manager();
    ASSERT_TRUE(nf_test::wait_tcp_listening(7847));
    const auto subnet = done.at("attributes").at("networkSliceSubnetRef").get<std::string>();
    auto path = subnet;
    std::ranges::replace(path, ',', '/');
    const auto found = call("GET", object(path));
    ASSERT_EQ(found.first, 200);
    EXPECT_EQ(found.second.at("objectInstance"), subnet);
    EXPECT_EQ(found.second.at("attributes").at("sliceProfileList").at(0).at("sliceProfileId"), id);

    // The end of it.
    const auto one = std::string(kProfiles) + "/" + id.get<std::string>();
    EXPECT_EQ(call("DELETE", one).first, 400) << "networkSliceSubnetDN is mandatory";
    EXPECT_EQ(call("DELETE", one + "?networkSliceSubnetDN=" + subnet).first, 204);
    EXPECT_EQ(told_to_gnb(), std::vector<std::uint8_t>{2});
    EXPECT_EQ(call("GET", object(path)).first, 404);
    EXPECT_EQ(register_phone(3), std::pair(0x44, 62));

    for (int i = 0; i < 50 && receiver_.notes("notifyMOIDeletion").size() < 2; ++i) {
        std::this_thread::sleep_for(100ms);
    }
    // The subscription itself, the controller and the slice subnet; then the end of the last two.
    ASSERT_EQ(receiver_.notes("notifyMOICreation").size(), 3U);
    EXPECT_EQ(receiver_.notes("notifyMOIDeletion").size(), 2U);
    EXPECT_FALSE(receiver_.notes("notifyMOIAttributeValueChanges").empty());
    for (const char* name : {"href", "notificationId", "eventTime", "systemDN", "attributeList"}) {
        EXPECT_TRUE(receiver_.notes("notifyMOICreation").at(0).contains(name)) << name;
    }
}

TEST_F(SliceManagementE2E, TheRulesOfTheProvisioningService) {
    const auto [status, id] = call("POST", kProfiles, slice_profile());
    ASSERT_EQ(status, 201) << id;
    const auto made = controller(id, "FINSHED");
    ASSERT_FALSE(made.is_null());
    auto path = made.at("objectInstance").get<std::string>();
    const auto name = path.substr(path.rfind('=') + 1);
    std::ranges::replace(path, ',', '/');
    const auto url = object(path);

    const json lock{{"id", name}, {"attributes", {{"administrativeState", "LOCKED"}}}};
    const char* const merge = "application/merge-patch+json";
    EXPECT_EQ(call("PATCH", url, lock).first, 415);
    EXPECT_EQ(call("PATCH", url, lock, "application/3gpp-merge-patch+json").first, 415);
    EXPECT_EQ(call("PATCH", url, {{"attributes", json::object()}}, merge).first, 400) << "no id";
    const auto locked = call("PATCH", url, lock, merge);
    EXPECT_EQ(locked.first, 200) << locked.second;
    EXPECT_EQ(locked.second.at("attributes").at("administrativeState"), "LOCKED");
    const auto unlocked = call("PATCH",
                               url,
                               json::array({{{"op", "replace"},
                                             {"path", "/attributes/administrativeState"},
                                             {"value", "UNLOCKED"}}}),
                               "application/json-patch+json");
    EXPECT_EQ(unlocked.second.at("attributes").at("administrativeState"), "UNLOCKED");
    const auto own =
        call("PATCH", url, {{"id", name}, {"attributes", {{"sliceProfileId", "mine"}}}}, merge);
    EXPECT_EQ(own.first, 403);
    EXPECT_EQ(own.second.at("reason"), "ATTRIBUTE_NOT_WRITABLE");
    EXPECT_EQ(own.second.at("badAttributes"), json::array({"#/attributes/sliceProfileId"}));

    const auto unknown = call(
        "POST", object("SubNetwork=core"), {{"id", nullptr}, {"objectClass", "GnbDuFunction"}});
    EXPECT_EQ(unknown.first, 400);
    EXPECT_EQ(unknown.second.at("reason"), "NEW_OBJECT_CLASS_NAME_INVALID");
    EXPECT_EQ(call("DELETE", object("SubNetwork=core")).first, 409) << "it is no leaf";
    EXPECT_EQ(call("GET", object("SubNetwork=other")).first, 404);
    EXPECT_EQ(call("GET", object("SubNetwork=core?filter=x")).second.at("reason"),
              "QUERY_PARAMS_TOO_COMPLEX");
    EXPECT_EQ(call("GET", object("SubNetwork=core?scope=x")).second.at("reason"),
              "QUERY_PARAM_VALUES_INVALID");
    const auto capabilities =
        call("GET", object("SubNetwork=core/NetworkSliceSubnetProviderCapabilities=1"));
    EXPECT_EQ(capabilities.second.at("attributes").at("dLlatency"), 20);

    // With an ID of the consumer: PUT, twice. A job for the feasibility.
    const auto job = object("SubNetwork=core/FeasibilityCheckAndReservationJob=mine");
    const json wanted{{"id", "mine"},
                      {"objectClass", "FeasibilityCheckAndReservationJob"},
                      {"attributes", {{"profile", slice_profile()}}}};
    EXPECT_EQ(call("PUT", job, wanted).first, 201);
    const auto again = call("PUT", job, wanted);
    EXPECT_EQ(again.first, 200);
    EXPECT_EQ(again.second.at("attributes").at("feasibilityResult"), "INFEASIBLE")
        << "the slice is not shared";
    EXPECT_EQ(call("DELETE", job).first, 204);

    // Only managers, here and at the functions.
    auto stranger = client_of("smf");
    for (const auto& address :
         {object("SubNetwork=core"),
          std::string("https://127.0.0.1:7778/ProvMnS/v19/SubNetwork=core/ManagedElement=1/"
                      "AmfFunction=1")}) {
        ClientRequest req;
        req.method = "GET";
        req.url = address;
        const auto resp = stranger.send(req);
        ASSERT_TRUE(resp.has_value()) << resp.error();
        EXPECT_EQ(resp->status, 403) << address;
    }
}

// From the customer's order, a TMF640 Service.
class NetworkSliceOrder : public SliceManagementE2E {
protected:
    void SetUp() override {
        SliceManagementE2E::SetUp();
        start_slice_manager();
        {
            const Config config("provisioning",
                                "PROVISIONING_CONFIG_FILE",
                                {{"network_slices", {{"activation_seconds", 5}}}});
            provisioning_.emplace(PROVISIONING_PATH);
        }
        ASSERT_TRUE(nf_test::wait_tcp_listening(7848));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7802));
        ASSERT_TRUE(gnb_.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb_.ng_setup(0x936));
    }
    void start_slice_manager() {
        const Config config(
            "nsms",
            "NSMS_CONFIG_FILE",
            {{"state_name",
              "nsms-test-" + std::to_string(::getpid()) + "-" +
                  ::testing::UnitTest::GetInstance()->current_test_info()->name()},
             {"reapply_seconds", 1},
             {"manager_certificate_names", json::array({"provisioning", "hello-nf"})}});
        nsms_.emplace(NSMS_PATH);
    }
    static json characteristics(int ues) {
        return json::array(
            {{{"name", "plmnInfoList"}, {"value", slice_profile().at("plmnInfoList")}},
             {{"name", "maxNumberofUEs"}, {"value", {{"3GPPNoOfUEs", ues}}}},
             {{"name", "maxNumberofPDUSessions"}, {"value", {{"nOofPDUSessions", 20}}}}});
    }
    static json service(const char* state, int ues = 10) {
        return {{"category", "RFS"},
                {"state", state},
                {"serviceSpecification", {{"id", "rfs-network-slice"}}},
                {"serviceCharacteristic", characteristics(ues)}};
    }
    std::pair<long, json> patch(const std::string& href, const json& change) {
        return call("PATCH", kBss + href, change, "application/merge-patch+json");
    }
    json at_slice_manager(const std::string& path) {
        return call("GET", "https://127.0.0.1:7848" + std::string(mns::kProvRoot) + "/" + path)
            .second;
    }

    const std::string kBss = "https://127.0.0.1:7802";
    const std::string kServices = kBss + "/tmf-api/ServiceActivationAndConfiguration/v4/service";
    std::optional<nf_test::SpawnedProcess> nsms_, provisioning_;
};

TEST_F(NetworkSliceOrder, ACustomersOrderBringsTheSliceAndItsEndTakesIt) {
    EXPECT_EQ(register_phone(1), std::pair(0x44, 62));
    const auto [status, made] = call("POST", kServices, service("active"));
    ASSERT_EQ(status, 201) << made;
    EXPECT_EQ(told_to_gnb(), (std::vector<std::uint8_t>{2, 1}));
    EXPECT_EQ(register_phone(2).first, 0x42) << "expected a REGISTRATION ACCEPT";

    // The Service names the slice, and the slice the core's slice subnet.
    const auto href = made.at("href").get<std::string>();
    EXPECT_EQ(call("GET", kBss + href).second, made);
    auto slice = made.at("supportingResource").at(0).at("id").get<std::string>();
    std::ranges::replace(slice, ',', '/');
    const auto object = at_slice_manager(slice).at("attributes");
    EXPECT_EQ(object.at("operationalState"), "ENABLED");
    EXPECT_TRUE(object.at("networkSliceSubnetRef")
                    .get<std::string>()
                    .starts_with("SubNetwork=core,NetworkSliceSubnet="));

    // Another start of the slice manager changes nothing.
    nsms_.reset();
    start_slice_manager();
    ASSERT_TRUE(nf_test::wait_tcp_listening(7848));

    // Out of the network and in again; more phones; what the core cannot do.
    EXPECT_EQ(patch(href, {{"state", "inactive"}}).second.value("state", ""), "inactive");
    EXPECT_EQ(told_to_gnb(), std::vector<std::uint8_t>{2});
    EXPECT_EQ(register_phone(3), std::pair(0x44, 62));
    EXPECT_EQ(patch(href, {{"state", "active"}}).first, 200);
    EXPECT_EQ(told_to_gnb(), (std::vector<std::uint8_t>{2, 1}));
    EXPECT_EQ(patch(href, {{"serviceCharacteristic", characteristics(15)}}).first, 200);
    const auto too_much = patch(href, {{"serviceCharacteristic", characteristics(200000)}});
    EXPECT_EQ(too_much.first, 409) << too_much.second;
    EXPECT_EQ(call("GET", kBss + href).second.at("serviceCharacteristic"), characteristics(15));
    EXPECT_EQ(patch(href, {{"state", "designed"}}).first, 400) << "the slice exists";
    EXPECT_EQ(register_phone(4).first, 0x42);

    EXPECT_EQ(call("DELETE", kBss + href).first, 204);
    EXPECT_EQ(told_to_gnb(), std::vector<std::uint8_t>{2});
    EXPECT_EQ(register_phone(5), std::pair(0x44, 62));
    EXPECT_EQ(call("GET", kBss + href).first, 404);
    EXPECT_EQ(at_slice_manager(slice).at("reason"), "OBJECT_NOT_FOUND");
}

TEST_F(NetworkSliceOrder, WhatTheNetworkCannotDoIsNotStored) {
    const auto count = [&] { return call("GET", kServices + "?limit=1000").second.size(); };
    const auto before = count();
    const auto checked = call("POST", kServices, service("feasibilityChecked"));
    ASSERT_EQ(checked.first, 201) << checked.second;
    EXPECT_EQ(call("POST", kServices, service("feasibilityChecked", 200000)).first, 409);
    EXPECT_EQ(call("POST", kServices, service("active", 200000)).first, 409);
    EXPECT_EQ(call("POST", kServices, service("reserved")).first, 400);

    // The checked one is ordered; another one of the same S-NSSAI is not possible then.
    const auto href = checked.second.at("href").get<std::string>();
    EXPECT_EQ(patch(href, {{"state", "active"}}).first, 200);
    EXPECT_EQ(call("POST", kServices, service("active")).first, 409);
    EXPECT_EQ(call("DELETE", kBss + href).first, 204);

    // A function does not answer: not in time, so the order is taken back.
    nsacf_.reset();
    EXPECT_EQ(call("POST", kServices, service("active")).first, 500);
    EXPECT_EQ(count(), before);

    // The direct way, TS 28.531 7.2 and 7.4.
    const std::string profiles = "https://127.0.0.1:7848/NSProvMnS/v18/ServiceProfiles";
    const auto ordered = call("POST",
                              profiles,
                              {{"plmnInfoList", slice_profile().at("plmnInfoList")},
                               {"maxNumberofUEs", {{"3GPPNoOfUEs", 10}}},
                               {"maxNumberofPDUSessions", {{"nOofPDUSessions", 20}}}});
    ASSERT_EQ(ordered.first, 201) << ordered.second;
    EXPECT_EQ(location_, profiles + "/" + ordered.second.get<std::string>());
    EXPECT_EQ(call("DELETE", location_ + "?networkSliceDN=SubNetwork=operator").first, 404);
}

} // namespace
