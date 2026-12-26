// ADR-0915: what the NRF of another network sees, and the settings for it. The messages between two
// NRFs are in tests/integration/test_nrf_other_networks.cpp.

#include <stdexcept>

#include "../../nfs/nrf/src/other_networks.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json plmn(const char* mnc) {
    return {{"mcc", "999"}, {"mnc", mnc}};
}

TEST(NrfOtherNetworksRules, ANetworkIdIsReadAsTheSpecificationWritesIt) {
    EXPECT_EQ(sbi_core::roaming::plmn_of_network_id("999-70"), plmn("70"));
    EXPECT_EQ(sbi_core::roaming::plmn_of_network_id("999-070"), plmn("070"));
    EXPECT_EQ(sbi_core::roaming::plmn_of_network_id("999-70; src: SEPP-sepp.example"), plmn("70"));
    for (const auto* wrong : {"", "99970", "999-7", "999-7a", "9x9-70", "999-70-000007ed9d5"}) {
        EXPECT_FALSE(sbi_core::roaming::plmn_of_network_id(wrong).has_value()) << wrong;
    }
    EXPECT_EQ(sbi_core::roaming::network_id(plmn("71")), "999-71");
}

TEST(NrfOtherNetworksRules, OnlyServicesWithAnInterPlmnNameAreShownWhenTheNfHasNone) {
    const json profile{{"nfInstanceId", "a"},
                       {"nfType", "UDM"},
                       {"fqdn", "udm.internal"},
                       {"ipv4Addresses", {"10.0.0.1"}},
                       {"ipv6Addresses", {"fd00::1"}},
                       {"nfServiceList",
                        {{"one",
                          {{"serviceName", "nudm-sdm"},
                           {"fqdn", "sdm.internal"},
                           {"interPlmnFqdn", "sdm.example"},
                           {"ipEndPoints", {{{"ipv4Address", "10.0.0.1"}, {"port", 443}}}}}},
                         {"two", {{"serviceName", "nudm-ee"}, {"fqdn", "ee.internal"}}}}}};
    const auto shown = nrf::profile_for_other_network(profile);
    ASSERT_TRUE(shown.has_value());
    EXPECT_EQ(*shown,
              (json{{"nfInstanceId", "a"},
                    {"nfType", "UDM"},
                    {"nfServiceList",
                     {{"one",
                       {{"serviceName", "nudm-sdm"},
                        {"fqdn", "sdm.example"},
                        {"ipEndPoints", {{{"port", 443}}}}}}}}}));
    auto hidden = profile;
    hidden["nfServiceList"].erase("one");
    EXPECT_FALSE(nrf::profile_for_other_network(hidden).has_value());
}

TEST(NrfOtherNetworksRules, SettingsThatCannotWorkAreRefused) {
    const auto with = [](json partners, json home = json::array({plmn("70")})) {
        return json{{"home_plmns", std::move(home)}, {"partner_networks", std::move(partners)}};
    };
    const json good{{"plmn", plmn("71")}, {"nrf_api_root", "https://nrf.example"}};
    EXPECT_NE(sbi_core::roaming::parse_settings(with(json::array({good})), "nrf_api_root")
                  .partner(plmn("71")),
              nullptr);
    for (const auto& bad :
         {with(json::array(), json::array()),
          with(json::array({good, good})),
          with(json::array({{{"plmn", plmn("70")}, {"nrf_api_root", "https://nrf.example"}}})),
          with(json::array({{{"plmn", plmn("71")}, {"nrf_api_root", "http://nrf.example"}}})),
          with(json::array({{{"plmn", plmn("7")}, {"nrf_api_root", "https://nrf.example"}}}))}) {
        EXPECT_THROW(sbi_core::roaming::parse_settings(bad, "nrf_api_root"), std::invalid_argument)
            << bad;
    }
}

} // namespace
