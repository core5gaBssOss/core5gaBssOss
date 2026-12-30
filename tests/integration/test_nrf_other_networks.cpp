// ADR-0915: N27, the NRFs of two networks, 001/01 and 001/02, and N31 (ADR-0916), their NSSFs,
// and N24 (ADR-0918), their PCFs, and N47 (ADR-0919), an SMF and the CHF of the other network, and
// N16 (ADR-0922), the SMFs of both. Real: two NRFs and two SEPPs (and two NSSFs or PCFs), so that
// every request between the networks goes over N32. The test is the AMF of network 01 and registers
// a UDM in network 02.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "scripted_upf.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

const std::string kNrf01 = "https://127.0.0.1:7777";
const std::string kNrf02 = "https://127.0.0.1:7877";
const std::string kSepp01 = "https://127.0.0.1:7820";
constexpr const char* kNrfOf02 = "https://nrf.5gc.mnc002.mcc001.3gppnetwork.org:7777";
constexpr const char* kCallbackHost = "amf.5gc.mnc001.mcc001.3gppnetwork.org:9443";
constexpr const char* kAmf = "00000000-0000-4000-8000-000000000915";
constexpr const char* kUdm = "00000000-0000-4000-8000-000000009151";
constexpr const char* kHiddenUdm = "00000000-0000-4000-8000-000000009152";

json plmn(const char* mnc) {
    return {{"mcc", "001"}, {"mnc", mnc}};
}

