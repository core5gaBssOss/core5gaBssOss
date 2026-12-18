// ADR-0797: AIOTF discovery by aiot-area-ids (TS 29.510 V19.8.0 table 6.2.3.2.3.1-1, Query-AIoT;
// TS 23.369 V19.5.0 5.3.1). Shapes from TS29510_Nnrf_NFManagement.yaml (NFProfile.aiotfInfoList,
// AiotfInfo.aiotAreaIDList) and TS29571_CommonData.yaml (AiotAreaId: plmnId, nid, aiotAreaCode).
#include <nlohmann/json.hpp>

#include "aiot_discovery.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

json area(const std::string& code, const std::string& mnc = "70") {
    return json{{"plmnId", {{"mcc", "999"}, {"mnc", mnc}}}, {"aiotAreaCode", code}};
}

json aiotf_profile(const json& areas) {
    return json{{"nfInstanceId", "a1b2c3d4-0000-4000-8000-000000000001"},
                {"nfType", "AIOTF"},
                {"nfStatus", "REGISTERED"},
                {"aiotfInfoList", {{"1", {{"aiotAreaIDList", areas}}}}}};
}

} // namespace

TEST(NrfAiotDiscovery, ParsesAJsonArrayOfAiotAreaId) {
    std::string why;
    auto v = nrf::parse_aiot_area_ids(json::array({area("00A1B2")}).dump(), why);
    ASSERT_TRUE(v.has_value()) << why;
    EXPECT_EQ(v->size(), 1U);
}

TEST(NrfAiotDiscovery, RejectsFormStyleAndMalformedValues) {
    std::string why;
    // The YAML's style: form rendering has no defined object encoding; it is not JSON.
    EXPECT_FALSE(nrf::parse_aiot_area_ids("plmnId,aiotAreaCode", why).has_value());
    EXPECT_FALSE(nrf::parse_aiot_area_ids("[]", why).has_value());                  // minItems: 1
    EXPECT_FALSE(nrf::parse_aiot_area_ids(area("00A1B2").dump(), why).has_value()); // not array
    json no_plmn = json::array({{{"aiotAreaCode", "00A1B2"}}}); // plmnId required
    EXPECT_FALSE(nrf::parse_aiot_area_ids(no_plmn.dump(), why).has_value());
    EXPECT_FALSE(nrf::parse_aiot_area_ids(json::array({area("00A1")}).dump(), why).has_value());
    EXPECT_FALSE(nrf::parse_aiot_area_ids(json::array({area("00A1BZ")}).dump(), why).has_value());
}

TEST(NrfAiotDiscovery, MatchesOnlyWhenAllRequestedAreasAreServed) {
    const auto profile = aiotf_profile(json::array({area("00A1B2"), area("00A1B3")}));
    EXPECT_TRUE(nrf::profile_serves_aiot_areas(profile, json::array({area("00a1b2")})));
    EXPECT_TRUE(
        nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B2"), area("00A1B3")})));
    EXPECT_FALSE(
        nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B2"), area("00A1B4")})));
    EXPECT_FALSE(nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B2", "71")})));
}

TEST(NrfAiotDiscovery, UnionsAreasAcrossAiotfInfoListEntriesAndComparesNid) {
    json profile = aiotf_profile(json::array({area("00A1B2")}));
    json with_nid = area("00A1B3");
    with_nid["nid"] = "000007ed9d5";
    profile["aiotfInfoList"]["2"] = {{"aiotAreaIDList", json::array({with_nid})}};
    json wanted_nid = area("00A1B3");
    wanted_nid["nid"] = "000007ED9D5";
    EXPECT_TRUE(nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B2"), wanted_nid})));
    EXPECT_FALSE(nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B3")})));
}

TEST(NrfAiotDiscovery, AProfileWithoutAiotfInfoListMatchesNothing) {
    json profile{{"nfInstanceId", "a1b2c3d4-0000-4000-8000-000000000002"}, {"nfType", "AIOTF"}};
    EXPECT_FALSE(nrf::profile_serves_aiot_areas(profile, json::array({area("00A1B2")})));
}
