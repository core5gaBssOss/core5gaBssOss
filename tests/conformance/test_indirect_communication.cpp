// ADR-0883, TS 29.500 6.10: what an NF sends to the SCP, and what the SCP makes of it.
#include "sbi_core/indirect.hpp"
#include "sbi_core/nf_service.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <deque>
#include <string>
#include <vector>

#include "../../nfs/scp/src/relay.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::Request;
using sbi_core::http2::indirect::Settings;
using sbi_core::http2::indirect::through_scp;

const Settings kScp{.scp_api_root = "https://scp:7791", .nf_type = "NEF"};

ClientRequest to(const std::string& url) {
    ClientRequest r;
    r.method = "GET";
    r.url = url;
    return r;
}

std::string header(const std::multimap<std::string, std::string>& headers, const char* name) {
    const auto it = headers.find(name);
    return it == headers.end() ? "" : it->second;
}

} // namespace

TEST(IndirectCommunication, AKnownTargetGoesIntoTheTargetApiRoot) {
    const auto r = through_scp(to("https://udm:7780/pre/nudm-sdm/v2/imsi-1/nssai?a=1"), kScp);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->url, "https://scp:7791/nudm-sdm/v2/imsi-1/nssai?a=1");
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Target-apiRoot"), "https://udm:7780/pre");
    EXPECT_FALSE(r->headers.contains("3gpp-Sbi-Discovery-target-nf-type"));
}

TEST(IndirectCommunication, TheScpAsConfiguredAddressDelegatesTheDiscovery) {
    const auto r = through_scp(to("https://scp:7791/nbsf-management/v1/pcfBindings"), kScp);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->url, "https://scp:7791/nbsf-management/v1/pcfBindings");
    EXPECT_FALSE(r->headers.contains("3gpp-Sbi-Target-apiRoot"));
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Discovery-target-nf-type"), "BSF");
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Discovery-service-names"), "nbsf-management");
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Discovery-requester-nf-type"), "NEF");
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Access-Scope"), "nbsf-management");
}

TEST(IndirectCommunication, ANotificationGoesToTheAuthorityOfItsUri) {
    auto notification = to("https://smf:7779/a/b/update");
    EXPECT_FALSE(through_scp(notification, kScp)) << "nothing says that it is one";
    notification.headers.emplace("3gpp-Sbi-Callback", "Npcf_SMPolicyControl_X");
    const auto r = through_scp(notification, kScp);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->url, "https://scp:7791/a/b/update");
    EXPECT_EQ(header(r->headers, "3gpp-Sbi-Target-apiRoot"), "https://smf:7779");
}

TEST(IndirectCommunication, WithoutScpToTheNrfAndOutsideOfTheSbiItIsDirect) {
    EXPECT_FALSE(through_scp(to("https://udm:7780/nudm-sdm/v2/x"), Settings{}));
    EXPECT_FALSE(through_scp(to("https://nrf:7777/nnrf-nfm/v1/nf-instances/1"), kScp));
    EXPECT_FALSE(through_scp(to("https://nrf:7777/oauth2/token"), kScp));
    EXPECT_FALSE(through_scp(to("https://pc:7785/tmf-api/productCatalogManagement/v4/x"), kScp));
}

namespace {

// An SCP with a network where some addresses answer.
struct Net {
    std::deque<ClientRequest> sent;
    std::deque<ClientRequest> asked;
    std::map<std::string, ClientResponse> hosts; // by authority
    std::string error = curl_easy_strerror(CURLE_COULDNT_CONNECT);
    json profiles = json::array();
    long nrf_status = 200;
    scp::Relay relay{{.fqdn = "scp.example", .nrf_base = "https://nrf:1", .max_in_flight = 2},
                     [this](const ClientRequest& r) -> tl::expected<ClientResponse, std::string> {
                         sent.push_back(r);
                         const auto host = r.url.substr(8, r.url.find('/', 8) - 8);
                         if (const auto it = hosts.find(host); it != hosts.end()) {
                             return it->second;
                         }
                         return tl::unexpected(error);
                     },
                     [this](const ClientRequest& r) -> tl::expected<ClientResponse, std::string> {
                         asked.push_back(r);
                         if (nrf_status == 0) {
                             return tl::unexpected(std::string("no NRF"));
                         }
                         ClientResponse a;
                         a.status = nrf_status;
                         a.body =
                             nrf_status == 200
                                 ? json{{"validityPeriod", 100}, {"nfInstances", profiles}}.dump()
                                 : R"({"cause": "SOME_CAUSE"})";
                         return a;
                     }};

