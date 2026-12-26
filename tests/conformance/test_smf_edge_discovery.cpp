// ADR-0913: the SMF's part of finding an edge application server (TS 23.548 6.2.3.2.2), with the
// rules of the EASDF that take what it sends.

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "edge_discovery.hpp"
#include "epco.hpp"
#include "resolver.hpp"

#include <gtest/gtest.h>

namespace {

using easdf::Bytes;
using nlohmann::json;

json settings() {
    return json::parse(R"({
        "dns": {"internet": ["192.0.2.53"]},
        "edge_discovery": {
            "easdf_base_url": "https://easdf:7841", "dnns": ["internet"],
            "sites": [
                {"dnai": "city/1", "domains": ["video.example"], "servers": ["198.51.100.0/25"],
                 "client_subnet": "198.51.100.0/24", "rating_group": 20},
                {"dnai": "city-2", "domains": [".games.example"], "servers": ["203.0.113.7"],
                 "dns_servers": ["203.0.113.53"], "rating_group": 21, "five_qi": 80}]}})");
}

TEST(SmfEdgeDiscovery, TheEasdfTakesTheRulesAndHoldsTheAnswerUntilTheWayIsReady) {
    const auto edge = smf::edge::parse_settings(settings());
    ASSERT_TRUE(edge.used_for("internet"));
    EXPECT_FALSE(edge.used_for("ims"));

    std::vector<std::vector<Bytes>> asked;
    std::vector<Bytes> queries;
    std::vector<easdf::Resolver::Answered> answers;
    std::vector<json> reports;
    std::vector<Bytes> got;
    easdf::Resolver resolver({.ask =
                                  [&](const auto& servers, const Bytes& query, auto answered) {
                                      asked.push_back(servers);
                                      queries.push_back(query);
                                      answers.push_back(std::move(answered));
                                  },
                              .report =
                                  [&](const std::string&, const std::string& uri, const auto& n) {
                                      EXPECT_EQ(uri, "https://smf/n");
                                      reports.push_back(json(n));
                                  }},
                             {});
    const auto data = smf::edge::dns_context(
        "10.45.0.7", "internet", {{"sst", 1}}, "https://smf/n", {&edge.sites[0], &edge.sites[1]});
    const auto id = resolver.create(data);
    ASSERT_TRUE(id.has_value()) << id.error().detail;

    const auto ask = [&](std::string name) {
        Bytes query{0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        for (std::size_t at = 0; at < name.size();) {
            const auto dot = std::min(name.find('.', at), name.size());
            query.push_back(static_cast<std::uint8_t>(dot - at));
            for (; at < dot; ++at) {
                query.push_back(static_cast<std::uint8_t>(name[at]));
            }
            ++at;
        }
        query.insert(query.end(), {0, 0, 1, 0, 1});
        resolver.query({10, 45, 0, 7}, query, [&](const Bytes& out) { got.push_back(out); });
    };
    ask("cdn.video.example"); // option A
    ASSERT_EQ(queries.size(), 1U);
    EXPECT_TRUE(asked[0].empty());
    EXPECT_EQ(easdf::parse(queries[0])->subnet->address, (Bytes{198, 51, 100, 0}));
    ask("games.example"); // option B
    EXPECT_EQ(asked[1], (std::vector<Bytes>{{203, 0, 113, 53}}));
    ask("othervideo.example");
    EXPECT_FALSE(easdf::parse(queries[2])->subnet.has_value());

    answers[2](easdf::answer(queries[2], {{8, 8, 8, 8}}, 60), {});
    EXPECT_EQ(got.size(), 1U);
    EXPECT_TRUE(reports.empty()) << "not at a site";
    answers[0](easdf::answer(queries[0], {{198, 51, 100, 9}}, 60), {});
    EXPECT_EQ(got.size(), 1U) << "it waits";
    ASSERT_EQ(reports.size(), 1U);
    const auto sites = smf::edge::sites_in(edge, reports[0]);
    ASSERT_EQ(sites.size(), 1U);
    EXPECT_EQ(sites[0]->dnai, "city/1");

    const auto changed = resolver.get(*id)->patch(smf::edge::let_through(*sites[0]));
    ASSERT_FALSE(resolver.replace(*id, changed).has_value());
    EXPECT_EQ(got.size(), 2U);
    ask("video.example");
    answers.back()(easdf::answer(queries.back(), {{198, 51, 100, 10}}, 60), {});
    EXPECT_EQ(got.size(), 3U) << "from now on without waiting";
    EXPECT_EQ(reports.size(), 1U);
}

TEST(SmfEdgeDiscovery, TheTrafficOfASiteHasItsRouteAndItsRatingGroup) {
    const auto edge = smf::edge::parse_settings(settings());
    const auto policy = smf::edge::policy_for(edge.sites[1], true);
    EXPECT_NO_THROW(static_cast<void>(policy.get<sbi_gen::SmPolicyDecision>()));
    const auto id = smf::edge::rule_id(edge.sites[1]);
    EXPECT_EQ(policy["pccRules"][id]["flowInfos"][0]["flowDescription"],
              "permit out ip from 203.0.113.7/32 to assigned");
    // The default rule of the session has 100; with the same value the UPF would never take this
    // one.
    EXPECT_LT(policy["pccRules"][id]["precedence"], 100);
    EXPECT_EQ(policy["chgDecs"][id]["ratingGroup"], 21);
    EXPECT_EQ(policy["chgDecs"][id]["online"], true);
    // With charging switched off nobody would ever grant the flow anything.
    EXPECT_EQ(smf::edge::policy_for(edge.sites[1], false)["chgDecs"][id]["online"], false);
    EXPECT_EQ(policy["traffContDecs"][id]["routeToLocs"][0]["dnai"], "city-2");
    EXPECT_EQ(policy["qosDecs"][id]["5qi"], 80);
}

TEST(SmfEdgeDiscovery, SettingsThatCannotBeUsedAreRefused) {
    const auto refused = [](const char* path, const json& value) {
        auto changed = settings();
        changed[json::json_pointer(path)] = value;
        EXPECT_THROW(static_cast<void>(smf::edge::parse_settings(changed)), std::invalid_argument)
            << path << " " << value;
    };
    refused("/edge_discovery/sites/0/rating_group", 0);  // it would be free of charge
    refused("/edge_discovery/sites/0/rating_group", 1);  // the session's
    refused("/edge_discovery/sites/0/rating_group", 21); // the other site's
    refused("/edge_discovery/sites/0/servers/0", "198.51.100.0/33");
    refused("/edge_discovery/sites/0/servers", json::array());
    refused("/edge_discovery/sites/0/domains", json::array({"."}));
    refused("/edge_discovery/sites/0/client_subnet", "x/24");
    refused("/edge_discovery/sites/1/dns_servers/0", "dns.example");
    refused("/edge_discovery/sites/1/dnai", "city/1");
    refused("/edge_discovery/sites/1/five_qi", 0);
    refused("/dns/internet/0", "one");
    EXPECT_FALSE(smf::edge::parse_settings(json::object()).used_for("internet"));
}

// TS 24.008 10.5.6.3.
TEST(SmfEdgeDiscovery, ThePhoneGetsTheDnsServerItAskedFor) {
    const std::vector<std::uint8_t> asks{
        0x2E, 1, 1, 0xC1, 0xFF, 0xFF, 0x7B, 0, 7, 0x80, 0, 0x0C, 0, 0, 0x0D, 0};
    EXPECT_TRUE(smf::epco::requests_dns_ipv4(asks));
    EXPECT_TRUE(smf::epco::requests_pcscf_ipv4(asks));
    const std::vector<std::uint8_t> other{
        0x2E, 1, 1, 0xC1, 0xFF, 0xFF, 0x7B, 0, 4, 0x80, 0, 0x0C, 0};
    EXPECT_FALSE(smf::epco::requests_dns_ipv4(other));
    std::vector<std::uint8_t> accept;
    smf::epco::append_servers(accept, {{10, 0, 0, 1}}, {{10, 0, 0, 2}});
    EXPECT_EQ(accept,
              (std::vector<std::uint8_t>{
                  0x7B, 0, 15, 0x80, 0, 0x0C, 4, 10, 0, 0, 1, 0, 0x0D, 4, 10, 0, 0, 2}));
    accept.clear();
    smf::epco::append_servers(accept, {}, {});
    EXPECT_TRUE(accept.empty());
}

} // namespace
