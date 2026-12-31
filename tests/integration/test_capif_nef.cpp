// ADR-0994. The NEF as an API provider domain of CAPIF, with a real CCF: it registers and publishes
// its northbound APIs; an API invoker finds one, gets a token and calls it; the access control
// policy, the invocation logs and a revocation hold; its certificate opens no other route.
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#include "capif_test_actors.hpp"

namespace {

using namespace capif_test;
namespace fs = std::filesystem;

constexpr const char* kNef = "https://127.0.0.1:7790";
constexpr const char* kApi = "3gpp-chargeable-party";
constexpr const char* kCall = "/3gpp-chargeable-party/v1/af-1/transactions";

json read_json(const fs::path& p) {
    std::ifstream in(p);
    return json::parse(in, nullptr, false);
}

template <typename Ok> bool soon(Ok ok, int seconds = 15) {
    for (int i = 0; i < seconds * 10; ++i) {
        if (ok()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

class CapifNef : public ::testing::Test {
protected:
    fs::path dir_ = fs::temp_directory_path() / ("capif-nef-" + std::to_string(::getpid()));
    std::unique_ptr<nf_test::SpawnedProcess> capif_;
    std::unique_ptr<nf_test::SpawnedProcess> nef_;
    json domain_;

    void SetUp() override {
        fs::remove_all(dir_);
        fs::create_directories(dir_);
        auto config = read_json(CONFIG_DIR "/nef.json");
        auto& c = config["capif"];
        c["enabled"] = true;
        c["state_dir"] = (dir_ / "state").string();
        c["log_interval_ms"] = 200;
        c["resource_owner_apis"] = {"3gpp-monitoring-event"};
        std::ofstream(dir_ / "nef.json") << config.dump();
        ::setenv("NEF_CONFIG_FILE", (dir_ / "nef.json").c_str(), 1);
        capif_ = std::make_unique<nf_test::SpawnedProcess>(CAPIF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7826));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7827));
        start_nef();
        ASSERT_TRUE(soon([&] {
            domain_ = read_json(dir_ / "state" / "domain.json");
            return domain_.is_object() && fs::exists(dir_ / "state" / "subscription");
        })) << "the NEF did not register at the CCF";
    }
    void start_nef() {
        nef_ = std::make_unique<nf_test::SpawnedProcess>(NEF_PATH, (dir_ / "nef.log").c_str());
        ASSERT_TRUE(nf_test::wait_tcp_listening(7790)) << "nef not listening on 7790";
    }
    void TearDown() override {
        ::unsetenv("NEF_CONFIG_FILE");
        nef_.reset();
        if (domain_.is_object()) {
            auto amf = function("AMF");
            EXPECT_EQ(send(amf,
                           "DELETE",
                           std::string(kRegistrations) + "/" + domain_.value("apiProvDomId", ""))
                          .status,
                      204);
        }
        if (HasFailure()) {
            std::ifstream in(dir_ / "nef.log");
            std::cerr << in.rdbuf();
        }
        fs::remove_all(dir_);
    }
    // The NEF's own function of that role, by the keys it keeps.
    http2::Client function(const std::string& role) const {
        return http2::Client(http2::TlsConfig{
            .cert_path = (dir_ / "state" / (role + ".pem")).string(),
            .key_path = (dir_ / "state" / (role + ".key")).string(),
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {},
        });
    }
    std::string id_of(const std::string& role) const {
        for (const auto& f : domain_["apiProvFuncs"]) {
            if (f.value("apiProvFuncRole", "") == role) {
                return f.value("apiProvFuncId", "");
            }
        }
        return {};
    }
    // The service API `name` of this NEF, as everybody finds it.
    json found(const std::string& name) const {
        auto open = onboarding_client();
        const auto r = send(
            open, "GET", "https://127.0.0.1:7827/open-api-disc/v1/service-apis?api-names=" + name);
        for (const auto& api : body_of(r).value("discApis", json::array())) {
            if (api["aefProfiles"][0].value("aefId", "") == id_of("AEF")) {
                return api;
            }
        }
        return nullptr;
    }
    static http2::ClientResponse call(http2::Client& c,
                                      const std::string& method,
                                      const std::string& path,
                                      const std::string& token) {
        http2::ClientRequest req;
        req.method = method;
        req.url = std::string(kNef) + path;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        const auto r = c.send(req);
        EXPECT_TRUE(r.has_value()) << r.error();
        return r.value_or(http2::ClientResponse{});
    }
};

} // namespace

