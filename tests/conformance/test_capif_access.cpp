// ADR-0993 to ADR-0995. The decisions of the CAPIF core function and of the API exposing functions
// that need no network: the scope of an access token (TS 29.222 table 8.5.4.2.6-1), the choice of
// the security method (5.6.2.2), the access control policy (table 8.6.4.2.3-1), who gets which
// event, what a CCF shares with another one (8.2.4.2.8 and 8.2.4.2.9) and PKCE (RFC 7636).
#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <vector>

#include "capif_access.hpp"
#include "capif_aef/policy.hpp"
#include "capif_aef/scope.hpp"
#include "interconnect.hpp"

#include <gtest/gtest.h>

namespace {

using capif::parse_scope;
using nlohmann::json;

sbi_gen::ServiceAPIDescription api(const std::string& id,
                                   const std::string& aef,
                                   const json& methods,
                                   const json& grants = json()) {
    json profile{{"aefId", aef},
                 {"versions", json::array({{{"apiVersion", "v1"}}})},
                 {"securityMethods", methods}};
    if (!grants.is_null()) {
        profile["grantTypes"] = grants;
    }
    return json{{"apiName", "n-" + id}, {"apiId", id}, {"aefProfiles", json::array({profile})}}
        .get<sbi_gen::ServiceAPIDescription>();
}

TEST(CapifScope, ReadsAndWritesTheFormOfTs29222) {
    const auto s = parse_scope("3gpp#aef1:a,b;aef2:c:res.subscriptions:op.create");
    ASSERT_TRUE(s);
    EXPECT_EQ(s->at("aef1").size(), 2U);
    EXPECT_EQ(s->at("aef2").at("c"), (capif::Levels{"op.create", "res.subscriptions"}));
    EXPECT_EQ(parse_scope(capif::format_scope(*s)), s);
    for (const char* bad : {"",
                            "3gpp#",
                            "aef1:a",
                            "3gpp#aef1",
                            "3gpp#aef1:",
                            "3gpp#:a",
                            "3gpp#aef1:a;",
                            "3gpp#aef1:a,,b",
                            "3gpp#aef1:a:x.y"}) {
        EXPECT_FALSE(parse_scope(bad)) << bad;
    }
}

TEST(CapifScope, CoversOnlyWhatIsNoWider) {
    const auto all = *parse_scope("3gpp#aef1:a,b");
    const auto fine = *parse_scope("3gpp#aef1:a:op.read");
    EXPECT_TRUE(capif::covers(all, fine));
    EXPECT_FALSE(capif::covers(fine, *parse_scope("3gpp#aef1:a")));
    EXPECT_FALSE(capif::covers(all, *parse_scope("3gpp#aef2:a")));
    EXPECT_EQ(capif::common(all, fine), fine);
    EXPECT_EQ(capif::common(fine, all), fine);
    EXPECT_TRUE(capif::common(*parse_scope("3gpp#aef1:a:op.create"), fine).empty());
    EXPECT_TRUE(capif::common(all, *parse_scope("3gpp#aef2:a")).empty());
}

TEST(CapifScope, LevelsBoundTheRequest) {
    const capif::Levels read{"op.read", "res.subscriptions"};
    EXPECT_TRUE(capif::level_allows(read, "GET", "/api/v1/af/subscriptions/7"));
    EXPECT_FALSE(capif::level_allows(read, "DELETE", "/api/v1/af/subscriptions/7"));
    EXPECT_FALSE(capif::level_allows(read, "GET", "/api/v1/af/transactions"));
    EXPECT_TRUE(capif::level_allows({}, "DELETE", "/api/v1/af"));
}

TEST(CapifSecurityChoice, TakesTheFirstPreferredThatEveryApiHas) {
    const std::vector apis{
        api("1", "aef1", {"PKI", "OAUTH"}, {"CLIENT_CREDENTIALS"}),
        api("2", "aef1", {"OAUTH"}, {"CLIENT_CREDENTIALS", "AUTHORIZATION_CODE"}),
        api("3", "aef2", {"PSK"})};
    const auto info = json{{"aefId", "aef1"}, {"prefSecurityMethods", {"PKI", "OAUTH"}}}
                          .get<sbi_gen::SecurityInformation>();
    const auto c = capif::choose(info, apis, {"PKI", "OAUTH"});
    EXPECT_EQ(c.aef_id, "aef1");
    EXPECT_EQ(c.method, "OAUTH") << "API 2 has no PKI";
    EXPECT_EQ(c.api_ids, (std::set<std::string>{"1", "2"}));
    EXPECT_EQ(c.grants, (std::set<std::string>{"CLIENT_CREDENTIALS"})) << "what both have";
    EXPECT_FALSE(capif::choose(info, apis, {"PSK"}).method);
}

TEST(CapifPkce, TheExampleOfRfc7636AppendixB) {
    EXPECT_EQ(capif::code_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
              "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    EXPECT_EQ(capif::code_challenge("too short"), "");
    EXPECT_EQ(capif::code_challenge(std::string(43, '+')), "");
    EXPECT_EQ(capif::code_challenge(std::string(129, 'a')), "");
}

TEST(CapifPkce, ClaimsOfReadsTheSecondPartOfAToken) {
    EXPECT_EQ(capif::claims_of("eyJhIjoxfQ"), json({{"a", 1}}));
    EXPECT_TRUE(capif::claims_of("").empty());
    EXPECT_TRUE(capif::claims_of("****").empty());
}

TEST(CapifPolicy, TheMostPreciseRuleDecides) {
    const auto rule = [](const char* name, const char* invoker, int total) {
        capif::PolicyRule r;
        r.api_name = name;
        r.api_invoker_id = invoker;
        r.policy.apiInvokerId = invoker;
        r.policy.allowedTotalInvocations = total;
        return r;
    };
    const std::vector rules{
        rule("*", "*", 1), rule("a", "*", 2), rule("*", "i", 3), rule("a", "i", 4)};
    const auto total = [&](const char* name, const char* invoker) {
        const auto p = capif::policy_of(rules, name, invoker);
        EXPECT_TRUE(p);
        EXPECT_EQ(p->apiInvokerId, invoker);
        return p->allowedTotalInvocations.value_or(0);
    };
    EXPECT_EQ(total("a", "i"), 4);
    EXPECT_EQ(total("b", "i"), 3);
    EXPECT_EQ(total("a", "j"), 2);
    EXPECT_EQ(total("b", "j"), 1);
    EXPECT_FALSE(capif::policy_of({}, "a", "i"));
}

TEST(CapifPolicy, TheGateCountsAndRemembers) {
    sbi_gen::ApiInvokerPolicy p;
    p.apiInvokerId = "i";
    p.allowedTotalInvocations = 3;
    p.allowedInvocationsPerSecond = 2;
    capif::PolicyGate gate;
    const auto t = std::chrono::system_clock::now();
    EXPECT_FALSE(gate.admit(p, "i", "a", t));
    EXPECT_FALSE(gate.admit(p, "i", "a", t));
    EXPECT_EQ(gate.admit(p, "i", "a", t), capif::Refusal::TooFast);
    EXPECT_FALSE(gate.admit(p, "j", "a", t)) << "each API invoker by itself";
    EXPECT_FALSE(gate.admit(p, "i", "a", t + std::chrono::seconds(1)));
    EXPECT_EQ(gate.admit(p, "i", "a", t + std::chrono::seconds(9)), capif::Refusal::TooMany);
    capif::PolicyGate later;
    later.restore(gate.totals());
    EXPECT_EQ(later.admit(p, "i", "a", t + std::chrono::seconds(9)), capif::Refusal::TooMany);
}

TEST(CapifEvents, AnApiInvokerSeesOnlyWhatIsAboutItself) {
    const std::vector<sbi_gen::CAPIFEvent> events{
        json("SERVICE_API_AVAILABLE").get<sbi_gen::CAPIFEvent>(),
        json("SERVICE_API_INVOCATION_SUCCESS").get<sbi_gen::CAPIFEvent>()};
    capif::Event available{.type = "SERVICE_API_AVAILABLE", .api_id = "1"};
    EXPECT_TRUE(capif::wants({.id = "i"}, events, {}, available));
    capif::Event call{.type = "SERVICE_API_INVOCATION_SUCCESS",
                      .api_id = "1",
                      .invoker_id = "j",
                      .provider_domain = "d"};
    EXPECT_FALSE(capif::wants({.id = "i"}, events, {}, call));
    EXPECT_TRUE(capif::wants({.id = "f", .provider_domain = "d"}, events, {}, call));
    EXPECT_FALSE(capif::wants({.id = "f", .provider_domain = "other"}, events, {}, call));
}

TEST(CapifInterconnection, SharesOnlyWhatIsShareableWithThatDomain) {
    const auto peers = capif::parse_peers(json::parse(R"([{"ccf_id": "ccf-b",
        "base_url": "https://b", "certificate_cn": "b", "provider_domain": "dom-b",
        "same_provider": false}])"));
    ASSERT_TRUE(peers) << peers.error();
    const auto& b = peers->front();
    auto a = api("1", "aef1", {"OAUTH"});
    EXPECT_FALSE(capif::shared_with(a, b));
    const auto share = [&a](const char* text) {
        a.shareableInfo = json::parse(text).get<sbi_gen::ShareableInformation>();
    };
    share(R"({"isShareable": true})");
    EXPECT_TRUE(capif::shared_with(a, b));
    share(R"({"isShareable": false, "capifProvDoms": ["dom-b"]})");
    EXPECT_FALSE(capif::shared_with(a, b));
    share(R"({"isShareable": true, "capifProvDoms": ["dom-c"]})");
    EXPECT_FALSE(capif::shared_with(a, b));
    share(R"({"isShareable": true, "capifProvDoms": ["dom-c", "dom-b"]})");
    EXPECT_TRUE(capif::shared_with(a, b));
    // Not back to one that it came from.
    a.pubApiPath = json::parse(R"({"ccfIds": ["ccf-b"]})").get<sbi_gen::PublishedApiPath>();
    EXPECT_FALSE(capif::shared_with(a, b));
    a.pubApiPath = std::nullopt;

    const auto told = capif::shared_form(a, b, "ccf-a");
    EXPECT_FALSE(told.contains("apiId"));
    EXPECT_EQ(told.dump().find("dom-c"), std::string::npos)
        << "whom else it is shared with is nobody's business: " << told.dump();
}

TEST(CapifInterconnection, RefusesPeersThatCannotBeToldApart) {
    const auto one = json::parse(R"({"ccf_id": "ccf-b", "base_url": "https://b",
        "certificate_cn": "b", "provider_domain": "dom-b", "same_provider": true})");
    auto two = one;
    EXPECT_TRUE(capif::parse_peers(json::array({one})));
    EXPECT_FALSE(capif::parse_peers(json::array({one, two})));
    two["ccf_id"] = "ccf-c";
    EXPECT_FALSE(capif::parse_peers(json::array({one, two}))) << "the same certificate";
    two["certificate_cn"] = "c";
    EXPECT_TRUE(capif::parse_peers(json::array({one, two})));
    two["base_url"] = "http://c";
    EXPECT_FALSE(capif::parse_peers(json::array({one, two})));
    two.erase("base_url");
    EXPECT_FALSE(capif::parse_peers(json::array({one, two})));
}

} // namespace
