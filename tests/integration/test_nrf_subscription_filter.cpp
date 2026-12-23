// ADR-0868: which subscriber gets which NFStatusNotify (TS 29.510 5.2.2.6.2, 6.1.6.2.16,
// 6.1.6.2.17, 6.1.6.2.35, 6.1.6.2.43). Pure logic, no ports.

#include "registry.hpp"
#include "subscription_filter.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
using nrf::condition_matches;

namespace {

const std::string kUri = "https://nrf.example/nnrf-nfm/v1/nf-instances/1";

json smf(json more = json::object()) {
    json profile{{"nfInstanceId", "4947a69a-f61b-4bc1-b9da-47c9c5d14b64"},
                 {"nfType", "SMF"},
                 {"nfStatus", "REGISTERED"},
                 {"load", 10},
                 {"sNssais", {{{"sst", 1}, {"sd", "000001"}}}},
                 {"nfServices", {{{"serviceName", "nsmf-pdusession"}, {"load", 5}}}}};
    profile.update(more);
    return profile;
}

std::optional<json> notify(const json& subscription,
                           const std::optional<json>& before,
                           const std::optional<json>& after) {
    return nrf::notification_for(subscription, kUri, before, after);
}

std::optional<json> some(json value) {
    return std::make_optional<json>(std::move(value));
}

} // namespace

TEST(NrfSubscriptionFilter, OnlyTheSetOfTheConditionIsNotified) {
    const json for_smf{{"subscrCond", {{"nfType", "SMF"}}}};
    const json for_upf{{"subscrCond", {{"nfType", "UPF"}}}};
    const auto body = notify(for_smf, std::nullopt, some(smf()));
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ((*body)["event"], "NF_REGISTERED");
    EXPECT_EQ((*body)["nfInstanceUri"], kUri);
    EXPECT_EQ((*body)["nfProfile"]["nfType"], "SMF");
    EXPECT_FALSE(notify(for_upf, std::nullopt, some(smf())));
    EXPECT_FALSE(notify(for_upf, some(smf()), std::nullopt));
    const auto gone = notify(for_smf, some(smf()), std::nullopt);
    ASSERT_TRUE(gone.has_value());
    EXPECT_EQ((*gone)["event"], "NF_DEREGISTERED");
    EXPECT_TRUE(notify(json::object(), std::nullopt, some(smf()))) << "no condition: all NFs";
}

TEST(NrfSubscriptionFilter, OnlyTheRequestedEventsAreNotified) {
    const json only_gone{{"reqNotifEvents", {"NF_DEREGISTERED"}}};
    EXPECT_FALSE(notify(only_gone, std::nullopt, some(smf())));
    EXPECT_FALSE(notify(only_gone, some(smf()), some(smf({{"load", 20}}))));
    EXPECT_TRUE(notify(only_gone, some(smf()), std::nullopt));
}

TEST(NrfSubscriptionFilter, AnNfThatStartsOrStopsMatchingIsAddedOrRemoved) {
    const json slice2{{"subscrCond", {{"snssaiList", {{{"sst", 2}}}}}}};
    const auto in_slice2 = smf({{"sNssais", {{{"sst", 2}}}}});
    const auto added = notify(slice2, some(smf()), some(in_slice2));
    ASSERT_TRUE(added.has_value());
    EXPECT_EQ((*added)["event"], "NF_PROFILE_CHANGED");
    EXPECT_EQ((*added)["conditionEvent"], "NF_ADDED");
    EXPECT_TRUE(added->contains("nfProfile"));
    const auto removed = notify(slice2, some(in_slice2), some(smf()));
    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ((*removed)["conditionEvent"], "NF_REMOVED");
}