TEST_F(CapifNef, AnOnboardedApiInvokerCallsTheNefWithItsToken) {
    const auto api = found(kApi);
    ASSERT_TRUE(api.is_object()) << "the NEF did not publish " << kApi;
    EXPECT_FALSE(found("3gpp-monitoring-event").is_null());

    Invoker inv({kApi});
    ASSERT_EQ(inv.negotiate(id_of("AEF"), {"OAUTH"}).status, 201);
    auto r = inv.token("&scope=3gpp%23" + id_of("AEF") + "%3A" + kApi);
    ASSERT_EQ(r.status, 200) << r.body;
    const auto token = body_of(r).value("access_token", "");

    r = call(*inv.client, "GET", kCall, token);
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(call(*inv.client, "GET", kCall, "").status, 401) << "it negotiated OAUTH";

    // Without the token: this API invoker negotiated OAUTH, and has no other API.
    EXPECT_EQ(
        call(*inv.client, "GET", "/3gpp-monitoring-event/v1/af-1/subscriptions", token).status,
        403);
    // Its certificate opens the connection, but no route that is not a service API of CAPIF: not
    // those of the core, nor the notifications, which carry no token.
    EXPECT_EQ(call(*inv.client, "GET", "/nnef-pfdmanagement/v1/applications", token).status, 403);
    EXPECT_EQ(call(*inv.client, "POST", "/nnef-callback/v1/anything", "").status, 404);
    // Another API invoker with this token.
    Invoker thief({kApi});
    EXPECT_EQ(call(*thief.client, "GET", kCall, token).status, 401);
    // An AF without a token of the NRF is refused as before.
    http2::Client af(http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                      .key_path = CERTS_DIR "/hello-nf/key.pem",
                                      .ca_path = CERTS_DIR "/ca/ca.crt",
                                      .verify = {}});
    EXPECT_EQ(call(af, "GET", kCall, "").status, 401);
    EXPECT_EQ(call(af, "GET", kCall, token).status, 401);

    // Initiate_Authentication (TS 29.222 9.1.2A.2).
    const auto check = [&](http2::Client& c, const std::string& id) {
        return send(c,
                    "POST",
                    std::string(kNef) + "/aef-security/v1/check-authentication",
                    json{{"apiInvokerId", id}, {"supportedFeatures", "0"}}.dump());
    };
    EXPECT_EQ(check(*inv.client, inv.id).status, 200);
    EXPECT_EQ(check(*thief.client, inv.id).status, 403);
    EXPECT_EQ(check(*thief.client, thief.id).status, 404); // no security context yet

    // The calls are logged at the CCF.
    auto amf = function("AMF");
    json logs;
    EXPECT_TRUE(soon([&] {
        logs = body_of(send(
            amf, "GET", std::string(kCcf) + "/logs/v1/apiInvocationLogs?api-invoker-id=" + inv.id));
        return logs.contains("logs");
    })) << logs.dump();
    EXPECT_EQ(logs["logs"][0].value("apiId", ""), api.value("apiId", ""));
    EXPECT_EQ(logs["logs"][0].value("result", ""), "200");
    EXPECT_EQ(logs["logs"][0].value("resourceName", ""), "/{scsAsId}/transactions");

    // config/capif.json allows 50 calls a second.
    int refused = 0;
    for (int i = 0; i < 80; ++i) {
        refused += call(*inv.client, "GET", kCall, token).status == 429 ? 1 : 0;
    }
    EXPECT_GT(refused, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    EXPECT_EQ(call(*inv.client, "GET", kCall, token).status, 200);

    // The NEF is the same API provider domain after a restart, and its APIs are the same.
    nef_.reset();
    start_nef();
    EXPECT_TRUE(soon([&] { return call(*inv.client, "GET", kCall, token).status == 200; }));
    EXPECT_EQ(found(kApi).value("apiId", ""), api.value("apiId", ""));

    // Revoked: the token, which has not ended, is not good any more.
    r = send(amf,
             "POST",
             inv.context_url() + "/delete",
             json{{"apiInvokerId", inv.id},
                  {"apiIds", json::array({api.value("apiId", "")})},
                  {"cause", "UNEXPECTED_REASON"}}
                 .dump());
    ASSERT_EQ(r.status, 204) << r.body;
    EXPECT_TRUE(soon([&] { return call(*inv.client, "GET", kCall, token).status == 401; }, 5));
    for (auto* i : {&inv, &thief}) {
        EXPECT_EQ(send(*i->client, "DELETE", std::string(kInvokers) + "/" + i->id).status, 204);
    }
}

