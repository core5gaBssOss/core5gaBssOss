// ADR-0993. What follows onboarding and publishing, against a real CCF over TLS 1.3 HTTP/2 with
// Valkey, and a receiver that stands for the API invoker, the subscribers and the AEF:
//  - Obtain_Security_Method and Obtain_Authorization (TS 29.222 5.6.2.2, 5.6.2.3): the method both
//    sides have, an access token signed by the CCF with the claims of table 8.5.4.2.8-1 and TS
//    33.122 C.2.2, the OAuth errors of table 8.5.5.3-1;
//  - Obtain_API_Invoker_Info (5.6.2.4) by the AEF, and Revoke_Authorization (5.6.2.5): the API
//    invoker, the subscribers and (when another function asks) the AEF are told, no token after it;
//  - events (5.4), invocation logs and their audit (5.8, 5.9), the access control policy (5.10),
//    routing (5.12) and the open discovery (5.13).
#include "sbi_core/http2_server.hpp"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "capif_test_client.hpp"

namespace {

using namespace capif_test;

constexpr const char* kCcf = "https://127.0.0.1:7826";
constexpr unsigned short kReceiverPort = 7899;

// Takes every POST and keeps it.
class Receiver {
public:
    struct Got {
        std::string path;
        json body;
    };
    Receiver()
        : server_(ioc_,
                  "127.0.0.1",
                  kReceiverPort,
                  http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                   .verify = {}}) {
        for (const char* path : {"/invoker", "/events", "/aef-security/v1/revoke-authorization"}) {
            server_.add_route(
                "POST",
                path,
                [this](const http2::Request& req) {
                    {
                        const std::lock_guard lock(mutex_);
                        got_.push_back({req.path, json::parse(req.body, nullptr, false)});
                    }
                    more_.notify_all();
                    http2::Response r;
                    r.status = 204;
                    return r;
                },
                http2::RouteAuth::None);
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    // The first message to `path` for which `ok` holds, taken out; null after 5 s.
    template <typename Ok> json wait(const std::string& path, Ok ok) {
        std::unique_lock lock(mutex_);
        json out;
        more_.wait_for(lock, std::chrono::seconds(5), [&] {
            for (auto it = got_.begin(); it != got_.end(); ++it) {
                if (it->path == path && ok(it->body)) {
                    out = it->body;
                    got_.erase(it);
                    return true;
                }
            }
            return false;
        });
        return out;
    }
    json event(const std::string& type) {
        return wait("/events", [&type](const json& b) { return b.value("events", "") == type; });
    }
    bool has(const std::string& type) {
        const std::lock_guard lock(mutex_);
        return std::ranges::any_of(
            got_, [&type](const Got& g) { return g.body.value("events", "") == type; });
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable more_;
    std::vector<Got> got_;
};

struct Function {
    KeyPair key;
    std::string id;
    std::unique_ptr<http2::Client> client;
    explicit Function(const std::string& name) : key(name) {}
};

// A provider domain with one function of each role.
struct Domain {
    Function amf, apf, aef;
    std::string id;
    explicit Domain(const std::string& name)
        : amf(name + "-amf"), apf(name + "-apf"), aef(name + "-aef") {
        auto bootstrap = onboarding_client();
        json funcs = json::array();
        for (const auto& [f, role] :
             {std::pair{&amf, "AMF"}, std::pair{&apf, "APF"}, std::pair{&aef, "AEF"}}) {
            funcs.push_back({{"regInfo", {{"apiProvPubKey", f->key.public_pem()}}},
                             {"apiProvFuncRole", role}});
        }
        const auto created = send(bootstrap,
                                  "POST",
                                  kRegistrations,
                                  json{{"regSec", credential()}, {"apiProvFuncs", funcs}}.dump());
        EXPECT_EQ(created.status, 201) << created.body;
        const auto dom = body_of(created);
        id = dom.value("apiProvDomId", "");
        for (const auto& f : dom["apiProvFuncs"]) {
            const auto role = f.value("apiProvFuncRole", "");
            auto& to = role == "AMF" ? amf : role == "APF" ? apf : aef;
            to.id = f.value("apiProvFuncId", "");
            to.client = std::make_unique<http2::Client>(http2::TlsConfig{
                .cert_path = write_cert(to.key, f["regInfo"].value("apiProvCert", "")),
                .key_path = (to.key.dir / "key.pem").string(),
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {},
            });
        }
    }
    ~Domain() { send(*amf.client, "DELETE", std::string(kRegistrations) + "/" + id); }
    static std::string write_cert(const KeyPair& key, const std::string& pem) {
        std::ofstream(key.dir / "cert.pem") << pem;
        return (key.dir / "cert.pem").string();
    }
    // Publishes `name` at the AEF, whose own APIs are at the receiver. Gives its apiId.
    std::string publish(const std::string& name, const json& methods = {"OAUTH", "PKI"}) const {
        const json api{
            {"apiName", name},
            {"serviceAPICategory", "monitoring"},
            {"aefProfiles",
             json::array({{{"aefId", aef.id},
                           {"versions", json::array({{{"apiVersion", "v1"}}})},
                           {"protocol", "HTTP_2"},
                           {"dataFormat", "JSON"},
                           {"securityMethods", methods},
                           {"interfaceDescriptions",
                            json::array({{{"ipv4Addr", "127.0.0.1"}, {"port", kReceiverPort}}})}}})}};
        const auto r = send(*apf.client,
                            "POST",
                            std::string(kPublished) + "/" + apf.id + "/service-apis",
                            api.dump());
        EXPECT_EQ(r.status, 201) << r.body;
        return body_of(r).value("apiId", "");
    }
};

struct Invoker {
    static inline int count = 0;
    KeyPair key{"access-invoker-" + std::to_string(++count)};
    std::string id;
    std::unique_ptr<http2::Client> client;
    explicit Invoker(const std::vector<std::string>& api_names) {
        auto ask = onboarding_request(key);
        json list = json::array();
        for (const auto& n : api_names) {
            list.push_back({{"apiName", n}});
        }
        ask["apiList"] = {{"serviceAPIDescriptions", list}};
        auto open = onboarding_client();
        const auto r = send(open, "POST", kOnboard, ask.dump(), "application/json", credential());
        EXPECT_EQ(r.status, 201) << r.body;
        const auto inv = body_of(r);
        id = inv.value("apiInvokerId", "");
        client = std::make_unique<http2::Client>(http2::TlsConfig{
            .cert_path = Domain::write_cert(
                key, inv["onboardingInformation"].value("apiInvokerCertificate", "")),
            .key_path = (key.dir / "key.pem").string(),
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {},
        });
    }
    std::string context_url() const {
        return std::string(kCcf) + "/capif-security/v1/trustedInvokers/" + id;
    }
    http2::ClientResponse negotiate(const std::string& aef_id, const json& methods) {
        return send(*client,
                    "PUT",
                    context_url(),
                    json{{"securityInfo",
                          json::array({{{"aefId", aef_id}, {"prefSecurityMethods", methods}}})},
                         {"notificationDestination",
                          "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/invoker"},
                         {"supportedFeatures", "0"}}
                        .dump());
    }
    http2::ClientResponse token(const std::string& more = {}) {
        return send(*client,
                    "POST",
                    std::string(kCcf) + "/capif-security/v1/securities/" + id + "/token",
                    "grant_type=client_credentials&client_id=" + id + more,
                    "application/x-www-form-urlencoded");
    }
};

json claims_of(const std::string& token) {
    const auto a = token.find('.');
    const auto b = token.find('.', a + 1);
    std::string part = token.substr(a + 1, b - a - 1);
    std::ranges::replace(part, '-', '+');
    std::ranges::replace(part, '_', '/');
    part.resize((part.size() + 3) / 4 * 4, '=');
    std::string out(part.size(), '\0');
    const int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                                  reinterpret_cast<const unsigned char*>(part.data()),
                                  static_cast<int>(part.size()));
    out.resize(n < 0 ? 0 : static_cast<std::size_t>(n));
    return json::parse(out.substr(0, out.rfind('}') + 1), nullptr, false);
}

class CapifAccess : public ::testing::Test {
protected:
    nf_test::SpawnedProcess capif_{CAPIF_PATH};
    Receiver receiver_;

    void SetUp() override {
        ASSERT_TRUE(nf_test::wait_tcp_listening(7826)) << "capif not listening on 7826";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7827)) << "capif not listening on 7827";
    }
    // Subscribes and gives the subscription's URL.
    static std::string subscribe(http2::Client& c,
                                 const std::string& who,
                                 const json& events,
                                 const json& more = json::object()) {
        json body{{"events", events},
                  {"notificationDestination",
                   "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/events"},
                  {"supportedFeatures", "4"}};
        body.update(more);
        const auto r = send(c,
                            "POST",
                            std::string(kCcf) + "/capif-events/v1/" + who + "/subscriptions",
                            body.dump());
        EXPECT_EQ(r.status, 201) << r.body;
        return header(r, "location");
    }
};

} // namespace