TEST(NrfSubscriptionFilter, AuthorizationDecidesAndIsNeverShown) {
    const json amf{{"reqNfType", "AMF"}};
    const json pcf{{"reqNfType", "PCF"}};
    const auto only_amf = smf({{"allowedNfTypes", {"AMF"}}});
    const auto body = notify(amf, std::nullopt, some(only_amf));
    ASSERT_TRUE(body.has_value());
    EXPECT_FALSE((*body)["nfProfile"].contains("allowedNfTypes"));
    EXPECT_FALSE(notify(pcf, std::nullopt, some(only_amf)));
    EXPECT_FALSE(notify(json::object(), std::nullopt, some(only_amf)));

    // The PCF loses its access: it is told so, and sees nothing of the new profile.
    const auto closed = smf({{"allowedNfTypes", {"AMF"}}, {"load", 99}});
    const auto lost = notify(pcf, some(smf()), some(closed));
    ASSERT_TRUE(lost.has_value());
    EXPECT_EQ((*lost)["conditionEvent"], "NF_REMOVED");
    EXPECT_EQ((*lost)["nfProfile"]["load"], 10);
    EXPECT_FALSE((*lost)["nfProfile"].contains("allowedNfTypes"));

    // For the AMF nothing changed that it may see.
    EXPECT_FALSE(notify(amf, some(smf()), some(only_amf)));
}

TEST(NrfSubscriptionFilter, NotifConditionChoosesTheChanges) {
    const json not_load{{"notifCondition", {{"unmonitoredAttributes", {"/load"}}}}};
    const json only_status{{"notifCondition", {{"monitoredAttributes", {"/nfStatus"}}}}};
    const auto loaded = some(smf({{"load", 50}}));
    const auto suspended = some(smf({{"load", 50}, {"nfStatus", "SUSPENDED"}}));
    EXPECT_FALSE(notify(not_load, some(smf()), loaded));
    EXPECT_FALSE(notify(only_status, some(smf()), loaded));
    EXPECT_TRUE(notify(not_load, some(smf()), suspended));
    EXPECT_TRUE(notify(only_status, some(smf()), suspended));

    // NOTE 5: an index stands for every element.
    const json second{{"notifCondition", {{"monitoredAttributes", {"/nfServices/1/load"}}}}};
    const auto service_load =
        some(smf({{"nfServices", {{{"serviceName", "nsmf-pdusession"}, {"load", 6}}}}}));
    EXPECT_TRUE(notify(second, some(smf()), service_load));
    EXPECT_FALSE(notify(second, some(smf()), loaded));
}