TEST_F(CapifNef, AnApiInvokerWithPkiCallsWithItsCertificateAlone) {
    Invoker inv({kApi});
    EXPECT_EQ(call(*inv.client, "GET", kCall, "").status, 403); // nothing negotiated
    ASSERT_EQ(inv.negotiate(id_of("AEF"), {"PKI"}).status, 201);
    ASSERT_EQ(send(*inv.client,
                   "POST",
                   std::string(kNef) + "/aef-security/v1/check-authentication",
                   json{{"apiInvokerId", inv.id}, {"supportedFeatures", "0"}}.dump())
                  .status,
              200);
    EXPECT_EQ(call(*inv.client, "GET", kCall, "").status, 200);
    EXPECT_EQ(send(*inv.client, "DELETE", std::string(kInvokers) + "/" + inv.id).status, 204);
    EXPECT_TRUE(soon([&] { return call(*inv.client, "GET", kCall, "").status == 403; }, 5));
}

// ADR-0994: the drone server, the vehicle server and the edge enabler server are API provider
// domains like the NEF: a call with the CAPIF token gets past the access check, and to the
// server's own answer.
struct Exposing {
    const char* name;
    const char* variable; // names its configuration file
    const char* path;
    std::uint16_t port;
    const char* api;
    const char* call; // a resource that is not there
};
class CapifServers : public ::testing::TestWithParam<Exposing> {};

TEST_P(CapifServers, IsAnApiProviderDomain) {
    const auto& p = GetParam();
    const auto dir = fs::temp_directory_path() /
                     ("capif-" + std::string(p.name) + "-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    auto config = read_json(fs::path(CONFIG_DIR) / (std::string(p.name) + ".json"));
    config["capif"]["enabled"] = true;
    config["capif"]["state_dir"] = (dir / "state").string();
    std::ofstream(dir / "config.json") << config.dump();
    ::setenv(p.variable, (dir / "config.json").c_str(), 1);
    nf_test::SpawnedProcess ccf(CAPIF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7826));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7827));
    nf_test::SpawnedProcess server(p.path);
    ::unsetenv(p.variable);
    ASSERT_TRUE(nf_test::wait_tcp_listening(p.port));
    json domain;
    ASSERT_TRUE(soon([&] {
        domain = read_json(dir / "state" / "domain.json");
        return domain.is_object() && fs::exists(dir / "state" / "subscription");
    })) << p.name
        << " did not register at the CCF";
    std::string aef;
    for (const auto& f : domain["apiProvFuncs"]) {
        if (f.value("apiProvFuncRole", "") == "AEF") {
            aef = f.value("apiProvFuncId", "");
        }
    }

    Invoker inv({p.api});
    ASSERT_EQ(inv.negotiate(aef, {"OAUTH"}).status, 201);
    const auto r = inv.token("&scope=3gpp%23" + aef + "%3A" + p.api);
    ASSERT_EQ(r.status, 200) << r.body;
    const auto call = [&](const std::string& token) {
        http2::ClientRequest req;
        req.method = "DELETE";
        req.url = "https://127.0.0.1:" + std::to_string(p.port) + p.call;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        return inv.client->send(req).value_or(http2::ClientResponse{});
    };
    // Not its callbacks, which are no service API.
    auto open = onboarding_client();
    const auto all = send(open, "GET", "https://127.0.0.1:7827/open-api-disc/v1/service-apis");
    EXPECT_EQ(all.body.find("-callback"), std::string::npos);
    const auto answer = call(body_of(r).value("access_token", ""));
    EXPECT_EQ(answer.status, 404) << answer.body;
    EXPECT_EQ(call("").status, 401);
    EXPECT_EQ(call("not.a.token").status, 401);

    http2::Client amf(http2::TlsConfig{.cert_path = (dir / "state" / "AMF.pem").string(),
                                       .key_path = (dir / "state" / "AMF.key").string(),
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}});
    EXPECT_EQ(
        send(amf, "DELETE", std::string(kRegistrations) + "/" + domain.value("apiProvDomId", ""))
            .status,
        204);
    fs::remove_all(dir);
}

INSTANTIATE_TEST_SUITE_P(All,
                         CapifServers,
                         ::testing::Values(Exposing{"uae",
                                                    "UAE_CONFIG_FILE",
                                                    UAE_PATH,
                                                    7849,
                                                    "uae-uav-status",
                                                    "/uae-uav-status/v1/subscriptions/none"},
                                           Exposing{
                                               "vae",
                                               "VAE_CONFIG_FILE",
                                               VAE_PATH,
                                               7851,
                                               "vae-hdmap-dynamic-info",
                                               "/vae-hdmap-dynamic-info/v1/subscriptions/none"},
                                           Exposing{"ees",
                                                    "EES_CONFIG_FILE",
                                                    EES_PATH,
                                                    7845,
                                                    "eees-easregistration",
                                                    "/eees-easregistration/v1/registrations/none"}),
                         [](const auto& info) { return std::string(info.param.name); });