TEST_F(CapifAccess, AnApiInvokerGetsATokenAndLosesItWhenTheAefRevokes) {
    Domain dom("token");
    const auto name = "monitoring-" + dom.apf.id;
    const auto other = "qos-" + dom.apf.id;
    const auto api_id = dom.publish(name);
    dom.publish(other); // published, and not in the API invoker's list
    Invoker inv({name});

    // Without a security context there is no token.
    auto r = inv.token();
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(body_of(r).value("error", ""), "unauthorized_client");

    // PSK is not supported by this CCF: the next one that both have is selected.
    r = inv.negotiate(dom.aef.id, {"PSK", "OAUTH", "PKI"});
    ASSERT_EQ(r.status, 201) << r.body;
    EXPECT_EQ(header(r, "location"), inv.context_url());
    EXPECT_EQ(body_of(r)["securityInfo"][0].value("selSecurityMethod", ""), "OAUTH");

    r = inv.token();
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(header(r, "cache-control"), "no-store");
    const auto scope = "3gpp#" + dom.aef.id + ":" + name;
    EXPECT_EQ(body_of(r).value("scope", ""), scope);
    EXPECT_EQ(body_of(r).value("token_type", ""), "Bearer");
    EXPECT_EQ(body_of(r).value("expires_in", 0), 600);
    const auto token = body_of(r).value("access_token", "");
    // Signed with the CCF's token key, "iss" the API invoker.
    sbi_core::jwt::Verifier verifier(CERTS_DIR "/capif-token/public.pem", inv.id);
    const auto v = verifier.verify(token);
    EXPECT_TRUE(v.valid) << v.error;
    const auto claims = claims_of(token);
    EXPECT_EQ(claims.value("iss", ""), inv.id);
    EXPECT_EQ(claims.value("client_id", ""), inv.id);
    EXPECT_EQ(claims.value("scope", ""), scope);
    EXPECT_EQ(claims["aud"], json::array({dom.aef.id}));

    // The OAuth errors.
    const auto error = [&](const std::string& more) { return body_of(inv.token(more)).value("error", ""); };
    EXPECT_EQ(error("&scope=3gpp%23" + dom.aef.id + "%3A" + other), "invalid_scope");
    EXPECT_EQ(error("&scope=monitoring"), "invalid_scope");
    EXPECT_EQ(error("&client_secret=x"), "invalid_client");
    EXPECT_EQ(error("&client_id=" + inv.id), "invalid_request");
    Invoker thief({name});
    r = send(*thief.client,
             "POST",
             std::string(kCcf) + "/capif-security/v1/securities/" + inv.id + "/token",
             "grant_type=client_credentials&client_id=" + inv.id,
             "application/x-www-form-urlencoded");
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(body_of(r).value("error", ""), "invalid_client");

    // The AEF asks what it needs to know; another API invoker does not get it.
    r = send(*dom.aef.client, "GET", inv.context_url() + "?authenticationInfo=true&authorizationInfo=true");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r)["securityInfo"][0].value("authorizationInfo", ""), scope);
    EXPECT_NE(body_of(r)["securityInfo"][0].value("authenticationInfo", "").find("BEGIN CERTIFICATE"),
              std::string::npos);
    EXPECT_EQ(send(*thief.client, "GET", inv.context_url()).status, 403);

    // The API management function revokes: the AEF, the API invoker and the subscriber are told.
    subscribe(*dom.aef.client, dom.aef.id, {"API_INVOKER_AUTHORIZATION_REVOKED"});
    const json revoke{{"apiInvokerId", inv.id}, {"apiIds", {api_id}}, {"cause", "OVERLIMIT_USAGE"}};
    Domain stranger("stranger");
    EXPECT_EQ(send(*stranger.aef.client, "POST", inv.context_url() + "/delete", revoke.dump()).status, 400);
    r = send(*dom.amf.client, "POST", inv.context_url() + "/delete", revoke.dump());
    ASSERT_EQ(r.status, 204) << r.body;
    const auto any = [](const json&) { return true; };
    const auto told = receiver_.wait("/invoker", any);
    EXPECT_EQ(told.value("apiInvokerId", ""), inv.id);
    EXPECT_EQ(told["apiIds"], json::array({api_id}));
    EXPECT_EQ(told.value("cause", ""), "OVERLIMIT_USAGE");
    const auto aef = receiver_.wait("/aef-security/v1/revoke-authorization", any);
    EXPECT_EQ(aef["revokeInfo"].value("aefId", ""), dom.aef.id) << aef.dump();
    const auto event = receiver_.event("API_INVOKER_AUTHORIZATION_REVOKED");
    EXPECT_EQ(event["eventDetail"]["apiInvokerIds"], json::array({inv.id})) << event.dump();

    EXPECT_EQ(error(""), "invalid_scope");
    // Negotiating again does not give it back.
    r = send(*inv.client, "POST", inv.context_url() + "/update",
             json{{"securityInfo",
                   json::array({{{"aefId", dom.aef.id}, {"prefSecurityMethods", {"OAUTH"}}}})},
                  {"notificationDestination", "https://127.0.0.1:7899/invoker"}}
                 .dump());
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(error(""), "invalid_scope");

    // All of it: only the domain that exposes it all.
    EXPECT_EQ(send(*stranger.aef.client, "DELETE", inv.context_url()).status, 403);
    EXPECT_EQ(send(*dom.aef.client, "DELETE", inv.context_url()).status, 204);
    EXPECT_EQ(send(*dom.aef.client, "GET", inv.context_url()).status, 404);
    for (auto* i : {&inv, &thief}) {
        EXPECT_EQ(send(*i->client, "DELETE", std::string(kInvokers) + "/" + i->id).status, 204);
    }
}

