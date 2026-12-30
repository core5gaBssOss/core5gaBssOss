// ADR-0868: which subscriber gets which NFStatusNotify (TS 29.510 5.2.2.6.2, 6.1.6.2.16,
// 6.1.6.2.17, 6.1.6.2.35, 6.1.6.2.43). Pure logic, no ports.

#include "../../nfs/smf/src/nf_profile.hpp"
#include "profile_filter.hpp"
#include "registry.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
using nrf::condition_matches;

namespace {

const std::string kUri = "https://nrf.example/nnrf-nfm/v1/nf-instances/1";

json smf_profile(json more = json::object()) {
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
    const auto body = notify(for_smf, std::nullopt, some(smf_profile()));
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ((*body)["event"], "NF_REGISTERED");
    EXPECT_EQ((*body)["nfInstanceUri"], kUri);
    EXPECT_EQ((*body)["nfProfile"]["nfType"], "SMF");
    EXPECT_FALSE(notify(for_upf, std::nullopt, some(smf_profile())));
    EXPECT_FALSE(notify(for_upf, some(smf_profile()), std::nullopt));
    const auto gone = notify(for_smf, some(smf_profile()), std::nullopt);
    ASSERT_TRUE(gone.has_value());
    EXPECT_EQ((*gone)["event"], "NF_DEREGISTERED");
    EXPECT_TRUE(notify(json::object(), std::nullopt, some(smf_profile())))
        << "no condition: all NFs";
}

TEST(NrfSubscriptionFilter, OnlyTheRequestedEventsAreNotified) {
    const json only_gone{{"reqNotifEvents", {"NF_DEREGISTERED"}}};
    EXPECT_FALSE(notify(only_gone, std::nullopt, some(smf_profile())));
    EXPECT_FALSE(notify(only_gone, some(smf_profile()), some(smf_profile({{"load", 20}}))));
    EXPECT_TRUE(notify(only_gone, some(smf_profile()), std::nullopt));
}

TEST(NrfSubscriptionFilter, AnNfThatStartsOrStopsMatchingIsAddedOrRemoved) {
    const json slice2{{"subscrCond", {{"snssaiList", {{{"sst", 2}}}}}}};
    const auto in_slice2 = smf_profile({{"sNssais", {{{"sst", 2}}}}});
    const auto added = notify(slice2, some(smf_profile()), some(in_slice2));
    ASSERT_TRUE(added.has_value());
    EXPECT_EQ((*added)["event"], "NF_PROFILE_CHANGED");
    EXPECT_EQ((*added)["conditionEvent"], "NF_ADDED");
    EXPECT_TRUE(added->contains("nfProfile"));
    const auto removed = notify(slice2, some(in_slice2), some(smf_profile()));
    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ((*removed)["conditionEvent"], "NF_REMOVED");
}

TEST(NrfSubscriptionFilter, AuthorizationDecidesAndIsNeverShown) {
    const json amf{{"reqNfType", "AMF"}};
    const json pcf{{"reqNfType", "PCF"}};
    const auto only_amf = smf_profile({{"allowedNfTypes", {"AMF"}}});
    const auto body = notify(amf, std::nullopt, some(only_amf));
    ASSERT_TRUE(body.has_value());
    EXPECT_FALSE((*body)["nfProfile"].contains("allowedNfTypes"));
    EXPECT_FALSE(notify(pcf, std::nullopt, some(only_amf)));
    EXPECT_FALSE(notify(json::object(), std::nullopt, some(only_amf)));

    // The PCF loses its access: it is told so, and sees nothing of the new profile.
    const auto closed = smf_profile({{"allowedNfTypes", {"AMF"}}, {"load", 99}});
    const auto lost = notify(pcf, some(smf_profile()), some(closed));
    ASSERT_TRUE(lost.has_value());
    EXPECT_EQ((*lost)["conditionEvent"], "NF_REMOVED");
    EXPECT_EQ((*lost)["nfProfile"]["load"], 10);
    EXPECT_FALSE((*lost)["nfProfile"].contains("allowedNfTypes"));

    // For the AMF nothing changed that it may see.
    EXPECT_FALSE(notify(amf, some(smf_profile()), some(only_amf)));
}

TEST(NrfSubscriptionFilter, NotifConditionChoosesTheChanges) {
    const json not_load{{"notifCondition", {{"unmonitoredAttributes", {"/load"}}}}};
    const json only_status{{"notifCondition", {{"monitoredAttributes", {"/nfStatus"}}}}};
    const auto loaded = some(smf_profile({{"load", 50}}));
    const auto suspended = some(smf_profile({{"load", 50}, {"nfStatus", "SUSPENDED"}}));
    EXPECT_FALSE(notify(not_load, some(smf_profile()), loaded));
    EXPECT_FALSE(notify(only_status, some(smf_profile()), loaded));
    EXPECT_TRUE(notify(not_load, some(smf_profile()), suspended));
    EXPECT_TRUE(notify(only_status, some(smf_profile()), suspended));

    // NOTE 5: an index stands for every element.
    const json second{{"notifCondition", {{"monitoredAttributes", {"/nfServices/1/load"}}}}};
    const auto service_load =
        some(smf_profile({{"nfServices", {{{"serviceName", "nsmf-pdusession"}, {"load", 6}}}}}));
    EXPECT_TRUE(notify(second, some(smf_profile()), service_load));
    EXPECT_FALSE(notify(second, some(smf_profile()), loaded));
}

TEST(NrfSubscriptionFilter, EveryAlternativeOfSubscrCond) {
    const auto id = smf_profile()["nfInstanceId"];
    EXPECT_TRUE(condition_matches({{"nfInstanceId", id}}, smf_profile()));
    EXPECT_FALSE(condition_matches({{"nfInstanceId", "x"}}, smf_profile()));
    EXPECT_TRUE(condition_matches({{"nfInstanceIdList", {"x", id}}}, smf_profile()));
    EXPECT_TRUE(condition_matches({{"serviceName", "nsmf-pdusession"}}, smf_profile()));
    EXPECT_FALSE(condition_matches({{"serviceName", "namf-comm"}}, smf_profile()));
    EXPECT_TRUE(condition_matches({{"conditionType", "SERVICE_NAME_LIST_COND"},
                                   {"serviceNameList", {"namf-comm", "nsmf-pdusession"}}},
                                  smf_profile()));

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
    EXPECT_FALSE(condition_matches(wants({{"sst", 1}}), smf_profile()))
        << "an absent SD is no wildcard";
    EXPECT_FALSE(condition_matches(wants(sst1_sd5), smf_profile()));
    EXPECT_TRUE(condition_matches(
        wants(sst1_sd5),
        smf_profile({{"sNssais", {{{"sst", 1}, {"sd", "000001"}, {"wildcardSd", true}}}}})));
    EXPECT_TRUE(condition_matches(
        wants(sst1_sd5),
        smf_profile({{"sNssais",
                      {{{"sst", 1},
                        {"sd", "000001"},
                        {"sdRanges", {{{"start", "000001"}, {"end", "00000A"}}}}}}}})));
    auto any = smf_profile();
    any.erase("sNssais");
    EXPECT_TRUE(condition_matches(wants(sst1_sd5), any)) << "no list: any S-NSSAI";
    EXPECT_TRUE(condition_matches(
        wants(sst1_sd5), smf_profile({{"perPlmnSnssaiList", {{{"sNssaiList", {sst1_sd5}}}}}})));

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
    EXPECT_FALSE(condition_matches(in(json::object()), smf_profile()));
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

TEST(NrfDiscoveryFilter, AnSmfIsFoundByTheSliceAndDnnOfOneItem) {
    const json slice1{{"sst", 1}, {"sd", "000001"}};
    const json slice2{{"sst", 2}, {"sd", "000001"}};
    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    const json smf_two{
        {"nfType", "SMF"},
        {"sNssais", {slice1, slice2}},
        {"smfInfo",
         {{"sNssaiSmfInfoList",
           {{{"sNssai", slice1}, {"dnnSmfInfoList", {{{"dnn", "internet"}}, {{"dnn", "ims"}}}}},
            {{"sNssai", slice2}, {"dnnSmfInfoList", {{{"dnn", "factory"}}}}}}},
          {"taiList", {{{"plmnId", plmn}, {"tac", "000001"}}}}}}};
    const auto found = [&](const json& slice, const std::string& dnn, const char* tac = nullptr) {
        nrf::ServedQuery query{.snssais = json::array({slice}), .tai = {}, .dnn = dnn};
        if (tac != nullptr) {
            query.tai = json{{"plmnId", plmn}, {"tac", tac}};
        }
        return nrf::profile_serving(smf_two, query);
    };
    ASSERT_TRUE(found(slice1, "internet").has_value());
    EXPECT_EQ((*found(slice1, "internet"))["sNssais"], json::array({slice1}));
    EXPECT_TRUE(found(slice1, "IMS").has_value()) << "a DNN has no case";
    EXPECT_FALSE(found(slice1, "factory").has_value()) << "the DNN of the other slice";
    EXPECT_FALSE(found({{"sst", 3}}, "internet").has_value());
    EXPECT_TRUE(found(slice2, "factory", "000001").has_value());
    EXPECT_FALSE(found(slice2, "factory", "000002").has_value());
    EXPECT_TRUE(nrf::profile_serving({{"nfType", "SMF"}},
                                     {.snssais = json::array({slice2}), .tai = {}, .dnn = "x"}))
        << "an SMF that states nothing serves any";
}

TEST(NrfDiscoveryFilter, APcfIsFoundByItsV2xSupport) { // ADR-0977
    const json none{{"nfType", "PCF"}};
    const json nr{{"nfType", "PCF"},
                  {"pcfInfo", {{"v2xSupportInd", true}, {"v2xCapability", {{"nrV2x", true}}}}}};
    const auto found = [](const json& profile, const json& wanted) {
        nrf::ServedQuery query;
        query.pcf_info = wanted;
        return nrf::profile_serving(profile, query).has_value();
    };
    EXPECT_TRUE(found(none, json::object()));
    EXPECT_FALSE(found(none, {{"v2xSupportInd", true}}));
    EXPECT_TRUE(found(none, {{"v2xSupportInd", false}}));
    EXPECT_TRUE(found(nr, {{"v2xSupportInd", true}}));
    EXPECT_FALSE(found(nr, {{"v2xSupportInd", false}}));
    EXPECT_TRUE(found(nr, {{"v2xCapability", {{"nrV2x", true}, {"lteV2x", false}}}}));
    EXPECT_FALSE(found(nr, {{"v2xCapability", {{"nrV2x", true}, {"lteV2x", true}}}}));
    EXPECT_FALSE(found(nr, {{"a2xSupportInd", true}}));
    EXPECT_FALSE(found(none, {{"v2xCapability", {{"nrV2x", true}}}}));
    EXPECT_TRUE(found({{"nfType", "SMF"}}, {{"v2xSupportInd", true}})) << "for a PCF alone";
}

TEST(NrfDiscoveryFilter, TheProfileAnSmfRegistersIsFoundByItsSlices) {
    const json slice2{{"sst", 2}, {"sd", "000001"}};
    const json served = {{{"sNssai", slice2}, {"dnns", {"factory"}}}};
    const auto profile = smf::nf_profile("id", "10.0.0.7", 7779, 30, served);
    const auto found = [&](const json& slice, const std::string& dnn) {
        return nrf::profile_serving(profile,
                                    {.snssais = json::array({slice}), .tai = {}, .dnn = dnn})
            .has_value();
    };
    EXPECT_TRUE(found(slice2, "factory"));
    EXPECT_FALSE(found(slice2, "internet"));
    EXPECT_FALSE(found({{"sst", 1}}, "factory"));
    EXPECT_TRUE(condition_matches({{"serviceName", "nsmf-pdusession"}}, profile));
    EXPECT_EQ(profile["nfServices"][0]["ipEndPoints"][0]["port"], 7779);

    // ADR-0922: an SMF for one tracking area.
    const auto tai = [](const char* tac) {
        return json{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
    };
    const auto near =
        smf::nf_profile("id", "10.0.0.7", 7779, 30, served, json::array({tai("000001")}));
    const auto serves = [&](const char* tac) {
        return nrf::profile_serving(
                   near, {.snssais = json::array({slice2}), .tai = tai(tac), .dnn = "factory"})
            .has_value();
    };
    EXPECT_TRUE(serves("000001"));
    EXPECT_FALSE(serves("000002"));

    const auto any = smf::nf_profile("id", "10.0.0.7", 7779, 30, json::array());
    EXPECT_FALSE(any.contains("sNssais"));
    EXPECT_FALSE(any.contains("smfInfo"));
}

TEST(NrfDiscoveryFilter, AnAmfIsFoundByItsGuami) {
    const auto guami = [](const char* id) {
        return json::object({{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", id}});
    };
    json info = json::object({{"amfRegionId", "ab"}, {"amfSetId", "3ff"}});
    info["guamiList"] = json::array({guami("abffff")});
    const json amf = json::object({{"nfType", "AMF"}, {"amfInfo", info}});
    const auto found = [](const json& profile, const json& asked) {
        return nrf::profile_serving(profile, {.snssais = {}, .tai = {}, .dnn = {}, .guami = asked})
            .has_value();
    };
    EXPECT_TRUE(found(amf, guami("abffff")));
    EXPECT_FALSE(found(amf, guami("ab007f")));
    EXPECT_FALSE(found(json::object({{"nfType", "AMF"}}), guami("abffff")))
        << "an AMF that does not state its GUAMI cannot be the one asked for";
}