http2::TlsConfig tls(const std::string& nf) {
    return {.cert_path = CERTS_DIR "/" + nf + "/cert.pem",
            .key_path = CERTS_DIR "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class NrfOtherNetworks : public ::testing::Test {
protected:
    NrfOtherNetworks() : amf_server_(ioc_, "127.0.0.1", 0, tls("amf")) {
        amf_server_.add_route("POST", "/status", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            notified_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        amf_server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~NrfOtherNetworks() override {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }

    static json read(const char* file) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + file);
        return json::parse(in);
    }
    static nf_test::SpawnedProcess
    start(const char* path, const char* variable, const char* name, const json& config) {
        const auto file = std::string(::testing::TempDir()) + name + ".json";
        std::ofstream(file) << config.dump(2);
        ::setenv(variable, file.c_str(), 1);
        nf_test::SpawnedProcess out(path);
        ::unsetenv(variable);
        return out;
    }
    static json
    nrf_config(const char* own, const char* other, int port, int sepp_port, const char* cert) {
        auto out = read("nrf.json");
        out["port"] = port;
        out["metrics_bind_address"] = "127.0.0.1:" + std::to_string(port + 2000);
        out["home_plmns"] = json::array({plmn(own)});
        out["sepp_base_url"] = "https://127.0.0.1:" + std::to_string(sepp_port);
        out["sepp_certificate_names"] = json::array({cert});
        out["partner_networks"] = json::array(
            {{{"plmn", plmn(other)},
              {"nrf_api_root",
               "https://nrf.5gc.mnc0" + std::string(other) + ".mcc001.3gppnetwork.org:7777"}}});
        return out;
    }

    void SetUp() override {
        nrf01_.emplace(start(
            NRF_PATH, "NRF_CONFIG_FILE", "nrf01", nrf_config("01", "02", 7777, 7820, "sepp")));
        nrf02_.emplace(start(
            NRF_PATH, "NRF_CONFIG_FILE", "nrf02", nrf_config("02", "01", 7877, 7822, "sepp-b")));
        nf_test::wait_tcp_listening(7777);
        nf_test::wait_tcp_listening(7877);
        auto sepp01 = read("sepp.json");
        sepp01["local_nf_routes"][kCallbackHost] =
            "https://127.0.0.1:" + std::to_string(amf_server_.local_port());
        auto sepp02 = read("sepp.json");
        sepp02["port"] = 7822;
        sepp02["n32_port"] = 7823;
        sepp02["metrics_bind_address"] = "0.0.0.0:9495";
        sepp02["nrf_base_url"] = kNrf02;
        sepp02["fqdn"] = "sepp.5gc.mnc002.mcc001.3gppnetwork.org";
        sepp02["mnc"] = "02";
        sepp02["cert_path"] = "sepp-b/cert.pem";
        sepp02["key_path"] = "sepp-b/key.pem";
        sepp02["trust_anchors"][0]["plmns"] = json::array({plmn("01")});
        sepp02["peers"] = json::array({{{"fqdn", "sepp.5gc.mnc001.mcc001.3gppnetwork.org"},
                                        {"mcc", "001"},
                                        {"mnc", "01"},
                                        {"n32_api_root", "https://127.0.0.1:7821"},
                                        {"initiate", false}}});
        sepp02["local_nf_routes"] = {
            {"nrf.5gc.mnc002.mcc001.3gppnetwork.org:7777", kNrf02},
            {"nssf.5gc.mnc002.mcc001.3gppnetwork.org:7801", "https://127.0.0.1:7901"},
            {"pcf.5gc.mnc002.mcc001.3gppnetwork.org:7883", "https://127.0.0.1:7883"},
            {"chf.5gc.mnc002.mcc001.3gppnetwork.org:7884", "https://127.0.0.1:7884"},
            {"smf.5gc.mnc002.mcc001.3gppnetwork.org:7879", "https://127.0.0.1:7879"}};
        sepp01["local_nf_routes"]["smf.5gc.mnc001.mcc001.3gppnetwork.org:7779"] =
            "https://127.0.0.1:7779";
        sepp01["local_nf_routes"]["pcf.5gc.mnc001.mcc001.3gppnetwork.org:7783"] =
            "https://127.0.0.1:7783";
        sepp01_.emplace(start(SEPP_PATH, "SEPP_CONFIG_FILE", "sepp01", sepp01));
        sepp02_.emplace(start(SEPP_PATH, "SEPP_CONFIG_FILE", "sepp02", sepp02));

        const json amf{{"nfInstanceId", kAmf},
                       {"nfType", "AMF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", {"127.0.0.1"}}};
        ASSERT_EQ(put(kNrf01, amf), 201);
        ASSERT_EQ(put(kNrf02, udm(kUdm, true)), 201);
        ASSERT_EQ(put(kNrf02, udm(kHiddenUdm, false)), 201);
        token_ = json::parse(token({{"targetNfType", "NRF"}, {"scope", "nnrf-disc nnrf-nfm"}}).body)
                     .at("access_token")
                     .get<std::string>();
        // The two SEPPs have to agree first.
        ASSERT_TRUE(
            nf_test::wait_until_ready([this] { return discover("AMF").status == 200; }, 30s));
    }

    static json udm(const char* id, bool for_others) {
        json service{{"serviceInstanceId", "sdm"},
                     {"serviceName", "nudm-sdm"},
                     {"versions", {{{"apiVersionInUri", "v2"}, {"apiFullVersion", "2.4.0"}}}},
                     {"scheme", "https"},
                     {"nfServiceStatus", "REGISTERED"},
                     {"allowedNfTypes", {"AMF"}},
                     {"allowedPlmns", json::array({plmn("01")})},
                     {"ipEndPoints", {{{"ipv4Address", "10.2.0.1"}, {"port", 7781}}}}};
        json out{{"nfInstanceId", id},
                 {"nfType", "UDM"},
                 {"nfStatus", "REGISTERED"},
                 {"plmnList", json::array({plmn("02")})},
                 {"fqdn", "udm.internal"},
                 {"ipv4Addresses", {"10.2.0.1"}},
                 {"nfServices", json::array({service})}};
        if (for_others) {
            out["interPlmnFqdn"] = "udm.5gc.mnc002.mcc001.3gppnetwork.org";
        }
        return out;
    }

    http2::ClientResponse send(const std::string& method,
                               const std::string& url,
                               const std::string& body = {},
                               const std::string& type = "application/json",
                               const std::multimap<std::string, std::string>& headers = {}) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.insert(headers.begin(), headers.end());
        if (!body.empty()) {
            req.headers.emplace("content-type", type);
            req.body = body;
        }
        if (!token_.empty() && !headers.contains("authorization")) {
            req.headers.emplace("authorization", "Bearer " + token_);
        }
        const auto resp = client_.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    long put(const std::string& nrf, const json& profile) {
        return send("PUT",
                    nrf + "/nnrf-nfm/v1/nf-instances/" +
                        profile.at("nfInstanceId").get<std::string>(),
                    profile.dump())
            .status;
    }
    http2::ClientResponse discover(const std::string& requester, const json& target = plmn("02")) {
        return send("GET",
                    kNrf01 + "/nnrf-disc/v1/nf-instances?target-nf-type=UDM&requester-nf-type=" +
                        requester + "&target-plmn-list=" +
                        sbi_core::uri::encode_query_value(json::array({target}).dump()));
    }
    http2::ClientResponse token(std::map<std::string, std::string> form,
                                http2::Client* client = nullptr) {
        form.emplace("grant_type", "client_credentials");
        form.emplace("nfInstanceId", kAmf);
        form.emplace("nfType", "AMF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = kNrf01 + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        for (const auto& [name, value] : form) {
            req.body += (req.body.empty() ? "" : "&") + name + "=" +
                        sbi_core::uri::encode_query_value(value);
        }
        const auto resp = (client == nullptr ? client_ : *client).send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }

    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server amf_server_;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<json> notified_;
    http2::Client client_{tls("amf")};
    std::string token_;
    std::optional<nf_test::SpawnedProcess> nrf01_;
    std::optional<nf_test::SpawnedProcess> nrf02_;
    std::optional<nf_test::SpawnedProcess> sepp01_;
    std::optional<nf_test::SpawnedProcess> sepp02_;
};

TEST_F(NrfOtherNetworks, AnAmfFindsTheUdmOfAnotherNetworkByItsNameAndNoAddress) {
    const auto found = json::parse(discover("AMF").body);
    ASSERT_EQ(found.at("nfInstances").size(), 1U) << "the other UDM is for its own network";
    const auto& udm = found.at("nfInstances").at(0);
    EXPECT_EQ(udm.at("nfInstanceId"), kUdm);
    // ADR-1026: a name that only the other network's SEPP can read.
    const std::string hidden = ".hidden.5gc.mnc002.mcc001.3gppnetwork.org";
    EXPECT_TRUE(udm.at("fqdn").get<std::string>().ends_with(hidden)) << udm;
    EXPECT_TRUE(udm.at("nfServices").at(0).at("fqdn").get<std::string>().ends_with(hidden)) << udm;
    for (const char* inside : {"10.2.0.1", "udm.5gc", "7781", "ipEndPoints"}) {
        EXPECT_EQ(udm.dump().find(inside), std::string::npos) << inside << " in " << udm;
    }
    // The result is kept here, under an ID of this NRF.
    const auto kept =
        send("GET", kNrf01 + "/nnrf-disc/v1/searches/" + found.at("searchId").get<std::string>());
    EXPECT_EQ(kept.status, 200) << kept.body;

    EXPECT_TRUE(json::parse(discover("SMF").body).at("nfInstances").empty())
        << "allowedNfTypes is AMF";
    EXPECT_EQ(discover("AMF", plmn("03")).status, 404) << "no agreement";
}

TEST_F(NrfOtherNetworks, TheOtherNetworkGivesTheTokenAndThisOneChecksWhoAsks) {
    const std::map<std::string, std::string> form{{"targetNfType", "UDM"},
                                                  {"scope", "nudm-sdm"},
                                                  {"requesterPlmn", plmn("01").dump()},
                                                  {"targetPlmn", plmn("02").dump()}};
    const auto given = token(form);
    ASSERT_EQ(given.status, 200) << given.body;
    const auto claims = ::jwt::decode<::jwt::traits::nlohmann_json>(
                            json::parse(given.body).at("access_token").get<std::string>())
                            .get_payload_json();
    EXPECT_EQ(claims.at("sub"), kAmf);
    EXPECT_EQ(claims.at("scope"), "nudm-sdm");
    EXPECT_EQ(claims.at("consumerPlmnId"), plmn("01"));
    EXPECT_EQ(claims.at("producerPlmnId"), plmn("02"));

    auto other = form;
    other["scope"] = "nudm-uecm";
    const auto unknown = token(other);
    EXPECT_EQ(unknown.status, 400);
    EXPECT_EQ(json::parse(unknown.body).at("error"), "invalid_scope") << unknown.body;

    // The certificate of another NF: refused here, before the other network is asked.
    http2::Client stranger(tls("smf"));
    const auto refused = token(form, &stranger);
    EXPECT_EQ(refused.status, 400);
    EXPECT_EQ(json::parse(refused.body).at("error"), "invalid_client") << refused.body;
}

TEST_F(NrfOtherNetworks, AnAmfHearsOfChangesInAnotherNetwork) {
    const auto created =
        send("POST",
             kNrf01 + "/nnrf-nfm/v1/subscriptions",
             json{{"nfStatusNotificationUri", "https://" + std::string(kCallbackHost) + "/status"},
                  {"plmnId", plmn("02")},
                  {"reqNfType", "AMF"},
                  {"subscrCond", {{"nfType", "UDM"}}}}
                 .dump());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto id = json::parse(created.body).at("subscriptionId").get<std::string>();
    EXPECT_TRUE(id.starts_with("00102-")) << id;

    EXPECT_EQ(send("DELETE", kNrf02 + "/nnrf-nfm/v1/nf-instances/" + std::string(kUdm)).status,
              204);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [this] {
            const std::lock_guard lock(mutex_);
            return !notified_.empty();
        },
        10s));
    {
        const std::lock_guard lock(mutex_);
        ASSERT_FALSE(notified_.empty());
        EXPECT_EQ(notified_.front().at("event"), "NF_DEREGISTERED") << notified_.front();
    }
    const auto url = kNrf01 + "/nnrf-nfm/v1/subscriptions/" + id;
    EXPECT_EQ(send("DELETE", url).status, 204);
    EXPECT_EQ(send("DELETE", url).status, 404);
}