TEST_F(CapifAccess, SubscribersAreToldWhatTheyAskedForAndMaySee) {
    Domain dom("events");
    Domain stranger("events-other");
    const auto url = subscribe(*dom.aef.client,
                               dom.aef.id,
                               {"SERVICE_API_AVAILABLE",
                                "SERVICE_API_UNAVAILABLE",
                                "API_INVOKER_ONBOARDED",
                                "API_INVOKER_OFFBOARDED",
                                "SERVICE_API_INVOCATION_FAILURE",
                                "ACCESS_CONTROL_POLICY_UPDATE"});
    const auto name = "events-" + dom.apf.id;
    const auto api_id = dom.publish(name);
    auto e = receiver_.event("SERVICE_API_AVAILABLE");
    EXPECT_EQ(e["eventDetail"]["apiIds"], json::array({api_id})) << e.dump();
    EXPECT_FALSE(e["eventDetail"].contains("serviceAPIDescriptions")); // no ApiStatusMonitoring
    e = receiver_.event("ACCESS_CONTROL_POLICY_UPDATE");
    EXPECT_EQ(e["eventDetail"]["accCtrlPolList"].value("apiId", ""), api_id) << e.dump();

    Invoker inv({name});
    e = receiver_.event("API_INVOKER_ONBOARDED");
    EXPECT_EQ(e["eventDetail"]["apiInvokerIds"], json::array({inv.id})) << e.dump();

    // An API invoker may not watch the calls of others; nor may one subscribe as another.
    const json calls{{"events", {"SERVICE_API_INVOCATION_SUCCESS"}},
                     {"notificationDestination", "https://127.0.0.1:7899/events"}};
    EXPECT_EQ(send(*inv.client, "POST", std::string(kCcf) + "/capif-events/v1/" + inv.id + "/subscriptions", calls.dump()).status, 403);
    EXPECT_EQ(send(*inv.client, "POST", std::string(kCcf) + "/capif-events/v1/" + dom.aef.id + "/subscriptions", calls.dump()).status, 403);
    auto plain = calls;
    plain["notificationDestination"] = "http://127.0.0.1:7899/events";
    EXPECT_EQ(send(*dom.aef.client, "POST", std::string(kCcf) + "/capif-events/v1/" + dom.aef.id + "/subscriptions", plain.dump()).status, 400);

    // Logs: only of the domain's own APIs; an event for the outcome; the audit by the management
    // function of the domain only.
    const auto logs = std::string(kCcf) + "/api-invocation-logs/v1/" + dom.aef.id + "/logs";
    const json entry{{"apiId", api_id},   {"apiName", name},        {"apiVersion", "v1"},
                     {"resourceName", "subscriptions"}, {"protocol", "HTTP_2"},
                     {"operation", "POST"}, {"result", "201"},
                     {"invocationTime", "2026-12-30T10:00:00Z"}};
    auto failed = entry;
    failed["result"] = "403";
    failed["invocationTime"] = "2026-12-30T11:00:00Z";
    const json log{{"aefId", dom.aef.id}, {"apiInvokerId", inv.id}, {"logs", {entry, failed}}};
    EXPECT_EQ(send(*stranger.aef.client, "POST", logs, log.dump()).status, 403);
    auto r = send(*dom.aef.client, "POST", logs, log.dump());
    ASSERT_EQ(r.status, 201) << r.body;
    EXPECT_EQ(header(r, "location").rfind(logs + "/", 0), 0U);
    e = receiver_.event("SERVICE_API_INVOCATION_FAILURE");
    ASSERT_EQ(e["eventDetail"]["invocationLogs"][0]["logs"].size(), 1U) << e.dump();
    EXPECT_FALSE(receiver_.has("SERVICE_API_INVOCATION_SUCCESS")); // not asked for

    const auto audit = std::string(kCcf) + "/logs/v1/apiInvocationLogs?api-invoker-id=" + inv.id;
    r = send(*dom.amf.client, "GET", audit);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r)["logs"].size(), 2U);
    r = send(*dom.amf.client, "GET", audit + "&time-range-start=2026-12-30T10:30:00Z&supported-features=1");
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(body_of(r)["multipleInvocationLogs"].size(), 1U) << r.body;
    EXPECT_EQ(body_of(r)["multipleInvocationLogs"][0]["logs"][0].value("result", ""), "403");
    EXPECT_EQ(send(*stranger.amf.client, "GET", audit).status, 404);
    EXPECT_EQ(send(*dom.aef.client, "GET", audit).status, 403);

    // PATCH: the subscription asks for less.
    r = send(*dom.aef.client, "PATCH", url, R"({"events":["API_INVOKER_OFFBOARDED"]})", "application/merge-patch+json");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(send(*inv.client, "DELETE", std::string(kInvokers) + "/" + inv.id).status, 204);
    e = receiver_.event("API_INVOKER_OFFBOARDED");
    EXPECT_EQ(e["eventDetail"]["apiInvokerIds"], json::array({inv.id})) << e.dump();
    EXPECT_EQ(send(*dom.aef.client, "DELETE", url).status, 204);
    EXPECT_EQ(send(*dom.aef.client, "DELETE", url).status, 404);
}

