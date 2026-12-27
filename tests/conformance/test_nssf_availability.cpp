// ADR-0931: the ranges of tracking areas of Nnssf_NSSAIAvailability (feature ONSSAI, TS 29.531
// 6.2.6.2.3 and 6.2.8) and the target AMF of a registration (5.2.2.2.2 step 2a).

#include <nlohmann/json.hpp>

#include "../../nfs/nssf/src/availability.hpp"
#include "../../nfs/nssf/src/selection.hpp"
#include "../../nfs/nssf/src/stores.hpp"
#include "../../nfs/nssf/src/target_amf.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json tai(const std::string& tac, const std::string& mnc = "70") {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", mnc}}}, {"tac", tac}};
}

json range(json tacs, const std::string& mnc = "70") {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", mnc}}}, {"tacRangeList", json::array({tacs})}};
}

json from_to(const std::string& start, const std::string& end) {
    return {{"start", start}, {"end", end}};
}

sbi_gen::Snssai slice(int sst) {
    sbi_gen::Snssai s;
    s.sst = sst;
    return s;
}

json entry(const std::string& tac, int sst) {
    return {{"tai", tai(tac)}, {"supportedSnssaiList", json::array({{{"sst", sst}}})}};
}

json record(json one) {
    return {{"supportedNssaiAvailabilityData", json::array({std::move(one)})}};
}

const std::vector<sbi_gen::Snssai> kCatalog{slice(1), slice(2)};

// An AMF supports slice 1 only, in TA 1 to TA 10, told as a range.
json slice_1_in_ta_1_to_10() {
    auto one = entry("000001", 1);
    one["taiRangeList"] = json::array({range(from_to("000001", "00000A"))});
    return record(one);
}

sbi_gen::AuthorizedNetworkSliceInfo allowing(const std::vector<int>& ssts) {
    sbi_gen::AllowedNssai list;
    for (const int sst : ssts) {
        sbi_gen::AllowedSnssai one;
        one.allowedSnssai = slice(sst);
        list.allowedSnssaiList.push_back(one);
    }
    sbi_gen::AuthorizedNetworkSliceInfo info;
    info.allowedNssaiList = std::vector{list};
    return info;
}

} // namespace

// The example of the review: the catalogue has slices 1 and 2, a session asks for slice 2 at TA 2.
TEST(NssfAvailability, ASliceOutsideTheReportedRangeIsRefusedForASession) {
    const std::vector reports{slice_1_in_ta_1_to_10()};
    const auto ask = [&](int sst, const std::string& tac) {
        nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PduSession,
                                   .requested = std::vector{slice(sst)},
                                   .tai = tai(tac).get<sbi_gen::Tai_CommonData>()};
        return nssf::decide_slice_selection(kCatalog, req, reports, "https://nrf").has_value();
    };
    EXPECT_FALSE(ask(2, "000002"));
    EXPECT_FALSE(ask(2, "00000a")) << "the end of a range belongs to it, in either case";
    EXPECT_TRUE(ask(1, "000002"));
    EXPECT_TRUE(ask(2, "00000B")) << "nobody reported this area";
}

TEST(NssfAvailability, ARangeIsReadAsTs29510DefinesIt) {
    const auto in = [](const std::string& tac, const json& tacs) {
        return nssf::tai_in_range(tai(tac), range(tacs));
    };
    EXPECT_TRUE(in("0010", from_to("0001", "0010")));
    EXPECT_FALSE(in("0011", from_to("0001", "0010")));
    EXPECT_FALSE(in("000005", from_to("0001", "0010"))) << "six digits against four";
    EXPECT_TRUE(in("0000a7", {{"pattern", "^0000A[0-9]$"}}));
    EXPECT_FALSE(in("0000b7", {{"pattern", "^0000A[0-9]$"}}));
    EXPECT_FALSE(in("0000a7", {{"pattern", "("}})) << "not a pattern";
    EXPECT_FALSE(in("0000a7", json::object()));
    EXPECT_FALSE(nssf::tai_in_range(tai("0005", "71"), range(from_to("0001", "0010"))));
    auto private_network = range(from_to("0001", "0010"));
    private_network["nid"] = "000007ed9d5";
    EXPECT_FALSE(nssf::tai_in_range(tai("0005"), private_network));
}

TEST(NssfAvailability, OnlySlicesOfThisNetworkAreAuthorized) {
    auto one = entry("000001", 1);
    one["supportedSnssaiList"].push_back({{"sst", 9}});
    json info = record(one);
    info["supportedNssaiAvailabilityData"].push_back(entry("000002", 9));
    const auto authorized = nssf::authorize(info, kCatalog);
    ASSERT_EQ(authorized.size(), 1U) << "nothing is left of the second area";
    EXPECT_EQ(authorized[0]["supportedSnssaiList"], json::array({{{"sst", 1}}}));
}