TEST_F(NrfOtherNetworks, AnotherNetworkCannotChangeOrListTheNfsNorPoseAsAThird) {
    const std::multimap<std::string, std::string> there{{"3gpp-Sbi-Target-apiRoot", kNrfOf02}};
    const auto path = "/nnrf-nfm/v1/nf-instances/" + std::string(kUdm);
    EXPECT_EQ(send("DELETE", kSepp01 + path, {}, {}, there).status, 403);
    EXPECT_EQ(send("GET", kSepp01 + "/nnrf-nfm/v1/nf-instances", {}, {}, there).status, 403);

    auto third = there;
    third.emplace("3gpp-Sbi-Originating-Network-Id", "001-03");
    const auto posing =
        send("GET", kSepp01 + "/nnrf-disc/v1/nf-instances?target-nf-type=UDM", {}, {}, third);
    EXPECT_EQ(posing.status, 403);
    EXPECT_EQ(json::parse(posing.body).value("cause", ""), "ORIGINATING_NETWORK_ID_MISMATCH")
        << posing.body;
}

// TS 23.502 4.3.2.2.3.3, option 1.
TEST_F(NrfOtherNetworks, TheVisitedNssfGetsTheSliceOfAHomeRoutedSessionFromTheHomeNssf) {
    const auto config = [](const char* own,
                           const char* other,
                           int port,
                           const std::string& nrf,
                           int sepp_port,
                           const char* cert) {
        auto out = read("nssf.json");
        out["port"] = port;
        out["metrics_bind_address"] = "127.0.0.1:" + std::to_string(port + 2000);
        out["nrf_base_url"] = nrf;
        out["home_plmns"] = json::array({plmn(own)});
        out["sepp_base_url"] = "https://127.0.0.1:" + std::to_string(sepp_port);
        out["sepp_certificate_names"] = json::array({cert});
        const auto name = ".5gc.mnc0" + std::string(other) + ".mcc001.3gppnetwork.org";
        out["partner_networks"] = json::array(
            {{{"plmn", plmn(other)}, {"nssf_api_root", "https://nssf" + name + ":7801"}}});
        out["inter_plmn_nrf_api_root"] =
            "https://nrf.5gc.mnc0" + std::string(own) + ".mcc001.3gppnetwork.org:7777";
        return out;
    };
    auto home = config("02", "01", 7901, kNrf02, 7822, "sepp-b");
    home["network_slices"] = json::array({{{"sNssai", {{"sst", 7}}}, {"nsi_id", "home-7"}}});
    auto visited = config("01", "02", 7801, kNrf01, 7820, "sepp");
    visited["network_slices"] =
        json::array({{{"sNssai", {{"sst", 1}}},
                      {"nsi_id", "visited-1"},
                      {"amf_sets", json::array({"001-01-01-001"})}},
                     {{"sNssai", {{"sst", 2}}}, {"amf_sets", json::array({"001-01-01-001"})}}});
    // ADR-0934
    visited["slice_mappings"] = json::array(
        {{{"homePlmnId", plmn("02")},
          {"mappingOfNssai",
           json::array({{{"servingSnssai", {{"sst", 1}}}, {"homeSnssai", {{"sst", 7}}}}})}}});
    visited["slice_restrictions"] =
        json::array({{{"homePlmnId", plmn("02")},
                      {"sNssaiList", json::array({{{"sst", 1}}})},
                      {"taiList", json::array({{{"plmnId", plmn("01")}, {"tac", "000009"}}})}}});
    const auto home_nssf = start(NSSF_PATH, "NSSF_CONFIG_FILE", "nssf02", home);
    const auto visited_nssf = start(NSSF_PATH, "NSSF_CONFIG_FILE", "nssf01", visited);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7901));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7801));
    const auto registered = [this](const std::string& nrf) {
        const auto found = send(
            "GET", nrf + "/nnrf-disc/v1/nf-instances?target-nf-type=NSSF&requester-nf-type=AMF");
        return found.status == 200 && !json::parse(found.body).at("nfInstances").empty();
    };
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return registered(kNrf01) && registered(kNrf02); }, 20s));

    const auto bearer =
        "Bearer " +
        json::parse(token({{"targetNfType", "NSSF"}, {"scope", "nnssf-nsselection"}}).body)
            .at("access_token")
            .get<std::string>();
    const auto ask = [&](const json& session,
                         const std::string& more,
                         const std::string& base = "https://127.0.0.1:7801",
                         std::multimap<std::string, std::string> headers = {}) {
        headers.emplace("authorization", bearer);
        return send("GET",
                    base + "/nnssf-nsselection/v2/network-slice-information?nf-type=AMF&nf-id=" +
                        std::string(kAmf) + "&slice-info-request-for-pdu-session=" +
                        sbi_core::uri::encode_query_value(session.dump()) + more,
                    {},
                    {},
                    headers);
    };
    const auto of = [](const char* mnc) {
        return "&home-plmn-id=" + sbi_core::uri::encode_query_value(plmn(mnc).dump());
    };
    const json roaming{{"sNssai", {{"sst", 1}}},
                       {"homeSnssai", {{"sst", 7}}},
                       {"roamingIndication", "HOME_ROUTED_ROAMING"}};
    http2::ClientResponse answer;
    nf_test::wait_until_ready([&] { return (answer = ask(roaming, of("02"))).status == 200; }, 10s);
    ASSERT_EQ(answer.status, 200) << answer.body;
    const auto nsi = json::parse(answer.body).at("nsiInformation");
    EXPECT_EQ(nsi.at("nsiId"), "home-7");
    // ADR-1026: the home network's NRF, under a name that only its SEPP can read.
    EXPECT_TRUE(nsi.at("nrfId").get<std::string>().ends_with(
        ".hidden.5gc.mnc002.mcc001.3gppnetwork.org/nnrf-disc/v1"))
        << nsi;

    // A session with local breakout uses the visited network's slice.
    auto local = roaming;
    local["roamingIndication"] = "LOCAL_BREAKOUT";
    EXPECT_EQ(json::parse(ask(local, of("02")).body).at("nsiInformation").at("nsiId"), "visited-1");

    // The home network's refusal reaches the AMF.
    auto unknown = roaming;
    unknown["homeSnssai"] = {{"sst", 8}};
    const auto refused = ask(unknown, of("02"));
    EXPECT_EQ(refused.status, 403);
    EXPECT_EQ(json::parse(refused.body).at("cause"), "SNSSAI_NOT_SUPPORTED") << refused.body;
    EXPECT_EQ(ask(roaming, of("03")).status, 403) << "no agreement";
    auto unmapped = roaming;
    unmapped.erase("homeSnssai");
    EXPECT_EQ(ask(unmapped, of("02")).status, 400);

    // ADR-0934: the registration of a visitor, in its home network's slice 7.
    const auto registration = [&](const json& info, const char* tac) {
        return send(
            "GET",
            std::string("https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information") +
                "?nf-type=AMF&nf-id=" + kAmf + of("02") + "&slice-info-request-for-registration=" +
                sbi_core::uri::encode_query_value(info.dump()) + "&tai=" +
                sbi_core::uri::encode_query_value(
                    json{{"plmnId", plmn("01")}, {"tac", tac}}.dump()),
            {},
            {},
            {{"authorization", bearer}});
    };
    const json visitor{
        {"subscribedNssai",
         json::array({{{"subscribedSnssai", {{"sst", 7}}}, {"defaultIndication", true}},
                      {{"subscribedSnssai", {{"sst", 2}}}}})}};
    const auto welcome = registration(visitor, "000001");
    ASSERT_EQ(welcome.status, 200) << welcome.body;
    const auto told = json::parse(welcome.body);
    EXPECT_EQ(told.at("allowedNssaiList").at(0).at("allowedSnssaiList"),
              json::array({{{"allowedSnssai", {{"sst", 1}}}, {"mappedHomeSnssai", {{"sst", 7}}}}}));
    EXPECT_EQ(told.at("configuredNssai").size(), 2U) << "slice 2 has a standard value";
    EXPECT_EQ(told.value("targetAmfSet", ""), "001-01-01-001");
    EXPECT_EQ(registration(visitor, "000009").status, 403) << "restricted there";
    const json map{{"requestMapping", true},
                   {"sNssaiForMapping", json::array({{{"sst", 7}}, {{"sst", 8}}})}};
    const auto mapped = registration(map, "000001");
    ASSERT_EQ(mapped.status, 200) << mapped.body;
    EXPECT_EQ(json::parse(mapped.body).at("rejectedNssaiInPlmn"), json::array({{{"sst", 8}}}));

    // Another network asks only for home routed sessions.
    EXPECT_EQ(
        ask(local,
            "",
            kSepp01,
            {{"3gpp-Sbi-Target-apiRoot", "https://nssf.5gc.mnc002.mcc001.3gppnetwork.org:7801"}})
            .status,
        403);
}

