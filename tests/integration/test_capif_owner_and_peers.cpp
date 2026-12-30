// ADR-0995. Two parts of CAPIF beside its ordinary calls, against real CCFs:
//  - RNAA (TS 33.122 6.5.3): a resource owner allows an API invoker, the token says whose
//    resources it is for, by client credentials and by an authorization code with PKCE; when the
//    resource owner takes it back, the AEF and the API invoker are told which token ends;
//  - interconnection (TS 23.222 8.25, TS 33.122 6.13): CCF A shares a service API with CCF B, an
//    API invoker onboarded at B finds it there and gets A's token through B; A's AEF asks A about
//    that API invoker, and a revocation at A reaches the API invoker.
#include <openssl/evp.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#include "capif_test_actors.hpp"

namespace {

using namespace capif_test;
namespace fs = std::filesystem;

constexpr const char* kPeerCcf = "https://127.0.0.1:7926";
constexpr const char* kPeerOpen = "https://127.0.0.1:7927";

template <typename Ok> bool soon(Ok ok, int seconds = 10) {
    for (int i = 0; i < seconds * 10; ++i) {
        if (ok()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

json claims_in(const std::string& token) {
    auto part = token.substr(token.find('.') + 1);
    part = part.substr(0, part.find('.'));
    std::ranges::replace(part, '-', '+');
    std::ranges::replace(part, '_', '/');
    part.resize((part.size() + 3) / 4 * 4, '=');
    std::string out(part.size(), '\0');
    EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                    reinterpret_cast<const unsigned char*>(part.data()),
                    static_cast<int>(part.size()));
    return json::parse(out.substr(0, out.rfind('}') + 1), nullptr, false);
}

http2::Client nf_client(const std::string& nf) {
    return http2::Client(http2::TlsConfig{.cert_path = CERTS_DIR "/" + nf + "/cert.pem",
                                          .key_path = CERTS_DIR "/" + nf + "/key.pem",
                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                          .verify = {}});
}

// A CCF with `change` made to its shipped configuration.
class Ccf {
public:
    // `database`: "/7" for one of its own, since CAPIF_REDIS_URL is before the configuration.
    template <typename Change>
    Ccf(const std::string& name, Change change, const std::string& database = {}) {
        file_ = fs::temp_directory_path() /
                ("capif-" + name + "-" + std::to_string(::getpid()) + ".json");
        std::ifstream in(CONFIG_DIR "/capif.json");
        auto config = json::parse(in);
        change(config);
        std::ofstream(file_) << config.dump();
        ::setenv("CAPIF_CONFIG_FILE", file_.c_str(), 1);
        const char* env = std::getenv("CAPIF_REDIS_URL");
        const std::string redis =
            env != nullptr ? env : config.at("redis_url").get<std::string>();
        ::setenv("CAPIF_REDIS_URL", (redis + database).c_str(), 1);
        process_ = std::make_unique<nf_test::SpawnedProcess>(CAPIF_PATH);
        ::setenv("CAPIF_REDIS_URL", redis.c_str(), 1);
        port_ = config.value("port", std::uint16_t{0});
        EXPECT_TRUE(nf_test::wait_tcp_listening(port_)) << name;
        EXPECT_TRUE(
            nf_test::wait_tcp_listening(config.value("onboarding_port", std::uint16_t{0})))
            << name;
        ::unsetenv("CAPIF_CONFIG_FILE");
    }
    ~Ccf() {
        process_.reset();
        fs::remove(file_);
    }

private:
    fs::path file_;
    std::uint16_t port_ = 0;
    std::unique_ptr<nf_test::SpawnedProcess> process_;
};

const std::string kOwner = "msisdn-971500000001";

} // namespace

TEST(CapifResourceOwner, AllowsAnApiInvokerAndTakesItBack) {
    Ccf ccf("owner", [](json& c) { c["resource_owner_functions"] = {"hello-nf"}; });
    Receiver receiver;
    Domain dom("owner");
    const auto name = "location-" + dom.apf.id;
    const auto api_id = dom.publish(
        name, {"OAUTH"}, {"CLIENT_CREDENTIALS", "AUTHORIZATION_CODE_WITH_PKCE"});
    const auto scope = "3gpp#" + dom.aef.id + ":" + name;
    Invoker inv({name});
    // RNAA and CAPIF_Ext1: 0x18. The flow without PKCE is not one that the AEF has.
    auto r = send(*inv.client,
                  "PUT",
                  inv.context_url(),
                  json{{"securityInfo",
                        json::array({{{"aefId", dom.aef.id},
                                      {"prefSecurityMethods", json::array({"OAUTH"})},
                                      {"grantType",
                                       {"AUTHORIZATION_CODE",
                                        "CLIENT_CREDENTIALS",
                                        "AUTHORIZATION_CODE_WITH_PKCE"}}}})},
                       {"notificationDestination", "https://127.0.0.1:7899/invoker"},
                       {"supportedFeatures", "18"}}
                      .dump());
    ASSERT_EQ(r.status, 201) << r.body;
    EXPECT_EQ(body_of(r)["securityInfo"][0]["grantType"],
              json({"CLIENT_CREDENTIALS", "AUTHORIZATION_CODE_WITH_PKCE"}));

    const std::string owner_field = "&resOwnerId=%7B%22gpsi%22%3A%22" + kOwner + "%22%7D";
    const auto error = [&](const std::string& more) {
        return body_of(inv.token(more)).value("error", "");
    };
    EXPECT_EQ(error(owner_field), "unauthorized_client"); // nobody has allowed it
    EXPECT_EQ(error("&resOwnerId=somebody"), "invalid_request");

    // CAPIF-8: only the configured resource owner function says what a resource owner allows.
    const auto consent = std::string(kCcf) + "/capif-resource-owner/v1/owners/" + kOwner +
                         "/authorizations/" + inv.id;
    const auto allow = json{{"scope", scope}}.dump();
    EXPECT_EQ(send(*inv.client, "PUT", consent, allow).status, 403);
    auto rof = nf_client("hello-nf");
    ASSERT_EQ(send(rof, "PUT", consent, allow).status, 200);

    r = inv.token(owner_field);
    ASSERT_EQ(r.status, 200) << r.body;
    const auto token = body_of(r).value("access_token", "");
    EXPECT_EQ(claims_in(token)["resOwnerId"], json({{"gpsi", kOwner}}));
    // Another resource owner has not.
    EXPECT_EQ(error("&resOwnerId=%7B%22gpsi%22%3A%22msisdn-971500000002%22%7D"),
              "unauthorized_client");

    // Finer levels (CAPIF_Ext1), as in the examples of TS 29.222 table 8.5.4.2.6-1.
    r = inv.token("&scope=3gpp%23" + dom.aef.id + "%3A" + name + "%3Ares.subscriptions%3Aop.read");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r).value("scope", ""), scope + ":op.read:res.subscriptions");