TEST(NrfSubscriptionFilter, EveryAlternativeOfSubscrCond) {
    const auto id = smf()["nfInstanceId"];
    EXPECT_TRUE(condition_matches({{"nfInstanceId", id}}, smf()));
    EXPECT_FALSE(condition_matches({{"nfInstanceId", "x"}}, smf()));
    EXPECT_TRUE(condition_matches({{"nfInstanceIdList", {"x", id}}}, smf()));
    EXPECT_TRUE(condition_matches({{"serviceName", "nsmf-pdusession"}}, smf()));
    EXPECT_FALSE(condition_matches({{"serviceName", "namf-comm"}}, smf()));
    EXPECT_TRUE(condition_matches({{"conditionType", "SERVICE_NAME_LIST_COND"},
                                   {"serviceNameList", {"namf-comm", "nsmf-pdusession"}}},
                                  smf()));

    const json guami{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", "020040"}};
    const json amf{
        {"nfType", "AMF"},
        {"amfInfo", {{"amfSetId", "001"}, {"amfRegionId", "02"}, {"guamiList", {guami}}}}};
    EXPECT_TRUE(condition_matches({{"amfSetId", "001"}, {"amfRegionId", "02"}}, amf));
    EXPECT_FALSE(condition_matches({{"amfSetId", "001"}, {"amfRegionId", "03"}}, amf));
    EXPECT_TRUE(condition_matches({{"guamiList", {guami}}}, amf));
    EXPECT_FALSE(condition_matches({{"guamiList", {{{"amfId", "ffffff"}}}}}, amf));

    const json udm{
        {"nfType", "UDM"},
        {"udmInfo", {{"groupId", "g1"}}},
        {"nfSetIdList", {"set1"}},
        {"scpDomains", {"d1"}},
        {"nfServices", {{{"serviceName", "nudm-sdm"}, {"nfServiceSetIdList", {"ss1"}}}}}};
    EXPECT_TRUE(condition_matches({{"nfType", "UDM"}, {"nfGroupId", "g1"}}, udm));
    EXPECT_FALSE(condition_matches({{"nfType", "UDM"}, {"nfGroupId", "g2"}}, udm));
    EXPECT_TRUE(condition_matches({{"conditionType", "NF_GROUP_LIST_COND"},
                                   {"nfType", "UDM"},
                                   {"nfGroupIdList", {"g2", "g1"}}},
                                  udm));
    EXPECT_TRUE(condition_matches({{"nfSetId", "set1"}}, udm));
    EXPECT_FALSE(condition_matches({{"nfSetId", "set2"}}, udm));
    EXPECT_TRUE(condition_matches({{"nfServiceSetId", "ss1"}, {"nfSetId", "set1"}}, udm));
    EXPECT_FALSE(condition_matches({{"nfServiceSetId", "ss1"}, {"nfSetId", "set2"}}, udm));
    EXPECT_TRUE(condition_matches({{"scpDomains", {"d1"}}, {"nfTypeList", {"UDM"}}}, udm));
    EXPECT_FALSE(condition_matches({{"scpDomains", {"d1"}}, {"nfTypeList", {"SMF"}}}, udm));

    const json nwdaf{{"nfType", "NWDAF"}, {"nwdafInfo", {{"nwdafEvents", {"UE_MOBILITY"}}}}};
    EXPECT_TRUE(condition_matches(
        {{"conditionType", "NWDAF_COND"}, {"analyticsIds", {"UE_MOBILITY"}}}, nwdaf));
    EXPECT_FALSE(
        condition_matches({{"conditionType", "NWDAF_COND"}, {"analyticsIds", {"NF_LOAD"}}}, nwdaf));
    const json dccf{{"nfType", "DCCF"}, {"dccfInfo", {{"servingNfTypeList", {"SMF"}}}}};
    EXPECT_TRUE(
        condition_matches({{"conditionType", "DCCF_COND"}, {"servingNfTypeList", {"SMF"}}}, dccf));
    EXPECT_FALSE(
        condition_matches({{"conditionType", "DCCF_COND"}, {"servingNfTypeList", {"AMF"}}}, dccf));
    const json nef{{"nfType", "NEF"}, {"nefInfo", {{"afEeData", {{"afEvents", {"UE_COMM"}}}}}}};
    EXPECT_TRUE(condition_matches({{"conditionType", "NEF_COND"}, {"afEvents", {"UE_COMM"}}}, nef));
    EXPECT_FALSE(
        condition_matches({{"conditionType", "NEF_COND"}, {"afEvents", {"SVC_EXPERIENCE"}}}, nef));
}

TEST(NrfSubscriptionFilter, SlicesAndAreas) {
    const auto wants = [](json slice) { return json{{"snssaiList", json::array({slice})}}; };
    const json sst1_sd5{{"sst", 1}, {"sd", "000005"}};
    EXPECT_FALSE(condition_matches(wants({{"sst", 1}}), smf())) << "an absent SD is no wildcard";
    EXPECT_FALSE(condition_matches(wants(sst1_sd5), smf()));
    EXPECT_TRUE(condition_matches(
        wants(sst1_sd5),
        smf({{"sNssais", {{{"sst", 1}, {"sd", "000001"}, {"wildcardSd", true}}}}})));
    EXPECT_TRUE(
        condition_matches(wants(sst1_sd5),
                          smf({{"sNssais",
                                {{{"sst", 1},
                                  {"sd", "000001"},
                                  {"sdRanges", {{{"start", "000001"}, {"end", "00000A"}}}}}}}})));
    auto any = smf();
    any.erase("sNssais");
    EXPECT_TRUE(condition_matches(wants(sst1_sd5), any)) << "no list: any S-NSSAI";
    EXPECT_TRUE(condition_matches(wants(sst1_sd5),
                                  smf({{"perPlmnSnssaiList", {{{"sNssaiList", {sst1_sd5}}}}}})));

    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    const auto tai = [&](const char* tac) { return json{{"plmnId", plmn}, {"tac", tac}}; };
    const auto range = [&](const char* start, const char* end) {
        return json{{"plmnId", plmn}, {"tacRangeList", {{{"start", start}, {"end", end}}}}};
    };
    const json upf{{"nfType", "UPF"},
                   {"upfInfo",
                    {{"smfServingArea", {"east"}},
                     {"taiList", {tai("00000a")}},
                     {"taiRangeList", {range("000100", "0001ff")}}}}};
    const auto in = [](json more) {
        more["conditionType"] = "UPF_COND";
        return more;
    };
    EXPECT_TRUE(condition_matches(in({{"smfServingArea", {"east"}}}), upf));
    EXPECT_FALSE(condition_matches(in({{"smfServingArea", {"west"}}}), upf));
    EXPECT_TRUE(condition_matches(in({{"taiList", {tai("00000A")}}}), upf));
    EXPECT_TRUE(condition_matches(in({{"taiList", {tai("000180")}}}), upf));
    EXPECT_FALSE(condition_matches(in({{"taiList", {tai("000200")}}}), upf));
    EXPECT_TRUE(condition_matches(in({{"taiRangeList", {range("0001f0", "000300")}}}), upf));
    EXPECT_FALSE(condition_matches(in({{"taiRangeList", {range("000200", "000300")}}}), upf));
    EXPECT_TRUE(condition_matches(in({{"taiList", {tai("000200")}}}), {{"nfType", "UPF"}}));
    EXPECT_FALSE(condition_matches(in(json::object()), smf()));
}

TEST(NrfSubscriptionFilter, AFilterThatCannotBeAppliedIsRefused) {
    const auto status = [](json data) {
        const auto problem = nrf::subscription_problem(data);
        return problem ? problem->status : 0;
    };
    EXPECT_EQ(status(json::object()), 0);
    EXPECT_EQ(status({{"subscrCond", {{"nfType", "SMF"}}}}), 0);
    EXPECT_EQ(status({{"subscrCond", json::object()}}), 400);
    EXPECT_EQ(status({{"subscrCond", "SMF"}}), 400);
    EXPECT_EQ(status({{"subscrCond", {{"conditionType", "OTHER"}}}}), 400);
    EXPECT_EQ(status({{"subscrCond", {{"conditionType", "NEF_COND"}, {"pfdData", {{"a", 1}}}}}}),
              501);
    EXPECT_EQ(status({{"notifCondition",
                       {{"monitoredAttributes", {"/a"}}, {"unmonitoredAttributes", {"/b"}}}}}),
              400);
    // A stored profile is as the NF sent it: wrong types match nothing and do not throw.
    EXPECT_FALSE(condition_matches({{"nfType", 7}}, {{"nfType", "SMF"}, {"nfServices", 3}}));
    EXPECT_FALSE(condition_matches({{"serviceName", "x"}}, {{"nfServices", {1, "a"}}}));
}

TEST(NrfSubscriptionFilter, ASubscriptionEndsAtItsValidityTime) {
    nrf::SubscriptionRegistry registry;
    registry.create(
        {{"nfStatusNotificationUri", "https://a/"}, {"validityTime", "2026-01-01T00:00:00Z"}});
    registry.create({{"nfStatusNotificationUri", "https://b/"}}, "https://nrf");
    const auto active = registry.active(1'800'000'000); // 2027-01-15
    ASSERT_EQ(active.size(), 1U);
    EXPECT_EQ(active[0].data["nfStatusNotificationUri"], "https://b/");
    EXPECT_EQ(active[0].api_root, "https://nrf");
    EXPECT_FALSE(registry.set_validity_time("1", "2028-01-01T00:00:00Z")) << "it was removed";
}