// TS 23.502 4.16.11 to 4.16.13: the visited PCF has no policies for a visitor and gets them from
// the home PCF. The test is the visited AMF and the UE, and the UDM and the UDR of the home
// network.
TEST_F(NrfOtherNetworks, AVisitorGetsTheUePoliciesOfItsHomeNetwork) {
    const std::string supi = "imsi-001020000000918";
    const auto answer = [](int status, const json& body) {
        auto resp = http2::Response::json(status, body.dump());
        if (status == 201) {
            resp.headers.emplace("location", "https://127.0.0.1:1/nudr-dr/v2/x/1");
        }
        return resp;
    };
    std::mutex mutex;
    std::vector<std::string> for_ue; // UE policy messages at the AMF
    std::vector<json> updates;       // PolicyUpdates at the AMF
    json n1_subscription;
    int n1n2_status = 200;
    boost::asio::io_context ioc;
    http2::Server peers(ioc, "127.0.0.1", 0, tls("amf"));
    peers.add_route("GET", "/nudm-sdm/v2/{supi}/v2x-data", [&](const http2::Request&) {
        return answer(200, {{"nrV2xServicesAuth", {{"vehicleUeAuth", "AUTHORIZED"}}}});
    });
    peers.add_route(
        "GET", "/nudr-dr/v2/application-data/serviceParamData", [&](const http2::Request&) {
            return answer(200, json::array({{{"supi", supi}, {"paramOverPc5", "AQID"}}}));
        });
    peers.add_route("POST",
                    "/nudr-dr/v2/application-data/subs-to-notify",
                    [&](const http2::Request& req) { return answer(201, json::parse(req.body)); });
    peers.add_route("POST",
                    "/namf-comm/v1/ue-contexts/{id}/n1-n2-messages/subscriptions",
                    [&](const http2::Request& req) {
                        const std::lock_guard lock(mutex);
                        n1_subscription = json::parse(req.body);
                        return answer(201, {{"n1n2NotifySubscriptionId", "1"}});
                    });
    peers.add_route(
        "POST", "/namf-comm/v1/ue-contexts/{id}/n1-n2-messages", [&](const http2::Request& req) {
            const auto parts =
                sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
            const std::lock_guard lock(mutex);
            for_ue.push_back(parts.has_value() && parts->size() == 2 ? parts->at(1).body : "");
            return answer(n1n2_status, {{"cause", "N1_N2_TRANSFER_INITIATED"}});
        });
    peers.add_route("POST", "/amf/update", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        updates.push_back(json::parse(req.body));
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
    peers.start();
    std::thread serving([&ioc] { ioc.run(); });
    const std::string peer = "https://127.0.0.1:" + std::to_string(peers.local_port());

    const auto config = [&peer](const char* own, const char* other, int port, bool home) {
        auto out = read("pcf.json");
        const auto name = [](const char* mnc) {
            return "pcf.5gc.mnc0" + std::string(mnc) + ".mcc001.3gppnetwork.org";
        };
        out["port"] = port;
        out["metrics_bind_address"] = "127.0.0.1:" + std::to_string(port + 2000);
        out["self_base_url"] = "https://127.0.0.1:" + std::to_string(port);
        out["nrf_base_url"] = home ? kNrf02 : kNrf01;
        for (const char* key : {"udr_base_url", "udm_base_url", "amf_base_url"}) {
            out[key] = peer;
        }
        out["home_plmns"] = json::array({plmn(own)});
        out["sepp_base_url"] = home ? "https://127.0.0.1:7822" : "https://127.0.0.1:7820";
        out["sepp_certificate_names"] = json::array({home ? "sepp-b" : "sepp"});
        out["inter_plmn_fqdn"] = name(own);
        out["partner_networks"] =
            json::array({{{"plmn", plmn(other)},
                          {"pcf_api_root",
                           "https://" + name(other) + ":" + std::to_string(home ? 7783 : 7883)}}});
        return out;
    };
    // The PCFs get tokens for what is registered.
    for (const auto& [nrf, type, service] :
         {std::array{kNrf01, std::string("AMF"), std::string("namf-comm")},
          {kNrf02, "UDM", "nudm-sdm"},
          {kNrf02, "UDR", "nudr-dr"}}) {
        auto profile = udm(kUdm, false);
        profile["nfInstanceId"] = type == "UDM"   ? "00000000-0000-4000-8000-000000091801"
                                  : type == "UDR" ? "00000000-0000-4000-8000-000000091802"
                                                  : "00000000-0000-4000-8000-000000091803";
        profile["nfType"] = type;
        profile.erase("plmnList");
        auto& entry = profile["nfServices"][0];
        entry["serviceName"] = service;
        entry.erase("allowedPlmns");
        entry.erase("allowedNfTypes");
        ASSERT_EQ(put(nrf, profile), 201);
    }
    std::optional home_pcf =
        start(PCF_PATH, "PCF_CONFIG_FILE", "pcf02", config("02", "01", 7883, true));
    std::optional visited_pcf =
        start(PCF_PATH, "PCF_CONFIG_FILE", "pcf01", config("01", "02", 7783, false));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7883));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7783));
    const auto registered = [this](const std::string& nrf) {
        const auto found = send(
            "GET", nrf + "/nnrf-disc/v1/nf-instances?target-nf-type=PCF&requester-nf-type=AMF");
        return found.status == 200 && !json::parse(found.body).at("nfInstances").empty();
    };
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return registered(kNrf01) && registered(kNrf02); }, 20s));
    token_ = json::parse(token({{"targetNfType", "PCF"}, {"scope", "npcf-ue-policy-control"}}).body)
                 .at("access_token")
                 .get<std::string>();

    // MANAGE UE POLICY COMMAND (TS 24.501 D.5.1) with the V2X policy of network 001-02.
    const auto command = [](const std::string& message) {
        return message.size() > 2 ? message.substr(1) : std::string{};
    };
    const std::string expected{"\x01\x00\x12\x00\x10\x00\xf1\x20\x00\x0b\x00\x01\x00\x07"
                               "\x03\x01\x00\x03\x01\x02\x03",
                               21};
    const auto messages = [&](std::size_t count) {
        nf_test::wait_until_ready(
            [&] {
                const std::lock_guard lock(mutex);
                return for_ue.size() >= count;
            },
            10s);
        const std::lock_guard lock(mutex);
        return for_ue;
    };
    const std::string policies = "https://127.0.0.1:7783/npcf-ue-policy-control/v1/policies";
    const auto created = send("POST",
                              policies,
                              json{{"supi", supi},
                                   {"notificationUri", peer + "/amf"},
                                   {"guami", {{"plmnId", plmn("01")}, {"amfId", "000000"}}},
                                   {"pc5Capab", "NR_PC5"},
                                   {"suppFeat", "8"}}
                                  .dump());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto id = created.headers.find("location")
                        ->second.substr(created.headers.find("location")->second.rfind('/') + 1);
    auto got = messages(1);
    ASSERT_EQ(got.size(), 1U) << "no UE policy";
    EXPECT_EQ(command(got[0]), expected);
    EXPECT_GE(static_cast<unsigned char>(got[0][0]), 0x80);

    // From the UE, by the AMF.
    const auto from_ue = [&](const std::string& nas) {
        const auto body = sbi_core::multipart::encode(
            {{.content_type = "application/json",
              .content_id = std::nullopt,
              .body = R"({"n1MessageContainer":{"n1MessageClass":"UPDP",)"
                      R"("n1MessageContent":{"contentId":"n1"}}})"},
             {.content_type = "application/vnd.3gpp.5gnas", .content_id = "n1", .body = nas}});
        std::string uri;
        {
            const std::lock_guard lock(mutex);
            uri = n1_subscription.value("n1NotifyCallbackUri", "");
        }
        return send("POST", uri, body.body, body.content_type_header).status;
    };
    // UE POLICY PROVISIONING REQUEST for V2X over PC5 (TS 24.587 7.2.1). It has the UE's PTI, which
    // the answer of the home network carries.
    EXPECT_EQ(from_ue(std::string("\x07\x05\x02\x01\x00", 5)), 204);
    got = messages(2);
    ASSERT_EQ(got.size(), 2U) << "no answer to the UE's request";
    EXPECT_EQ(got[1][0], 0x07);
    EXPECT_EQ(command(got[1]), expected);
    EXPECT_EQ(from_ue(std::string("\x07\x02", 2)), 204); // MANAGE UE POLICY COMPLETE

    // The UE cannot be reached: the home PCF hears of it, and wants to know when it is back.
    {
        const std::lock_guard lock(mutex);
        n1n2_status = 504;
    }
    EXPECT_EQ(from_ue(std::string("\x08\x05\x02\x01\x00", 5)), 204);
    ASSERT_EQ(messages(3).size(), 3U);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return !updates.empty();
        },
        10s))
        << "no CON_STATE_CH from the home PCF";
    {
        const std::lock_guard lock(mutex);
        EXPECT_EQ(updates[0].at("triggers"), json::array({"CON_STATE_CH"}));
        EXPECT_EQ(updates[0].at("resourceUri"), policies + "/" + id);
        n1n2_status = 200;
    }
    const auto back =
        send("POST",
             policies + "/" + id + "/update",
             json{{"triggers", {"CON_STATE_CH"}}, {"connectState", "CONNECTED"}}.dump());
    EXPECT_EQ(back.status, 200) << back.body;
    got = messages(4);
    ASSERT_EQ(got.size(), 4U) << "the policy is not sent again";
    EXPECT_EQ(command(got[3]), expected);

    // Another network has the UE policies of its own visitors only.
    const std::multimap<std::string, std::string> there{
        {"3gpp-Sbi-Target-apiRoot", "https://pcf.5gc.mnc002.mcc001.3gppnetwork.org:7883"}};
    EXPECT_EQ(send("GET", kSepp01 + "/npcf-smpolicycontrol/v1/sm-policies/1", {}, {}, there).status,
              403);
    EXPECT_EQ(send("DELETE", policies + "/" + id).status, 204);
    EXPECT_EQ(send("DELETE", policies + "/" + id).status, 404);
    home_pcf.reset(); // they still talk to the peers
    visited_pcf.reset();
    ioc.stop();
    serving.join();
}