TEST_F(CapifAccess, ASubscriptionForOneReportEndsAfterIt) {
    Domain dom("once");
    const auto url = subscribe(*dom.apf.client,
                               dom.apf.id,
                               {"SERVICE_API_AVAILABLE"},
                               {{"eventReq", {{"notifMethod", "ONE_TIME"}}}});
    dom.publish("once-" + dom.apf.id);
    EXPECT_FALSE(receiver_.event("SERVICE_API_AVAILABLE").is_null());
    // The report is sent before the subscription ends: allow it a moment.
    int status = 204;
    for (int i = 0; i < 20 && status != 404; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        status = static_cast<int>(
            send(*dom.apf.client, "PATCH", url, "{}", "application/merge-patch+json").status);
    }
    EXPECT_EQ(status, 404);
}

TEST_F(CapifAccess, TheAefGetsPolicyAndRoutingAndEverybodyFindsTheApi) {
    Domain dom("policy");
    Domain stranger("policy-other");
    const auto name = "policy-" + dom.apf.id;
    const auto api_id = dom.publish(name);
    Invoker inv({name});

    const auto policy = std::string(kCcf) + "/access-control-policy/v1/accessControlPolicyList/" + api_id;
    EXPECT_EQ(send(*dom.aef.client, "GET", policy).status, 400); // aef-id is mandatory
    auto r = send(*dom.aef.client, "GET", policy + "?aef-id=" + dom.aef.id);
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(body_of(r)["apiInvokerPolicies"].size(), 1U) << r.body;
    EXPECT_EQ(body_of(r)["apiInvokerPolicies"][0].value("apiInvokerId", ""), inv.id);
    // config/capif.json: 50 a second for everybody.
    EXPECT_EQ(body_of(r)["apiInvokerPolicies"][0].value("allowedInvocationsPerSecond", 0), 50);
    EXPECT_EQ(send(*stranger.aef.client, "GET", policy + "?aef-id=" + stranger.aef.id).status, 404);

    r = send(*dom.aef.client, "GET", std::string(kCcf) + "/capif-routing-info/v1/service-apis/" + api_id + "?aef-id=" + dom.aef.id);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r)["routingRules"][0]["aefProfile"].value("aefId", ""), dom.aef.id);

    // Open discovery, at the listener without client certificates: which APIs, not where.
    auto open = onboarding_client();
    const std::string disc = "https://127.0.0.1:7827/open-api-disc/v1/service-apis?api-names=" + name;
    r = send(open, "GET", disc);
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(body_of(r)["discApis"].size(), 1U) << r.body;
    EXPECT_EQ(body_of(r)["discApis"][0].value("apiId", ""), api_id);
    EXPECT_FALSE(body_of(r)["discApis"][0]["aefProfiles"][0].contains("interfaceDescriptions"));
    r = send(open, "GET", disc + "&protocols=HTTP_1_1");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(body_of(r)["discApis"].empty()) << r.body;
    EXPECT_EQ(send(*inv.client, "DELETE", std::string(kInvokers) + "/" + inv.id).status, 204);
}