TEST(NssfAvailability, ASubscriberIsToldWhatItAskedFor) {
    const nssf::Update update{.nf_id = "amf-1",
                              .amf_set = "999-70-00-001",
                              .authorized = nssf::authorize(slice_1_in_ta_1_to_10(), kCatalog)};
    const auto told = [&](json more) {
        json sub{{"event", "SNSSAI_STATUS_CHANGE_REPORT"}};
        sub.update(more);
        return nssf::notification_data(sub, update);
    };
    const json onssai{{"supportedFeatures", "1"}};
    auto both = onssai;
    both["taiRangeList"] = json::array({range(from_to("000008", "0000FF"))});
    ASSERT_EQ(told(both).size(), 1U) << "the ranges meet";
    EXPECT_TRUE(told(both)[0].contains("taiRangeList"));
    both["taiRangeList"] = json::array({range(from_to("00000B", "0000FF"))});
    EXPECT_TRUE(told(both).empty());

    // Without the feature the answer names the TAI itself, and no range.
    const auto one = told({{"taiList", json::array({tai("000005"), tai("000011")})}});
    ASSERT_EQ(one.size(), 1U);
    EXPECT_EQ(one[0]["tai"], tai("000005"));
    EXPECT_FALSE(one[0].contains("taiRangeList"));

    EXPECT_TRUE(told({{"amfId", "amf-1"}}).empty()) << "it changed this itself";
    EXPECT_TRUE(told({{"amfSetId", "999-70-00-002"}}).empty());
    EXPECT_TRUE(told({{"event", "SNSSAI_REPLACEMENT_REPORT"}}).empty());
    EXPECT_FALSE(told(json::object()).empty());
}

TEST(NssfAvailability, FeaturesAreAgreed) {
    EXPECT_EQ(nssf::common_features(std::nullopt, '3'), "3");
    EXPECT_EQ(nssf::common_features("1", '3'), "1");
    EXPECT_EQ(nssf::common_features("FE", '3'), "2");
    EXPECT_EQ(nssf::common_features("", '3'), "0");
    EXPECT_TRUE(nssf::has_feature("10", 5));
    EXPECT_FALSE(nssf::has_feature("10", 1));
}

TEST(NssfAvailability, APatchWithAWrongResultChangesNothing) {
    nssf::NssaiAvailabilityStore store;
    store.put("amf-1", slice_1_in_ta_1_to_10());
    const auto check = [](const json& j) { (void)j.get<sbi_gen::NssaiAvailabilityInfo>(); };
    const auto refused =
        store.patch("amf-1",
                    json::array({{{"op", "remove"}, {"path", "/supportedNssaiAvailabilityData"}}}),
                    check);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error(), nssf::PatchFailure::Unappliable);
    EXPECT_EQ(store.get("amf-1"), slice_1_in_ta_1_to_10());
}

TEST(NssfTargetAmf, TheSetThatServesMostSlicesIsNamed) {
    const json one = {{"sst", 1}};
    const json two = {{"sst", 2}};
    const std::vector<nssf::ServingAmf> amfs{
        {.nf_id = "a", .amf_set = "999-70-00-001", .slices = std::vector{one}},
        {.nf_id = "b", .amf_set = "999-70-00-002", .slices = std::vector{one, two}},
    };
    auto info = allowing({1, 2});
    ASSERT_TRUE(nssf::name_target_amf(info, amfs, "a"));
    EXPECT_EQ(info.targetAmfSet, "999-70-00-002");
    EXPECT_FALSE(info.candidateAmfList.has_value()) << "never both";
    EXPECT_FALSE(info.rejectedNssaiInTa.has_value());

    auto same = allowing({1});
    ASSERT_TRUE(nssf::name_target_amf(same, amfs, "a"));
    EXPECT_EQ(same.targetAmfSet, "999-70-00-001") << "the phone stays where it is";
}

// One AMF serves the phone, so a slice that its set does not have cannot be allowed with it.
TEST(NssfTargetAmf, ASliceThatTheChosenSetDoesNotServeIsRejected) {
    auto info = allowing({1, 2});
    ASSERT_TRUE(nssf::name_target_amf(
        info,
        {{.nf_id = "a", .amf_set = "999-70-00-001", .slices = std::vector<json>{{{"sst", 2}}}}},
        "x"));
    ASSERT_EQ(info.allowedNssaiList->front().allowedSnssaiList.size(), 1U);
    EXPECT_EQ(info.allowedNssaiList->front().allowedSnssaiList[0].allowedSnssai.sst, 2);
    ASSERT_EQ(info.rejectedNssaiInTa->size(), 1U);
    EXPECT_EQ(info.rejectedNssaiInTa->front().sst, 1);

    auto none = allowing({1});
    EXPECT_FALSE(nssf::name_target_amf(none, {}, "x"));
    EXPECT_FALSE(nssf::name_target_amf(
        none, {{.nf_id = "a", .amf_set = {}, .slices = std::vector<json>{{{"sst", 2}}}}}, "x"));
}