// TS 32.255 5.2.2.18.2 and 5.2.2.18.4. Real: the SMF of network 01 and the CHF of network 02. The
// test is the UPF, the AMF, the PCF and the CHF of network 01, and the billing of network 02.
TEST_F(NrfOtherNetworks, AVisitorIsChargedAtItsHomeNetworkAndRecordedHere) {
    const std::string supi = "imsi-001020000000919";
    const std::string charging = "/nchf-convergedcharging/v3/chargingdata";
    const auto answer = [](int status, const json& body, const std::string& location = {}) {
        auto resp = http2::Response::json(status, body.dump());
        if (!location.empty()) {
            resp.headers.emplace("location", location);
        }
        return resp;
    };
    std::mutex mutex;
    std::vector<json> here; // charging requests to the CHF of network 01
    std::vector<json> reservations, debits;
    boost::asio::io_context ioc;
    http2::Server peers(ioc, "127.0.0.1", 0, tls("amf"));
    const auto rule = [](const char* id, int qi, int group) {
        return json{{"pccRuleId", id},
                    {"precedence", 10},
                    {"flowInfos",
                     {{{"flowDescription", "permit out 17 from any 5004 to assigned"},
                       {"flowDirection", "BIDIRECTIONAL"}}}},
                    {"refQosData", {"qos" + std::to_string(qi)}},
                    {"refChgData", {"chg" + std::to_string(group)}}};
    };
    const json arp{
        {"priorityLevel", 8}, {"preemptCap", "NOT_PREEMPT"}, {"preemptVuln", "PREEMPTABLE"}};
    peers.add_route("POST", "/npcf-smpolicycontrol/v1/sm-policies", [&](const http2::Request&) {
        return answer(
            201,
            {{"sessRules",
              {{"default",
                {{"sessRuleId", "default"},
                 {"authSessAmbr", {{"uplink", "10 Mbps"}, {"downlink", "10 Mbps"}}},
                 {"authDefQos", {{"5qi", 9}, {"arp", arp}}}}}}},
             {"pccRules", {{"video", rule("video", 7, 2)}}},
             {"qosDecs", {{"qos7", {{"qosId", "qos7"}, {"5qi", 7}, {"arp", arp}}}}},
             {"chgDecs", {{"chg2", {{"chgId", "chg2"}, {"ratingGroup", 2}, {"online", true}}}}}},
            "https://127.0.0.1:1/npcf-smpolicycontrol/v1/sm-policies/1");
    });
    peers.add_route(
        "POST", "/npcf-smpolicycontrol/v1/sm-policies/{id}/delete", [&](const http2::Request&) {
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
    peers.add_route(
        "POST", "/namf-comm/v1/ue-contexts/{id}/n1-n2-messages", [&](const http2::Request&) {
            return answer(200, {{"cause", "N1_N2_TRANSFER_INITIATED"}});
        });
    peers.add_route("POST", charging, [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        here.push_back(json::parse(req.body));
        return answer(201,
                      {{"invocationTimeStamp", here.back().at("invocationTimeStamp")},
                       {"invocationSequenceNumber", 1}},
                      charging + "/chg-1");
    });
    peers.add_route("POST", charging + "/{ref}/release", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        here.push_back(json::parse(req.body));
        here.back()["ref"] = req.path_params.at("ref");
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
    // 1 USD for 1 MB of each rating group.
    json prices = json::array();
    json offered = json::array();
    for (const int group : {1, 2}) {
        const auto id = "p" + std::to_string(group);
        prices.push_back({{"id", id},
                          {"name", "Data"},
                          {"price", {{"value", 1.0}, {"unit", "USD"}}},
                          {"unitOfMeasure", {{"amount", 1.0}, {"units", "MB"}}},
                          {"prodSpecCharValueUse",
                           json::array({{{"name", "ratingGroup"},
                                         {"productSpecCharacteristicValue",
                                          json::array({{{"value", group}}})}}})}});
        offered.push_back({{"id", id}});
    }
    const json offering{{"id", "o"},
                        {"name", "Data"},
                        {"isSellable", true},
                        {"lifecycleStatus", "Active"},
                        {"productOfferingPrice", offered}};
    const std::string catalog = "/tmf-api/productCatalogManagement/v4";
    const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
    const auto ok = [&](const std::string& path, const json& body) {
        peers.add_route(
            "GET", path, [&answer, body](const http2::Request&) { return answer(200, body); });
    };
    ok(catalog + "/productOffering", json::array({offering}));
    ok(catalog + "/productOfferingPrice", prices);
    ok(catalog + "/productOfferingPrice/p1", prices[0]);
    ok(catalog + "/productOfferingPrice/p2", prices[1]);
    ok(prepay + "/bucket", json::array());
    for (auto [path, seen] : {std::pair{prepay + "/reserveBalance", &reservations},
                              std::pair{prepay + "/adjustBalance", &debits}}) {
        peers.add_route("POST", path, [&answer, &mutex, seen](const http2::Request& req) {
            auto body = json::parse(req.body);
            const std::lock_guard lock(mutex);
            seen->push_back(body);
            body["id"] = std::to_string(seen->size());
            body["status"] = "completed";
            return answer(201, body);
        });
    }
    peers.start();
    std::thread serving([&ioc] { ioc.run(); });
    const std::string peer = "https://127.0.0.1:" + std::to_string(peers.local_port());

    const std::string chf_fqdn = "https://chf.5gc.mnc002.mcc001.3gppnetwork.org:7884";
    for (const auto& [id, type] : {std::pair{"00000000-0000-4000-8000-000000091901", "PCF"},
                                   {"00000000-0000-4000-8000-000000091902", "CHF"},
                                   {"00000000-0000-4000-8000-000000091903", "UPF"}}) {
        ASSERT_EQ(put(kNrf01,
                      {{"nfInstanceId", id},
                       {"nfType", type},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", {"127.0.0.1"}}}),
                  201);
    }
    auto chf = read("chf.json");
    chf["port"] = 7884;
    chf["metrics_bind_address"] = "127.0.0.1:9884";
    chf["nrf_base_url"] = kNrf02;
    chf["product_catalog_base_url"] = peer;
    chf["balance_management_base_url"] = peer;
    chf["home_plmns"] = json::array({plmn("02")});
    chf["visited_networks"] = json::array({plmn("01")});
    chf["sepp_certificate_names"] = {"sepp-b"};
    std::optional home_chf = start(CHF_PATH, "CHF_CONFIG_FILE", "chf02", chf);
    std::optional<nf_test::ScriptedUpf> upf(std::in_place);
    auto smf = read("smf.json");
    smf["nrf_base_url"] = kNrf01;
    for (const char* key : {"pcf_base_url", "amf_base_url", "chf_base_url"}) {
        smf[key] = peer;
    }
    smf["home_plmns"] = json::array({plmn("01")});
    smf["sepp_base_url"] = kSepp01;
    smf["partner_networks"] = json::array({{{"plmn", plmn("02")}, {"chf_api_root", chf_fqdn}}});
    std::optional visited_smf = start(SMF_PATH, "SMF_CONFIG_FILE", "smf01", smf);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7884));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));
    const auto registered = [this](const std::string& nrf, const std::string& type) {
        const auto found = send("GET",
                                nrf + "/nnrf-disc/v1/nf-instances?target-nf-type=" + type +
                                    "&requester-nf-type=AMF");
        return found.status == 200 && !json::parse(found.body).at("nfInstances").empty();
    };
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return registered(kNrf02, "CHF") && registered(kNrf01, "SMF") &&
                   upf->association_node_id().has_value();
        },
        20s));
    std::this_thread::sleep_for(300ms); // the SMF has the answer to its association request
    token_ = json::parse(token({{"targetNfType", "SMF"}, {"scope", "nsmf-pdusession"}}).body)
                 .at("access_token")
                 .get<std::string>();

    const std::string sessions = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
    const auto open = [&](const std::string& of) {
        const auto body =
            sbi_core::multipart::encode({{.content_type = "application/json",
                                          .content_id = std::nullopt,
                                          .body = json{{"servingNfId", kAmf},
                                                       {"servingNetwork", plmn("01")},
                                                       {"anType", "3GPP_ACCESS"},
                                                       {"ratType", "NR"},
                                                       {"smContextStatusUri", peer + "/status"},
                                                       {"supi", of},
                                                       {"pduSessionId", 5},
                                                       {"dnn", "internet"},
                                                       {"sNssai", {{"sst", 1}}},
                                                       {"n1SmMsg", {{"contentId", "n1"}}}}
                                                      .dump()},
                                         {.content_type = "application/vnd.3gpp.5gnas",
                                          .content_id = "n1",
                                          .body = "\x2E\x05\x01\xC1"}});
        return send("POST", sessions, body.body, body.content_type_header);
    };
    const auto opened = open(supi);
    ASSERT_EQ(opened.status, 201) << opened.body;
    {
        const std::lock_guard lock(mutex);
        // Here: the session without a request for units.
        ASSERT_EQ(here.size(), 1U);
        EXPECT_EQ(here[0].at("subscriberIdentifier"), supi);
        EXPECT_TRUE(here[0].contains("roamingQBCInformation"));
        EXPECT_FALSE(here[0].contains("multipleUnitUsage"));
        EXPECT_EQ(
            here[0].at("pDUSessionChargingInformation").at("pduSessionInformation").at("hPlmnId"),
            plmn("02"));
        // At home: units for both rating groups.
        EXPECT_EQ(reservations.size(), 2U);
    }

    // The UPF counted 600 kB of the default flow and 200 kB of the video.
    upf->final_usage({{1, 600'000}, {10, 200'000}});
    const auto at = opened.headers.find("location")->second;
    const auto closed = send("POST", sessions + at.substr(at.rfind('/')) + "/release", "{}");
    EXPECT_EQ(closed.status, 204) << closed.body;
    {
        const std::lock_guard lock(mutex);
        ASSERT_EQ(here.size(), 2U);
        EXPECT_EQ(here[1].at("ref"), "chg-1");
        EXPECT_EQ(here[1].at("invocationSequenceNumber"), 2);
        EXPECT_FALSE(here[1].contains("multipleUnitUsage"));
        std::map<int, int> octets; // by QFI
        for (const auto& flow : here[1].at("roamingQBCInformation").at("multipleQFIcontainer")) {
            octets[flow.at("qFIContainerInformation").at("qFI")] = flow.at("totalVolume");
        }
        EXPECT_EQ(octets, (std::map<int, int>{{9, 600'000}, {7, 200'000}})) << here[1].dump(1);
    }
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return !debits.empty();
        },
        10s))
        << "the home network charged nothing";
    {
        const std::lock_guard lock(mutex);
        EXPECT_NE(debits.back().dump().find("0.8"), std::string::npos) << debits.back().dump(1);
    }

    // Another network charges its own visitors here only, and in its own sessions.
    token_ = json::parse(token({{"targetNfType", "CHF"},
                                {"scope", "nchf-convergedcharging"},
                                {"requesterPlmn", plmn("01").dump()},
                                {"targetPlmn", plmn("02").dump()}})
                             .body)
                 .value("access_token", "");
    const std::multimap<std::string, std::string> there{{"3gpp-Sbi-Target-apiRoot", chf_fqdn}};
    const auto ask = [&](const std::string& path, const std::string& of, const char* served_by) {
        return send("POST",
                    kSepp01 + charging + path,
                    json{{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
                         {"invocationTimeStamp", "2026-12-26T12:00:00Z"},
                         {"invocationSequenceNumber", 1},
                         {"subscriberIdentifier", of},
                         {"pDUSessionChargingInformation",
                          {{"pduSessionInformation",
                            {{"pduSessionID", 5},
                             {"dnnId", "internet"},
                             {"servingCNPlmnId", plmn(served_by)}}}}}}
                        .dump(),
                    "application/json",
                    there)
            .status;
    };
    EXPECT_EQ(ask("", supi, "01"), 201);
    EXPECT_EQ(ask("", supi, "03"), 403) << "served by a third network";
    EXPECT_EQ(ask("", "imsi-001030000000001", "01"), 403) << "no subscriber of this network";
    EXPECT_EQ(ask("/chg-0/release", supi, "01"), 404) << "not a session of that network";
    EXPECT_EQ(send("GET", kSepp01 + "/tmf-api/x", {}, {}, there).status / 100, 4);

    // Without the home network's CHF there is no session, and the record here ends.
    home_chf.reset();
    token_ = json::parse(token({{"targetNfType", "SMF"}, {"scope", "nsmf-pdusession"}}).body)
                 .at("access_token")
                 .get<std::string>();
    EXPECT_GE(open(supi).status, 400);
    {
        const std::lock_guard lock(mutex);
        ASSERT_EQ(here.size(), 4U);
        EXPECT_EQ(here[3].value("ref", ""), "chg-1");
    }
    visited_smf.reset(); // it still talks to the peers
    upf.reset();
    ioc.stop();
    serving.join();
}