    void add(const char* host, int priority, const char* version = "v1") {
        json p{{"nfInstanceId", std::string("id-") + host},
               {"nfStatus", "REGISTERED"},
               {"priority", priority}};
        p["nfServices"].push_back(
            sbi_core::nrf::service_entry("nbsf-management", version, "1.0.0", host, 80));
        profiles.push_back(p);
    }
    void answers(const char* host, long status = 200) {
        hosts[std::string(host) + ":80"].status = status;
    }
};

Request request(std::multimap<std::string, std::string> headers,
                const char* path = "/nbsf-management/v1/pcfBindings?ck=1&dnn=a") {
    Request r;
    r.method = "GET";
    r.path = path;
    r.headers = std::move(headers);
    return r;
}

Request delegated() {
    return request({{"3gpp-sbi-discovery-target-nf-type", "BSF"},
                    {"3gpp-sbi-discovery-service-names", "nbsf-management"},
                    {"3gpp-sbi-discovery-snssais", R"([{"sst": 1}])"},
                    {"3gpp-sbi-discovery-limit", "1"},
                    {"3gpp-sbi-access-scope", "nbsf-management"},
                    {"authorization", "Bearer x"}});
}

std::string cause(const sbi_core::http2::Response& r) {
    return json::parse(r.body).value("cause", "");
}

} // namespace

TEST(ScpRelay, ForwardsToTheTargetWithoutWhatIsBetweenTheSenderAndTheScp) {
    Net net;
    net.answers("bsf", 404);
    const auto r = net.relay.handle(request({{"3gpp-sbi-target-apiroot", "https://bsf:80"},
                                             {"authorization", "Bearer x"},
                                             {"via", "2.0 SCP-other"}}));
    EXPECT_EQ(r.status, 404);
    ASSERT_EQ(net.sent.size(), 1U);
    EXPECT_EQ(net.sent[0].url, "https://bsf:80/nbsf-management/v1/pcfBindings?dnn=a");
    EXPECT_FALSE(net.sent[0].headers.contains("3gpp-sbi-target-apiroot"));
    EXPECT_EQ(header(net.sent[0].headers, "authorization"), "Bearer x");
    EXPECT_EQ(header(net.sent[0].headers, "via"), "2.0 SCP-other, 2.0 SCP-scp.example");
    EXPECT_EQ(header(r.headers, "via"), "2.0 SCP-scp.example") << "6.10.8.3: not its own error";
    EXPECT_FALSE(r.headers.contains("server"));
    EXPECT_TRUE(net.asked.empty());
}

TEST(ScpRelay, DiscoversOnBehalfOfTheSenderAndSaysWhom) {
    Net net;
    net.add("far", 20);
    net.add("near", 10);
    net.add("old", 1, "v9");
    net.answers("near");
    net.answers("far");
    const auto r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 200);
    ASSERT_EQ(net.asked.size(), 1U);
    EXPECT_NE(net.asked[0].url.find("https://nrf:1/nnrf-disc/v1/nf-instances?"), std::string::npos);
    EXPECT_NE(net.asked[0].url.find("target-nf-type=BSF"), std::string::npos);
    EXPECT_NE(net.asked[0].url.find("snssais=%5B%7B"), std::string::npos);
    EXPECT_EQ(net.asked[0].url.find("limit="), std::string::npos);
    ASSERT_EQ(net.sent.size(), 1U);
    EXPECT_EQ(net.sent[0].url, "https://near:80/nbsf-management/v1/pcfBindings?dnn=a");
    for (const auto& [name, value] : net.sent[0].headers) {
        EXPECT_FALSE(name.starts_with("3gpp-sbi-")) << name;
    }
    EXPECT_EQ(header(r.headers, "3gpp-sbi-producer-id"),
              "nfinst=id-near; nfservinst=nbsf-management");
    EXPECT_EQ(header(r.headers, "3gpp-sbi-target-apiroot"), "https://near:80");
    net.relay.handle(delegated());
    EXPECT_EQ(net.asked.size(), 1U) << "valid for 100 s";
}