    // Taken back: which token ends is told to the AEF and to the API invoker.
    ASSERT_EQ(send(rof, "DELETE", consent).status, 204);
    const auto of_token = [&](const json& b) { return b.value("accessToken", "") == token; };
    const auto told = receiver.wait("/invoker", of_token);
    EXPECT_EQ(told.value("cause", ""), "AUTHORIZATION_ISSUE") << told.dump();
    const auto aef = receiver.wait("/aef-security/v1/revoke-authorization", [&](const json& b) {
        return of_token(b.value("revokeInfo", json::object()));
    });
    EXPECT_EQ(aef["revokeInfo"]["apiIds"], json::array({api_id})) << aef.dump();
    EXPECT_EQ(error(owner_field), "unauthorized_client");

    // The authorization code flow with PKCE (the verifier and challenge of RFC 7636 appendix B).
    const auto codes = std::string(kCcf) + "/capif-resource-owner/v1/owners/" + kOwner + "/codes";
    const json ask{{"clientId", inv.id},
                   {"redirectUri", "https://app.example/back"},
                   {"scope", scope},
                   {"codeChallenge", "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"},
                   {"codeChallengeMethod", "S256"},
                   {"state", "a b"}};
    const auto new_code = [&] {
        const auto made = send(rof, "POST", codes, ask.dump());
        EXPECT_EQ(made.status, 201) << made.body;
        const auto location = body_of(made).value("location", "");
        EXPECT_TRUE(location.starts_with("https://app.example/back?code=")) << location;
        EXPECT_TRUE(location.ends_with("&state=a%20b")) << location;
        const auto at = location.find("code=") + 5;
        return location.substr(at, location.find('&') - at);
    };
    const auto with_code = [&](const std::string& code, const std::string& verifier) {
        return send(*inv.client,
                    "POST",
                    std::string(kCcf) + "/capif-security/v1/securities/" + inv.id + "/token",
                    "grant_type=authorization_code&client_id=" + inv.id + "&authCode=" + code +
                        "&code_verifier=" + verifier + owner_field,
                    "application/x-www-form-urlencoded");
    };
    const std::string verifier = "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk";
    auto code = new_code();
    EXPECT_EQ(body_of(with_code(code, std::string(43, 'x'))).value("error", ""), "invalid_grant");
    EXPECT_EQ(with_code(code, verifier).status, 400) << "a code is good once, also a wrong try";
    code = new_code();
    r = with_code(code, verifier);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(claims_in(body_of(r).value("access_token", ""))["resOwnerId"],
              json({{"gpsi", kOwner}}));
    EXPECT_EQ(with_code(code, verifier).status, 400);
    EXPECT_EQ(send(rof, "DELETE", consent).status, 204); // the token of the code is revoked too

