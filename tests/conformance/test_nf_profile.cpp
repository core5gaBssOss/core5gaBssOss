// ADR-1055: the name goes before the address (TS 29.510 6.1.6.2.2 NOTE 1), and what operators set
// of ManagedNFProfile (TS 28.541) is registered as NFProfile (TS 29.510) names it.
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"

#include <stdexcept>

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace sbi_core::nrf;

const json kPoints = json::array({{{"ipv4Address", "10.0.0.7"}, {"port", 7778}}});

TEST(NfApiRoot, ANameGoesBeforeTheAddressAndKeepsThePort) {
    const json service{{"scheme", "https"}, {"ipEndPoints", kPoints}, {"apiPrefix", "/x"}};
    EXPECT_EQ(service_api_root({{"fqdn", "amf.example.org"}}, service),
              "https://amf.example.org:7778/x");
    auto named = service;
    named["fqdn"] = "comm.example.org";
    EXPECT_EQ(service_api_root({{"fqdn", "amf.example.org"}}, named),
              "https://comm.example.org:7778/x");
}

TEST(NfApiRoot, WithoutANameItIsTheAddress) {
    const json addresses{{"ipv4Addresses", {"10.0.0.9"}}};
    EXPECT_EQ(service_api_root(addresses, {{"scheme", "https"}, {"ipEndPoints", kPoints}}),
              "https://10.0.0.7:7778");
    EXPECT_EQ(service_api_root(addresses, {{"scheme", "https"}}), "https://10.0.0.9:443");
    EXPECT_EQ(service_api_root(addresses, {{"scheme", "http"}}), "http://10.0.0.9:80");
    EXPECT_EQ(service_api_root(json::object(), {{"scheme", "https"}}), std::nullopt);
}

TEST(NfApiRoot, ThePcfOfABinding) {
    EXPECT_EQ(pcf_api_root({{"pcfFqdn", "pcf.example.org"}, {"pcfIpEndPoints", kPoints}}),
              "https://pcf.example.org:7778");
    EXPECT_EQ(pcf_api_root({{"pcfFqdn", "pcf.example.org"}}), "https://pcf.example.org:443");
    EXPECT_EQ(pcf_api_root({{"pcfIpEndPoints", {{{"ipv6Address", "2001:db8::1"}, {"port", 1}}}}}),
              "https://[2001:db8::1]:1");
    EXPECT_EQ(pcf_api_root(json::object()), std::nullopt);
}

class NfProfile : public ::testing::Test {
protected:
    void TearDown() override {
        use_profile_settings(json::object());
        use_fqdn("");
    }
};

TEST_F(NfProfile, WhatIsSetIsRegisteredUnderTheNamesOfTheNrf) {
    use_fqdn("smf.example.org");
    use_profile_settings({{"nfInstanceName", "Dubai 1"},
                          {"allowedNfTypes", {"AMF", "SMF"}},
                          {"allowedNfDomains", {".*example.org"}},
                          {"allowedPLMNs", {{{"mcc", "999"}, {"mnc", "70"}}}},
                          {"allowedNSSAIs", {{{"sst", 1}, {"sd", "000001"}}}},
                          {"nfSetIdList", json::array()},
                          {"servingScope", {"north"}}});
    const json expected{{"nfType", "SMF"},
                        {"fqdn", "smf.example.org"},
                        {"nfInstanceName", "Dubai 1"},
                        {"allowedNfTypes", {"AMF", "SMF"}},
                        {"allowedNfDomains", {".*example.org"}},
                        {"allowedPlmns", {{{"mcc", "999"}, {"mnc", "70"}}}},
                        {"allowedNssais", {{{"sst", 1}, {"sd", "000001"}}}},
                        {"servingScope", {"north"}}};
    EXPECT_EQ(registered_profile({{"nfType", "SMF"}}), expected);
}

TEST_F(NfProfile, NothingSetSaysNothing) {
    use_profile_settings({{"nfInstanceName", ""}, {"allowedNfTypes", json::array()}});
    EXPECT_EQ(registered_profile({{"fqdn", "own.example.org"}}),
              (json{{"fqdn", "own.example.org"}}));
}

TEST_F(NfProfile, AWrongValueIsRefusedAndChangesNothing) {
    use_profile_settings({{"servingScope", {"north"}}});
    for (const auto& wrong : {json::array(),
                              json{{"allowedNfTypes", "AMF"}},
                              json{{"allowedNfTypes", {1}}},
                              json{{"allowedNfDomains", {"("}}},
                              json{{"allowedPLMNs", {{{"mcc", "99"}, {"mnc", "70"}}}}},
                              json{{"allowedNSSAIs", {{{"sst", 256}}}}},
                              json{{"capacity", 5}}}) {
        EXPECT_THROW(use_profile_settings(wrong), std::runtime_error) << wrong;
    }
    EXPECT_THROW(use_fqdn("amf"), std::runtime_error); // one label is no Fqdn of TS 29.571
    EXPECT_EQ(registered_profile(json::object()), (json{{"servingScope", {"north"}}}));
}

} // namespace