TEST(ScpRelay, EqualInstancesTakeTurnsAndADeadOneIsLeftOut) {
    Net net;
    net.add("a", 10);
    net.add("b", 10);
    net.answers("a");
    net.answers("b");
    net.relay.handle(delegated());
    net.relay.handle(delegated());
    EXPECT_NE(net.sent[0].url, net.sent[1].url);
    net.hosts.erase("a:80");
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(net.relay.handle(delegated()).status, 200);
    }
    net.hosts.clear();
    const auto r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 504);
    EXPECT_EQ(cause(r), "TARGET_NF_NOT_REACHABLE");
    EXPECT_EQ(header(r.headers, "server"), "SCP-scp.example");
}

TEST(ScpRelay, ARequestThatMayHaveArrivedIsNotSentToAnother) {
    Net net;
    net.add("a", 10);
    net.add("b", 20);
    net.answers("b");
    net.error = curl_easy_strerror(CURLE_OPERATION_TIMEDOUT);
    EXPECT_EQ(net.relay.handle(delegated()).status, 504);
    EXPECT_EQ(net.sent.size(), 1U);
}

TEST(ScpRelay, AnUnreachableTargetIsReplacedOnlyWithDiscoveryFactors) {
    Net net;
    net.add("b", 10);
    net.answers("b");
    auto r = delegated();
    r.headers.emplace("3gpp-sbi-target-apiroot", "https://gone:80");
    const auto said = net.relay.handle(r);
    EXPECT_EQ(said.status, 200);
    EXPECT_EQ(header(said.headers, "3gpp-sbi-target-apiroot"), "https://b:80");
    EXPECT_EQ(net.relay.handle(request({{"3gpp-sbi-target-apiroot", "https://gone:80"}})).status,
              504);
}

TEST(ScpRelay, ALocationBecomesAbsolute) {
    Net net;
    net.answers("bsf", 201);
    net.hosts["bsf:80"].headers.emplace("Location", "/nbsf-management/v1/pcfBindings/7");
    const auto r = net.relay.handle(request({{"3gpp-sbi-target-apiroot", "https://bsf:80"}}));
    EXPECT_EQ(header(r.headers, "location"), "https://bsf:80/nbsf-management/v1/pcfBindings/7");
    EXPECT_FALSE(r.headers.contains("3gpp-sbi-target-apiroot"));
}

TEST(ScpRelay, RefusesWithTheCausesOfTheSpecification) {
    Net net;
    EXPECT_EQ(cause(net.relay.handle(request({}))), "MANDATORY_IE_MISSING");
    EXPECT_EQ(cause(net.relay.handle(request({{"3gpp-sbi-target-apiroot", "http://x:1"}}))),
              "MANDATORY_IE_INCORRECT");
    EXPECT_EQ(cause(net.relay.handle(request({{"3gpp-sbi-target-apiroot", "https://bsf:80"},
                                              {"via", "2.0 SCP-scp.example, 2.0 SCP-b"}}))),
              "MSG_LOOP_DETECTED");
    EXPECT_EQ(cause(net.relay.handle(request({{"3gpp-sbi-target-apiroot", "https://bsf:80"},
                                              {"via", "2.0 SCP-scp.example.org"}}))),
              "TARGET_NF_NOT_REACHABLE")
        << "another SCP";
    auto r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(cause(r), "NF_DISCOVERY_FAILURE");
    net.add("a", 1, "v2");
    EXPECT_EQ(cause(net.relay.handle(delegated())), "INVALID_API");
    net.nrf_status = 500;
    r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 502);
    EXPECT_EQ(cause(r), "NF_DISCOVERY_ERROR");
    net.nrf_status = 403;
    r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 403);
    EXPECT_EQ(cause(r), "SOME_CAUSE");
    net.nrf_status = 0;
    r = net.relay.handle(delegated());
    EXPECT_EQ(r.status, 504);
    EXPECT_EQ(cause(r), "NRF_NOT_REACHABLE");
}

TEST(ScpRelay, KeepsThreadsFreeToRefuse) {
    int depth = 0;
    int refused = 0;
    scp::Relay* self = nullptr;
    const auto r = request({{"3gpp-sbi-target-apiroot", "https://bsf:80"}});
    scp::Relay relay({.fqdn = "scp.example", .nrf_base = "", .max_in_flight = 2},
                     [&](const ClientRequest&) -> tl::expected<ClientResponse, std::string> {
                         ++depth;
                         refused += self->handle(r).status == 503 ? 1 : 0;
                         return ClientResponse{.status = 200};
                     },
                     {});
    self = &relay;
    EXPECT_EQ(relay.handle(r).status, 200);
    EXPECT_EQ(depth, 2);
    EXPECT_EQ(refused, 1);
}