// N16 (ADR-0922), TS 23.502 4.3.2.2.2 and 4.3.4.3: a subscriber of network 02 is in network 01, and
// its session leaves at home. The test is the AMF of network 01, the PCF of network 02 and both
// UPFs.
TEST_F(NrfOtherNetworks, AHomeRoutedSessionLeavesInTheHomeNetwork) {
    using Bytes = std::vector<std::uint8_t>;
    std::mutex mutex;
    std::vector<Bytes> to_ue; // N1
    std::vector<json> policies;
    int ended = 0;
    int policies_ended = 0;
    boost::asio::io_context ioc;
    http2::Server peers(ioc, "127.0.0.1", 0, tls("amf"));
    const auto done = [] {
        http2::Response resp;
        resp.status = 204;
        return resp;
    };
    peers.add_route(
        "POST", "/namf-comm/v1/ue-contexts/{id}/n1-n2-messages", [&](const http2::Request& req) {
            const auto parts =
                sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
            const std::lock_guard lock(mutex);
            for (const auto& part : *parts) {
                if (part.content_id == "n1Message") {
                    to_ue.emplace_back(part.body.begin(), part.body.end());
                }
            }
            return http2::Response::json(200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})");
        });
    peers.add_route("POST", "/ended", [&](const http2::Request&) {
        const std::lock_guard lock(mutex);
        ++ended;
        return done();
    });
    peers.add_route("POST", "/npcf-smpolicycontrol/v1/sm-policies", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        policies.push_back(json::parse(req.body));
        auto resp = http2::Response::json(201, "{}");
        resp.headers.emplace("location", "/npcf-smpolicycontrol/v1/sm-policies/1");
        return resp;
    });
    peers.add_route(
        "POST", "/npcf-smpolicycontrol/v1/sm-policies/{id}/delete", [&](const http2::Request&) {
            const std::lock_guard lock(mutex);
            ++policies_ended;
            return done();
        });
    peers.start();
    std::thread serving([&ioc] { ioc.run(); });
    const std::string peer = "https://127.0.0.1:" + std::to_string(peers.local_port());

    const auto registered_nf = [](const char* id, const char* type) {
        return json{{"nfInstanceId", id},
                    {"nfType", type},
                    {"nfStatus", "REGISTERED"},
                    {"ipv4Addresses", {"127.0.0.1"}}};
    };
    ASSERT_EQ(put(kNrf01, registered_nf("00000000-0000-4000-8000-000000092211", "UPF")), 201);
    ASSERT_EQ(put(kNrf02, registered_nf("00000000-0000-4000-8000-000000092212", "UPF")), 201);
    ASSERT_EQ(put(kNrf02, registered_nf("00000000-0000-4000-8000-000000092213", "PCF")), 201);
    std::optional<nf_test::ScriptedUpf> visited_upf(std::in_place);
    std::optional<nf_test::ScriptedUpf> home_upf(
        std::in_place,
        boost::asio::ip::udp::endpoint{boost::asio::ip::address_v4::loopback(), 8816},
        std::uint16_t{8815});

    const std::string home_api = "https://smf.5gc.mnc002.mcc001.3gppnetwork.org:7879";
    auto smf = read("smf.json");
    for (const char* key : {"pcf_base_url", "amf_base_url"}) {
        smf[key] = peer;
    }
    smf["charging_enabled"] = false;
    auto visited = smf;
    visited["nrf_base_url"] = kNrf01;
    visited["home_plmns"] = json::array({plmn("01")});
    visited["sepp_base_url"] = kSepp01;
    visited["inter_plmn_api_root"] = "https://smf.5gc.mnc001.mcc001.3gppnetwork.org:7779";
    visited["partner_networks"] = json::array({{{"plmn", plmn("02")}}});
    visited["n4u"] = {{"bind_address", "127.0.0.1"}, {"advertised_ipv4", "127.0.0.1"}};
    auto home = smf;
    home.update({{"port", 7879},
                 {"state_name", "home-smf"},
                 {"self_base_url", "https://127.0.0.1:7879"},
                 {"inter_plmn_api_root", home_api},
                 {"metrics_bind_address", "127.0.0.1:9879"},
                 {"pfcp_bind_port", 8816},
                 {"upf_pfcp_port", 8815},
                 {"nrf_base_url", kNrf02},
                 {"home_plmns", json::array({plmn("02")})},
                 {"sepp_base_url", "https://127.0.0.1:7822"},
                 {"sepp_certificate_names", {"sepp-b"}},
                 {"partner_networks", json::array({{{"plmn", plmn("01")}}})},
                 {"n4u", {{"bind_address", "127.0.0.2"}, {"advertised_ipv4", "127.0.0.2"}}}});
    std::optional visited_smf = start(SMF_PATH, "SMF_CONFIG_FILE", "smf01", visited);
    std::optional home_smf = start(SMF_PATH, "SMF_CONFIG_FILE", "smf02", home);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7879));
    const auto registered = [this](const std::string& nrf) {
        const auto found = send(
            "GET", nrf + "/nnrf-disc/v1/nf-instances?target-nf-type=SMF&requester-nf-type=AMF");
        return found.status == 200 && !json::parse(found.body).at("nfInstances").empty();
    };
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return registered(kNrf01) && registered(kNrf02) &&
                   visited_upf->association_node_id().has_value() &&
                   home_upf->association_node_id().has_value();
        },
        20s));
    std::this_thread::sleep_for(300ms); // the SMFs have the answers to their association requests
    token_ = json::parse(token({{"targetNfType", "SMF"}, {"scope", "nsmf-pdusession"}}).body)
                 .at("access_token")
                 .get<std::string>();

    const std::string sessions = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
    const auto open = [&](const std::string& supi) {
        const auto body = sbi_core::multipart::encode(
            {{.content_type = "application/json",
              .content_id = std::nullopt,
              .body = json{{"servingNfId", kAmf},
                           {"servingNetwork", plmn("01")},
                           {"anType", "3GPP_ACCESS"},
                           {"smContextStatusUri", peer + "/ended"},
                           {"supi", supi},
                           {"pduSessionId", 5},
                           {"dnn", "internet"},
                           {"sNssai", {{"sst", 1}}},
                           {"hplmnSnssai", {{"sst", 1}, {"sd", "0000AA"}}},
                           {"hSmfUri", home_api + "/nsmf-pdusession/v1"},
                           {"n1SmMsg", {{"contentId", "n1"}}}}
                          .dump()},
             {.content_type = "application/vnd.3gpp.5gnas",
              .content_id = "n1",
              .body = "\x2E\x05\x01\xC1\xFF\xFF\x91"}});
        return send("POST", sessions, body.body, body.content_type_header);
    };
    const auto opened = open("imsi-001020000000922");
    ASSERT_EQ(opened.status, 201) << opened.body;
    const auto at = opened.headers.find("location")->second;
    const auto context = sessions + at.substr(at.rfind('/'));
    {
        const std::lock_guard lock(mutex);
        ASSERT_EQ(to_ue.size(), 1U);
        EXPECT_EQ(Bytes(to_ue[0].begin(), to_ue[0].begin() + 4), (Bytes{0x2E, 5, 1, 0xC2}));
        ASSERT_EQ(policies.size(), 1U) << "the home network's PCF only";
        EXPECT_EQ(policies[0].at("sliceInfo"), (json{{"sst", 1}, {"sd", "0000AA"}}));
    }
    EXPECT_FALSE(home_upf->modifications().empty());
    EXPECT_FALSE(visited_upf->modifications().empty());

    // The UE ends it: the request goes home, and the home network ends it here.
    const auto from_ue = [&](const std::string& n1) {
        const auto body = sbi_core::multipart::encode(
            {{.content_type = "application/json",
              .content_id = std::nullopt,
              .body = R"({"n1SmMsg":{"contentId":"n1"}})"},
             {.content_type = "application/vnd.3gpp.5gnas", .content_id = "n1", .body = n1}});
        return send("POST", context + "/modify", body.body, body.content_type_header).status;
    };
    EXPECT_EQ(from_ue("\x2E\x05\x02\xD1"), 204);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return to_ue.size() == 2;
        },
        10s))
        << "no release command";
    {
        const std::lock_guard lock(mutex);
        EXPECT_EQ(to_ue[1], (Bytes{0x2E, 5, 2, 0xD3, 36}));
    }
    EXPECT_EQ(from_ue("\x2E\x05\x02\xD4"), 204);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return ended == 1 && policies_ended == 1;
        },
        10s));
    EXPECT_EQ(home_upf->deletions(), 1U);
    EXPECT_EQ(visited_upf->deletions(), 1U);

    // A network without an agreement, in both directions.
    EXPECT_EQ(open("imsi-001030000000922").status, 403);
    EXPECT_EQ(visited_upf->establishments(), 1U);

    visited_smf.reset(); // they still talk to the peers
    home_smf.reset();
    visited_upf.reset();
    home_upf.reset();
    ioc.stop();
    serving.join();
}

} // namespace