TEST(NssfTargetAmf, WithoutASetTheAmfsThemselvesAreNamed) {
    auto info = allowing({1});
    ASSERT_TRUE(nssf::name_target_amf(info,
                                      {{.nf_id = "a", .amf_set = {}, .slices = std::nullopt},
                                       {.nf_id = "b", .amf_set = {}, .slices = std::nullopt}},
                                      "b"));
    EXPECT_EQ(info.candidateAmfList, (std::vector<std::string>{"b", "a"}));
    EXPECT_FALSE(info.targetAmfSet.has_value());
}

TEST(NssfTargetAmf, WhereTheKnowledgeComesFrom) {
    const auto set = nssf::configured_amfs(
        json::array({{{"sNssai", {{"sst", 1}}}, {"amf_sets", json::array({"999-70-00-001"})}}}));
    ASSERT_EQ(set.size(), 1U);
    EXPECT_EQ(set[0].amf_set, "999-70-00-001");
    EXPECT_THROW(nssf::configured_amfs(json::array(
                     {{{"sNssai", {{"sst", 1}}}, {"amf_sets", json::array({"set 1"})}}})),
                 std::invalid_argument);

    auto report = slice_1_in_ta_1_to_10();
    report["amfSetId"] = "999-70-00-003";
    const std::vector<std::pair<std::string, json>> records{{"a", report}};
    ASSERT_EQ(nssf::reporting_amfs(records, tai("000009").get<sbi_gen::Tai_CommonData>()).size(),
              1U);
    EXPECT_TRUE(
        nssf::reporting_amfs(records, tai("0000ff").get<sbi_gen::Tai_CommonData>()).empty());

    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    const auto found = nssf::discovered_amfs(
        {{"nfInstances",
          json::array({{{"nfInstanceId", "a"},
                        {"amfInfo",
                         {{"amfRegionId", "0a"},
                          {"amfSetId", "001"},
                          {"guamiList", json::array({{{"plmnId", plmn}, {"amfId", "0a0040"}}})}}}},
                       {{"nfInstanceId", "b"}, {"sNssais", json::array({{{"sst", 2}}})}}})}});
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].amf_set, "999-70-0a-001");
    EXPECT_FALSE(found[0].slices.has_value());
    EXPECT_TRUE(found[1].amf_set.empty());
    EXPECT_TRUE(found[1].slices.has_value());
}

TEST(NssfSelection, EachProcedureGetsWhatItsTableRequires) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PdnConnection,
                               .requested = std::vector{slice(1), slice(3)}};
    const auto pdn = nssf::decide_slice_selection(kCatalog, req, {}, "");
    ASSERT_TRUE(pdn.has_value());
    ASSERT_EQ(pdn->mappingOfNssai->size(), 1U);
    EXPECT_EQ(pdn->mappingOfNssai->front().homeSnssai.sst, 1);
    EXPECT_FALSE(pdn->allowedNssaiList.has_value());

    req.procedure = nssf::SelectionProcedure::OtherPurpose;
    const auto other = nssf::decide_slice_selection(kCatalog, req, {}, "");
    ASSERT_TRUE(other.has_value());
    EXPECT_EQ(*other->snssaiInfoRspData, (json{{"1", json::object()}}));

    req = {.procedure = nssf::SelectionProcedure::Registration,
           .requested = std::vector{slice(1)},
           .default_configured = true};
    EXPECT_TRUE(nssf::decide_slice_selection(kCatalog, req, {}, "")->configuredNssai.has_value());

    const auto mapped = nssf::map_slices(kCatalog, {slice(2), slice(3)});
    ASSERT_EQ(mapped->allowedNssaiList->front().allowedSnssaiList.size(), 1U);
    EXPECT_EQ(mapped->allowedNssaiList->front().allowedSnssaiList[0].mappedHomeSnssai->sst, 2);
    EXPECT_FALSE(nssf::map_slices(kCatalog, {slice(3)}).has_value());
}

