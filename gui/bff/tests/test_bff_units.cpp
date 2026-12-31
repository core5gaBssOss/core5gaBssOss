// Unit tests for oam-gui-bff's pure helpers (no DB, no network).

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

#include "bff.hpp"
#include "config_mgmt.hpp"
#include "redact.hpp"
#include "util.hpp"

#include <gtest/gtest.h>

#ifndef NF_CONFIG_SCHEMA_DIR
#error "NF_CONFIG_SCHEMA_DIR must be defined by CMake"
#endif

namespace {

using nlohmann::json;
using namespace oam_gui_bff;

const std::vector<FieldRule> kOrderRules = {
    {"sim.k", "SECRET_WRITE_ONLY", ""},
    {"sim.opc", "SECRET_WRITE_ONLY", ""},
    {"supi", "PII", "pii:unmask"},
    {"individual.email", "PII", "pii:unmask"},
};

TEST(Redact, StripSecretsRemovesKeysAndKeepsEverythingElse) {
    const json in = {{"supi", "imsi-999700000000001"},
                     {"sim",
                      {{"k", "0123456789ABCDEF0123456789ABCDEF"},
                       {"opc", "FEDCBA9876543210FEDCBA9876543210"},
                       {"sqn", "000000000001"}}}};
    const auto out = strip_secrets(in, kOrderRules);
    EXPECT_EQ(out["sim"]["k"], "[secret: not retained]");
    EXPECT_EQ(out["sim"]["opc"], "[secret: not retained]");
    EXPECT_EQ(out["sim"]["sqn"], "000000000001");
    EXPECT_EQ(out["supi"], "imsi-999700000000001"); // PII is kept for the audit trail
    EXPECT_EQ(out.dump().find("0123456789ABCDEF"), std::string::npos);
}

TEST(Redact, MaskPiiMasksFieldsAndScrubsEmbeddedIdentifiersAndSecrets) {
    const json resp = {{"supi", "imsi-999700000000001"},
                       {"accountId", "acc-999700000000001"},
                       {"individual", {{"email", "a@example.org"}}},
                       {"echo", "k=0123456789abcdef0123456789abcdef"}};
    const auto secrets =
        secret_values(json{{"sim", {{"k", "0123456789ABCDEF0123456789ABCDEF"}}}}, kOrderRules);
    const auto out =
        mask_pii(resp, kOrderRules, {"imsi-999700000000001", "999700000000001"}, secrets);
    EXPECT_EQ(out["supi"], "****************0001");
    EXPECT_EQ(out["accountId"], "acc-***********0001");
    EXPECT_EQ(out["individual"]["email"], "*********.org");
    EXPECT_EQ(out["echo"], "k=[secret: not retained]") << "lower-case echo of an upper-case key";
}

TEST(Util, PkceMatchesRfc7636AppendixB) {
    EXPECT_EQ(pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
              "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
}

TEST(Util, RandomTokensAreUrlSafeAndDistinct) {
    const auto a = random_token(32), b = random_token(32);
    EXPECT_NE(a, b);
    EXPECT_EQ(a.size(), 43u);
    EXPECT_TRUE(is_safe_id(a));
}

TEST(Util, CookieIsFoundAcrossSplitHeaders) {
    sbi_core::http2::Request req;
    req.headers.emplace("cookie", "a=1; b=2");
    req.headers.emplace("cookie", "__Host-oam_session=tok; c=3");
    EXPECT_EQ(cookie(req, "__Host-oam_session").value_or(""), "tok");
    EXPECT_EQ(cookie(req, "b").value_or(""), "2");
    EXPECT_FALSE(cookie(req, "missing").has_value());
}

TEST(Util, UrlDecodeRoundTripsNonLatinReasons) {
    const std::string reason = "Tarif \xC3\xA9t\xC3\xA9 -- ticket #42";
    EXPECT_EQ(url_decode(url_encode(reason)), reason);
    EXPECT_EQ(url_decode("100%"), "100%");
    EXPECT_EQ(url_decode("%zz"), "%zz");
}

TEST(Util, SafeIds) {
    EXPECT_TRUE(is_safe_id("ord-shop-a.999700000000001"));
    for (const std::string bad : {"", ".", "..", "a/b", "a%2Fb", "a?b", "a b", "a:b"}) {
        EXPECT_FALSE(is_safe_id(bad)) << bad;
    }
}

json load(const std::string& nf) {
    std::ifstream in(std::string(NF_CONFIG_SCHEMA_DIR) + "/" + nf + ".schema.json");
    return json::parse(in);
}

namespace {

// The shipped file of a component: these tests have no node-config service.
std::optional<nlohmann::json> file_of(const NfConfigManager& mgr, const std::string& nf) {
    auto now = mgr.current(nf);
    return now ? std::optional{std::move(now->content)} : std::nullopt;
}

} // namespace

TEST(NfConfig, ValidatorAcceptsTheRealFileAndRejectsDrift) {
    const auto schema = load("product-catalog");
    const json good = {{"port", 7785},
                       {"db_pool_size", 16},
                       {"advertised_ipv4", "127.0.0.1"},
                       {"sbi_bind_address", "0.0.0.0"},
                       {"metrics_bind_address", "0.0.0.0:9473"},
                       {"database_url", "postgresql://postgres@127.0.0.1:5434/charging"}};
    EXPECT_TRUE(NfConfigManager::validate(schema, good).empty());

    json invented = good;
    invented["max_connections"] = 5;
    const auto e1 = NfConfigManager::validate(schema, invented);
    ASSERT_EQ(e1.size(), 1u);
    EXPECT_NE(e1[0].find("max_connections: not a key"), std::string::npos);

    json wrong_type = good;
    wrong_type["port"] = "7785";
    EXPECT_EQ(NfConfigManager::validate(schema, wrong_type).size(), 1u);

    json missing = good;
    missing.erase("database_url");
    const auto e3 = NfConfigManager::validate(schema, missing);
    ASSERT_EQ(e3.size(), 1u);
    EXPECT_EQ(e3[0], "database_url: required");
    // Error text names the path and the rule, never the value (it may be a credential).
    EXPECT_EQ(e1[0].find("postgres"), std::string::npos);
}

// N28: what an operator configures in the CHF (spending -> status) and in the PCF (status -> speed)
// is checked against the schemas the console uses, rules between entries included, so an approved
// change cannot stop the CHF from starting (chf::parse_policy_counters has the same rules).
TEST(NfConfig, N28ThrottlingLevelsAreCheckedOnBothNodes) {
    const std::string schemas = NF_CONFIG_SCHEMA_DIR;
    const NfConfigManager mgr(schemas + "/../../../../../config", schemas, {"chf", "pcf"});
    const auto chf_schema = mgr.schema("chf");
    const auto pcf_schema = mgr.schema("pcf");
    auto chf = file_of(mgr, "chf");
    auto pcf = file_of(mgr, "pcf");
    ASSERT_TRUE(chf_schema && pcf_schema && chf && pcf);
    EXPECT_TRUE(NfConfigManager::validate(*chf_schema, *chf).empty());
    EXPECT_TRUE(NfConfigManager::validate(*pcf_schema, *pcf).empty());

    const auto level = [](double spend, const char* status) {
        return nlohmann::json{{"spend", spend}, {"status", status}};
    };
    const auto with_limits = [&](nlohmann::json limits, const char* period = "month") {
        auto doc = *chf;
        doc["policy_counters"] = nlohmann::json::array({{{"policyCounterId", "speed"},
                                                         {"baseStatus", "full"},
                                                         {"period", period},
                                                         {"limits", std::move(limits)}}});
        return doc;
    };
    const auto good =
        with_limits({level(10, "speed-100"), level(20, "speed-10"), level(30, "speed-1")});
    EXPECT_TRUE(NfConfigManager::validate(*chf_schema, good).empty());
    EXPECT_EQ(NfConfigManager::validate(
                  *chf_schema, with_limits({level(20, "speed-10"), level(10, "speed-100")}))
                  .size(),
              1u);
    EXPECT_EQ(NfConfigManager::validate(*chf_schema, with_limits({level(0, "speed-10")})).size(),
              1u);
    EXPECT_EQ(NfConfigManager::validate(*chf_schema, with_limits(nlohmann::json::array())).size(),
              1u);
    EXPECT_EQ(
        NfConfigManager::validate(*chf_schema, with_limits({level(1, "speed-1")}, "week")).size(),
        1u);
    auto twice = good;
    twice["policy_counters"].push_back(twice["policy_counters"][0]);
    EXPECT_EQ(NfConfigManager::validate(*chf_schema, twice).size(), 1u);

    const auto with_speed = [&](const char* speed) {
        auto doc = *pcf;
        nlohmann::json rule{{"sessRuleId", "any-rule-id"},
                            {"authSessAmbr", {{"uplink", speed}, {"downlink", speed}}}};
        doc["policy_counter_actions"] = nlohmann::json::array(
            {{{"policyCounterId", "speed"},
              {"currentStatus", "speed-10"},
              {"smPolicyDecision", {{"sessRules", {{"any-rule-id", std::move(rule)}}}}}}});
        return doc;
    };
    EXPECT_TRUE(NfConfigManager::validate(*pcf_schema, with_speed("10 Mbps")).empty());
    // A speed inside a map entry is checked too: both directions are wrong here.
    EXPECT_EQ(NfConfigManager::validate(*pcf_schema, with_speed("10 MB")).size(), 2u);
}

// Every component, and the console can change them all (ADR-1022): its real file fits its schema,
// so an operator's first change is not refused for something else in the file.
TEST(NfConfig, EveryEditableComponentsFileFitsItsSchema) {
    const std::string schemas = NF_CONFIG_SCHEMA_DIR;
    const NfConfigManager mgr(schemas + "/../../../../../config", schemas, {});
    const auto components = mgr.components();
    EXPECT_GE(components.size(), 65u);
    for (const auto& nf : components) {
        const auto schema = mgr.schema(nf);
        const auto file = file_of(mgr, nf);
        ASSERT_TRUE(schema && file) << nf;
        const auto errs = NfConfigManager::validate(*schema, *file);
        EXPECT_TRUE(errs.empty()) << nf << ": " << (errs.empty() ? "" : errs.front());
    }
}

TEST(NfConfig, KeysInsideListsAreMaskedAndLiSettingsAreLocked) {
    const std::string schemas = NF_CONFIG_SCHEMA_DIR;
    const NfConfigManager mgr(schemas + "/../../../../../config", schemas, {});
    // The SIM keys of the HSS's subscriber list.
    const auto hss_schema = mgr.schema("hss");
    const auto hss = file_of(mgr, "hss");
    ASSERT_TRUE(hss_schema && hss);
    ASSERT_FALSE(hss->at("subscribers").empty());
    const auto masked = NfConfigManager::mask(*hss_schema, *hss);
    for (const auto& subscriber : masked.at("subscribers")) {
        EXPECT_EQ(subscriber.at("k").get<std::string>(), oam_gui_bff::kCredentialMask);
        EXPECT_EQ(subscriber.at("op").get<std::string>(), oam_gui_bff::kCredentialMask);
    }
    const auto smf_schema = mgr.schema("smf");
    const auto smf = file_of(mgr, "smf");
    ASSERT_TRUE(smf_schema && smf);
    auto changed = *smf;
    changed["no_quota_retry_seconds"] = 7;
    EXPECT_TRUE(NfConfigManager::locked_changes(*smf_schema, changed, *smf).empty());
    changed["li_poi"]["enabled"] = !changed["li_poi"].value("enabled", false);
    EXPECT_EQ(NfConfigManager::locked_changes(*smf_schema, changed, *smf).size(), 1u);
    changed.erase("li_poi"); // leaving it out is a change too
    EXPECT_EQ(NfConfigManager::locked_changes(*smf_schema, changed, *smf).size(), 1u);
}

// ADR-0854: a masked key in a list belongs to the entry with the same identity, wherever it moved.
TEST(NfConfig, AMaskedSimKeyIsKeptForItsOwnSubscriberOnly) {
    const auto schema = load("hss");
    const std::string k1(32, '1');
    const std::string k2(32, '2');
    const auto subscriber = [](const char* imsi, const std::string& k) {
        return json{{"imsi", imsi}, {"k", k}, {"op", k}, {"amf", "b9b9"}, {"sqn", "000000000000"}};
    };
    const json current = {
        {"subscribers",
         json::array({subscriber("999700000000101", k1), subscriber("999700000000102", k2)})}};
    auto proposed = NfConfigManager::mask(schema, current);
    std::swap(proposed["subscribers"][0], proposed["subscribers"][1]);
    proposed["subscribers"].push_back(subscriber("999700000000103", kCredentialMask));
    const auto merged = NfConfigManager::unmask_unchanged(schema, proposed, current);
    EXPECT_EQ(merged["subscribers"][0]["k"], k2);
    EXPECT_EQ(merged["subscribers"][1]["k"], k1);
    // A new subscriber has no stored key: refused, not written as a mask.
    EXPECT_EQ(merged["subscribers"][2]["k"], kCredentialMask);
    const auto masked_errors = [&](const json& doc) {
        const auto errors = NfConfigManager::validate(schema, doc);
        return std::count_if(errors.begin(), errors.end(), [](const std::string& e) {
            return e.find("masked value") != std::string::npos;
        });
    };
    EXPECT_EQ(masked_errors(merged), 2); // k and op
    auto without = merged;
    without["subscribers"].erase(2);
    EXPECT_EQ(masked_errors(without), 0);
}

TEST(NfConfig, CredentialsAreMaskedAndMaskMeansUnchanged) {
    const auto schema = load("product-catalog");
    const json current = {{"port", 7785}, {"database_url", "postgresql://u:pw@h/db"}};
    const auto shown = NfConfigManager::mask(schema, current);
    EXPECT_EQ(shown["database_url"], kCredentialMask);
    EXPECT_EQ(shown["port"], 7785);

    json proposed = shown;
    proposed["port"] = 7786;
    const auto merged = NfConfigManager::unmask_unchanged(schema, proposed, current);
    EXPECT_EQ(merged["database_url"], "postgresql://u:pw@h/db");
    EXPECT_EQ(merged["port"], 7786);

    proposed["database_url"] = "postgresql://u:new@h/db"; // replaced as a whole
    EXPECT_EQ(NfConfigManager::unmask_unchanged(schema, proposed, current)["database_url"],
              "postgresql://u:new@h/db");
}

} // namespace