    // The operator gives back what an AEF revoked.
    EXPECT_EQ(send(*inv.client, "DELETE", std::string(kInvokers) + "/" + inv.id).status, 204);
}

TEST(CapifInterconnection, AnApiInvokerOfOneCcfCallsAServiceApiOfAnother) {
    // Both have the lab's certificate, CN "capif"; B has its own database and ports.
    const auto peer = [](const char* id, const std::string& url, const char* domain) {
        return json::array({{{"ccf_id", id},
                             {"base_url", url},
                             {"certificate_cn", "capif"},
                             {"provider_domain", domain},
                             {"same_provider", false}}});
    };
    Ccf a("a", [&](json& c) { c["peers"] = peer("ccf-b", kPeerCcf, "operator-b"); });
    Ccf b("b", [&](json& c) {
        c["peers"] = peer("capif-ccf-lab", kCcf, "operator-a");
        c["port"] = 7926;
        c["onboarding_port"] = 7927;
        c["metrics_bind_address"] = "127.0.0.1:9599";
        c["api_root"] = kPeerCcf;
        c["onboarding_api_root"] = kPeerOpen;
        c["ccf_id"] = "ccf-b";
    }, "/7");
    Receiver receiver;
    Domain dom("shared");
    const auto name = "shared-" + dom.apf.id;
    const auto secret = "own-" + dom.apf.id;
    const auto api_id = dom.publish(name, {"OAUTH"}, {}, {"operator-b"});
    dom.publish(secret, {"OAUTH"});

    // B has it, as an API of A's, and not the other one.
    auto open = onboarding_client();
    const auto at_b = [&](const std::string& api) {
        const auto r = send(open,
                            "GET",
                            std::string(kPeerOpen) + "/open-api-disc/v1/service-apis?api-names=" +
                                api);
        return body_of(r).value("discApis", json::array());
    };
    ASSERT_TRUE(soon([&] { return at_b(name).size() == 1; })) << at_b(name).dump();
    EXPECT_TRUE(at_b(secret).empty());

    // An API invoker of B.
    Invoker inv({name}, kPeerOpen, kPeerCcf, "ccf-b");
    ASSERT_EQ(inv.negotiate(dom.aef.id, {"OAUTH"}).status, 201);
    EXPECT_EQ(body_of(inv.token()).value("error", ""), "invalid_scope"); // the scope is required
    const auto scope = "3gpp%23" + dom.aef.id + "%3A" + name;
    auto r = inv.token("&scope=" + scope);
    ASSERT_EQ(r.status, 200) << r.body;
    // It is A's token: the AEF, which knows A only, can check it.
    sbi_core::jwt::Verifier verifier(CERTS_DIR "/capif-token/public.pem", inv.id);
    EXPECT_TRUE(verifier.verify(body_of(r).value("access_token", "")).valid);

    // A's AEF asks A, which asks B (8.25.3.10).
    const auto at_a = std::string(kCcf) + "/capif-security/v1/trustedInvokers/" + inv.id;
    r = send(*dom.aef.client, "GET", at_a + "?authorizationInfo=true&authenticationInfo=true");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r)["securityInfo"][0].value("authorizationInfo", ""),
              "3gpp#" + dom.aef.id + ":" + name);

    // A's AEF revokes: B's API invoker is told, with B's name of the service API; no new token.
    r = send(*dom.aef.client,
             "POST",
             at_a + "/delete",
             json{{"apiInvokerId", inv.id},
                  {"apiIds", json::array({api_id})},
                  {"cause", "OVERLIMIT_USAGE"}}
                 .dump());
    ASSERT_EQ(r.status, 204) << r.body;
    const auto told = receiver.wait("/invoker", [](const json&) { return true; });
    EXPECT_EQ(told["apiIds"], json::array({at_b(name)[0].value("apiId", "")})) << told.dump();
    EXPECT_EQ(body_of(inv.token("&scope=" + scope)).value("error", ""), "invalid_scope");
    EXPECT_EQ(send(*inv.client,
                   "DELETE",
                   std::string(kPeerCcf) + "/api-invoker-management/v1/onboardedInvokers/" + inv.id)
                  .status,
              204);

    // Unpublished at A, gone at B.
    r = send(*dom.apf.client,
             "DELETE",
             std::string(kPublished) + "/" + dom.apf.id + "/service-apis/" + api_id);
    ASSERT_EQ(r.status, 204) << r.body;
    EXPECT_TRUE(soon([&] { return at_b(name).empty(); }));
}