// ADR-0934: slices that phones of a partner network may not use here (TS 29.531 6.2.6.2.4).
TEST(NssfRestrictions, ARestrictedSliceIsStatedForItsAreasOnly) {
    const json partner{{"mcc", "999"}, {"mnc", "71"}};
    const nssf::SliceRestrictions rules(
        json::array({{{"homePlmnId", partner},
                      {"sNssaiList", json::array({{{"sst", 2}}, {{"sst", 9}}})},
                      {"taiList", json::array({tai("000001"), tai("000003")})}}}),
        {partner});
    auto one = entry("000001", 1);
    one["supportedSnssaiList"].push_back({{"sst", 2}});
    one["taiList"] = json::array({tai("000002"), tai("000003")});
    one["restrictedSnssaiList"] = json::array(); // not for an AMF to say
    const auto authorized = nssf::authorize(record(one), kCatalog, rules);
    ASSERT_EQ(authorized.size(), 2U) << authorized.dump();
    EXPECT_EQ(authorized[0].at("tai"), tai("000001"));
    EXPECT_EQ(authorized[0].at("taiList"), json::array({tai("000003")}));
    EXPECT_EQ(authorized[0].at("restrictedSnssaiList"),
              json::array({{{"homePlmnId", partner}, {"sNssaiList", json::array({{{"sst", 2}}})}}}))
        << "slice 9 is not here at all";
    EXPECT_EQ(authorized[1].at("tai"), tai("000002"));
    EXPECT_FALSE(authorized[1].contains("restrictedSnssaiList"));

    const auto in = [](const char* tac) { return tai(tac).get<sbi_gen::Tai_CommonData>(); };
    EXPECT_EQ(rules.of(partner, in("000001")).size(), 2U);
    EXPECT_TRUE(rules.of(partner, in("000002")).empty());
    EXPECT_TRUE(rules.of({{"mcc", "999"}, {"mnc", "72"}}, in("000001")).empty());
}

TEST(NssfRestrictions, ARuleCanBeForEveryPartner) {
    const nssf::SliceRestrictions rules(
        json::array({{{"roamingRestriction", true}, {"sNssaiList", json::array({{{"sst", 2}}})}}}),
        {{{"mcc", "999"}, {"mnc", "71"}}, {{"mcc", "999"}, {"mnc", "72"}}});
    EXPECT_EQ(rules.of({{"mcc", "999"}, {"mnc", "72"}}, std::nullopt).size(), 1U);
    const auto authorized = nssf::authorize(record(entry("000001", 2)), kCatalog, rules);
    EXPECT_EQ(authorized.at(0).at("restrictedSnssaiList").size(), 2U);
}

TEST(NssfRestrictions, ARangeThatARuleMeetsIsRestricted) {
    const json partner{{"mcc", "999"}, {"mnc", "71"}};
    const nssf::SliceRestrictions rules(
        json::array({{{"homePlmnId", partner},
                      {"sNssaiList", json::array({{{"sst", 1}}})},
                      {"taiRangeList", json::array({range(from_to("000005", "0000FF"))})}}}),
        {});
    const auto authorized = nssf::authorize(slice_1_in_ta_1_to_10(), kCatalog, rules);
    ASSERT_EQ(authorized.size(), 1U);
    EXPECT_TRUE(authorized[0].contains("restrictedSnssaiList"));
    EXPECT_TRUE(authorized[0].contains("taiRangeList"));
}

TEST(NssfRestrictions, WrongSettingsAreRefused) {
    for (const auto& wrong :
         {json::object(),
          json::array({{{"homePlmnId", {{"mcc", "999"}, {"mnc", "71"}}}}}),
          json::array({{{"sNssaiList", json::array({{{"sst", 1}}})}}}),
          json::array({{{"roamingRestriction", true}, {"sNssaiList", json::array()}}}),
          json::array({{{"roamingRestriction", true},
                        {"sNssaiList", json::array({{{"sst", 1}}})},
                        {"tacs", json::array()}}})}) {
        EXPECT_THROW(nssf::SliceRestrictions(wrong, {}), std::exception) << wrong.dump();
    }
}

// TS 23.501 5.15.14: the NSAGs that AMFs reported, for the slices the phone can use.
TEST(NssfNsag, OnlyTheGroupsOfTheAskedSlicesAreTold) {
    auto one = entry("000001", 1);
    one["nsagInfos"] =
        json::array({{{"nsagIds", {7}},
                      {"snssaiList", json::array({{{"sst", 1}}, {{"sst", 9}}})},
                      {"taiList", json::array({tai("000001")})}},
                     {{"nsagIds", {8}}, {"snssaiList", json::array({{{"sst", 2}}})}}});
    const auto infos = nssf::nsag_infos({record(one), record(one)}, {slice(1)});
    ASSERT_EQ(infos.size(), 1U) << "two AMFs say the same";
    EXPECT_EQ(infos[0].nsagIds, std::vector<sbi_gen::NsagId>{7});
    ASSERT_EQ(infos[0].snssaiList.size(), 1U);
    EXPECT_EQ(infos[0].taiList.value().size(), 1U);

    const auto authorized = nssf::authorize(record(one), {slice(1)});
    EXPECT_EQ(authorized.at(0).at("nsagInfos").size(), 1U);
    EXPECT_EQ(authorized.at(0).at("nsagInfos").at(0).at("snssaiList").size(), 1U);
}
