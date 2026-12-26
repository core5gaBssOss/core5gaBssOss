// ADR-0915: N27, the NRFs of two networks, 001/01 and 001/02, and N31 (ADR-0916), their NSSFs.
// Real: two NRFs and two SEPPs (and two NSSFs), so that
// every request between the networks goes over N32. The test is the AMF of network 01 and registers
// a UDM in network 02.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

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
            {"nssf.5gc.mnc002.mcc001.3gppnetwork.org:7801", "https://127.0.0.1:7901"}};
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
    EXPECT_EQ(udm.at("fqdn"), "udm.5gc.mnc002.mcc001.3gppnetwork.org");
    EXPECT_EQ(udm.dump().find("10.2.0.1"), std::string::npos) << udm;
    EXPECT_EQ(udm.at("nfServices").at(0).at("ipEndPoints").at(0).at("port"), 7781);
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
    visited["network_slices"] = json::array({{{"sNssai", {{"sst", 1}}}, {"nsi_id", "visited-1"}}});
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
    EXPECT_EQ(json::parse(answer.body).at("nsiInformation"),
              (json{{"nrfId", std::string(kNrfOf02) + "/nnrf-disc/v1"}, {"nsiId", "home-7"}}));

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

    // Another network asks only for home routed sessions.
    EXPECT_EQ(
        ask(local,
            "",
            kSepp01,
            {{"3gpp-Sbi-Target-apiRoot", "https://nssf.5gc.mnc002.mcc001.3gppnetwork.org:7801"}})
            .status,
        403);
}

} // namespace
