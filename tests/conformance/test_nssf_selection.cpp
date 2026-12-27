// ADR-0640: Nnssf_NSSelection_Get decision (nfs/nssf/src/selection.cpp) against TS 29.531
// clause 5.2.2.2 and Table 6.1.6.2.2-1, using TS29531_Nnssf_NSSelection.yaml /
// _NSSAIAvailability.yaml shapes.

#include <nlohmann/json.hpp>

#include "../../nfs/nssf/src/selection.hpp"
#include "../../nfs/nssf/src/slice_load.hpp"

#include <gtest/gtest.h>

namespace {

sbi_gen::Snssai snssai(std::int64_t sst, std::optional<std::string> sd = std::nullopt) {
    sbi_gen::Snssai s;
    s.sst = sst;
    s.sd = std::move(sd);
    return s;
}

sbi_gen::SubscribedSnssai subscribed(std::int64_t sst, bool is_default) {
    sbi_gen::SubscribedSnssai s;
    s.subscribedSnssai = snssai(sst);
    s.defaultIndication = is_default;
    return s;
}

sbi_gen::Tai_CommonData tai(const std::string& tac) {
    sbi_gen::Tai_CommonData t;
    t.plmnId.mcc = "999";
    t.plmnId.mnc = "70";
    t.tac = tac;
    return t;
}

// One AMF's NssaiAvailabilityInfo: TA `tac` supports only the listed SSTs.
nlohmann::json availability(const std::string& tac, std::vector<int> ssts) {
    nlohmann::json list = nlohmann::json::array();
    for (int sst : ssts) {
        list.push_back({{"sst", sst}});
    }
    return {{"supportedNssaiAvailabilityData",
             nlohmann::json::array(
                 {{{"tai", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}}},
                   {"supportedSnssaiList", list}}})}};
}

const std::vector<sbi_gen::Snssai> kCatalog = {snssai(1), snssai(2)};
const std::string kNrfDisc = "https://nrf.example:7777/nnrf-disc/v1";

} // namespace

// 5.2.2.2.3 step 2b: an S-NSSAI the NSSF does not support -> no result (403 SNSSAI_NOT_SUPPORTED),
// not a 200 with an empty selection (the finding behind ADR-0640).
TEST(NssfSelection, PduSessionForAnUnsupportedSnssaiFindsNoSlice) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PduSession,
                               .requested = std::vector{snssai(3)}};
    EXPECT_FALSE(nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc).has_value());
}

// 5.2.2.2.3 step 2a: the 200 carries the NRF to use within the slice (nsiInformation.nrfId).
TEST(NssfSelection, PduSessionForASupportedSnssaiAnswersNsiInformation) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PduSession,
                               .requested = std::vector{snssai(1)}};
    auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    ASSERT_TRUE(out->nsiInformation.has_value());
    EXPECT_EQ(out->nsiInformation->nrfId, kNrfDisc);
    EXPECT_FALSE(out->allowedNssaiList.has_value());
}

TEST(NssfSelection, RegistrationWithNothingSupportedFindsNoSlice) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(3)},
                               .subscribed = std::vector{subscribed(3, true)}};
    EXPECT_FALSE(nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc).has_value());
}

// The finding behind ADR-0640: an AMF reported TA 000001 supports only SST 1, so SST 2 is rejected
// in that TA even though the PLMN catalog has it.
TEST(NssfSelection, RegistrationRejectsInTaWhatTheAvailabilityStoreWithdrew) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1), snssai(2)},
                               .subscribed = std::vector{subscribed(1, true), subscribed(2, false)},
                               .tai = tai("000001")};
    auto out = nssf::decide_slice_selection(kCatalog, req, {availability("000001", {1})}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    ASSERT_TRUE(out->allowedNssaiList.has_value());
    ASSERT_EQ(out->allowedNssaiList->at(0).allowedSnssaiList.size(), 1u);
    EXPECT_EQ(out->allowedNssaiList->at(0).allowedSnssaiList[0].allowedSnssai.sst, 1);
    ASSERT_TRUE(out->rejectedNssaiInTa.has_value());
    ASSERT_EQ(out->rejectedNssaiInTa->size(), 1u);
    EXPECT_EQ(out->rejectedNssaiInTa->at(0).sst, 2);
    EXPECT_FALSE(out->rejectedNssaiInPlmn.has_value());
}

TEST(NssfSelection, PduSessionInATaThatDoesNotSupportTheSliceFindsNoSlice) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PduSession,
                               .requested = std::vector{snssai(2)},
                               .tai = tai("000001")};
    EXPECT_FALSE(
        nssf::decide_slice_selection(kCatalog, req, {availability("000001", {1})}, kNrfDisc)
            .has_value());
}

// No AMF reported this TA: the catalog decides alone (disclosed in ADR-0640).
TEST(NssfSelection, ATaWithNoAvailabilityRecordFallsBackToTheCatalog) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PduSession,
                               .requested = std::vector{snssai(2)},
                               .tai = tai("000002")};
    EXPECT_TRUE(nssf::decide_slice_selection(kCatalog, req, {availability("000001", {1})}, kNrfDisc)
                    .has_value());
}

// Table 6.1.6.2.2-1 allowedNssaiList: none of the Requested NSSAI permitted -> the default
// subscribed S-NSSAI available in the TA; configuredNssai because the request had an S-NSSAI not
// valid in the serving PLMN.
TEST(NssfSelection, RegistrationFallsBackToTheDefaultSubscribedSnssai) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(3)},
                               .subscribed =
                                   std::vector{subscribed(1, true), subscribed(2, false)}};
    auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    ASSERT_TRUE(out->allowedNssaiList.has_value());
    ASSERT_EQ(out->allowedNssaiList->at(0).allowedSnssaiList.size(), 1u);
    EXPECT_EQ(out->allowedNssaiList->at(0).allowedSnssaiList[0].allowedSnssai.sst, 1);
    ASSERT_TRUE(out->rejectedNssaiInPlmn.has_value());
    ASSERT_TRUE(out->configuredNssai.has_value());
    EXPECT_EQ(out->configuredNssai->size(), 2u);
}

TEST(NssfSelection, RegistrationWithAllRequestedValidHasNoConfiguredNssai) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1)},
                               .subscribed = std::vector{subscribed(1, true)}};
    auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    EXPECT_FALSE(out->configuredNssai.has_value());
}

TEST(NssfSelection, UeConfigurationUpdateAnswersConfiguredNssai) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::UeConfigurationUpdate,
                               .subscribed =
                                   std::vector{subscribed(1, true), subscribed(3, false)}};
    auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    ASSERT_TRUE(out->configuredNssai.has_value());
    ASSERT_EQ(out->configuredNssai->size(), 1u);
    EXPECT_EQ(out->configuredNssai->at(0).configuredSnssai.sst, 1);
}

// The AuthorizedNetworkSliceInfo a 200 carries round-trips through the generated DTO.
TEST(NssfSelection, ResultSerializesToTheYamlShape) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1), snssai(2)},
                               .tai = tai("000001")};
    auto out = nssf::decide_slice_selection(kCatalog, req, {availability("000001", {1})}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    const nlohmann::json j = *out;
    EXPECT_TRUE(j.contains("allowedNssaiList"));
    EXPECT_TRUE(j.contains("rejectedNssaiInTa"));
    EXPECT_NO_THROW((void)j.get<sbi_gen::AuthorizedNetworkSliceInfo>());
}

TEST(NssfSelection, ExtSnssaiMatchesSdWildcardAndRanges) {
    EXPECT_TRUE(nssf::ext_snssai_matches({{"sst", 1}, {"sd", "0000AA"}}, snssai(1, "0000aa")));
    EXPECT_FALSE(nssf::ext_snssai_matches({{"sst", 1}, {"sd", "0000AA"}}, snssai(1, "0000ab")));
    EXPECT_FALSE(nssf::ext_snssai_matches({{"sst", 1}}, snssai(1, "000001")));
    EXPECT_TRUE(nssf::ext_snssai_matches({{"sst", 1}, {"wildcardSd", true}}, snssai(1, "123456")));
    const nlohmann::json ranged = {
        {"sst", 1},
        {"sdRanges", nlohmann::json::array({{{"start", "000010"}, {"end", "0000FF"}}})}};
    EXPECT_TRUE(nssf::ext_snssai_matches(ranged, snssai(1, "000020")));
    EXPECT_FALSE(nssf::ext_snssai_matches(ranged, snssai(1, "000100")));
    EXPECT_FALSE(nssf::ext_snssai_matches(ranged, snssai(1)));
    EXPECT_FALSE(nssf::ext_snssai_matches({{"sst", 2}}, snssai(1)));
}

TEST(NssfSelection, TaiListCoversATaToo) {
    nlohmann::json info = {
        {"supportedNssaiAvailabilityData",
         nlohmann::json::array(
             {{{"tai", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000009"}}},
               {"taiList",
                nlohmann::json::array(
                    {{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000003"}}})},
               {"supportedSnssaiList", nlohmann::json::array({{{"sst", 2}}})}}})}};
    auto set = nssf::ta_supported_snssais({info}, tai("000003"));
    ASSERT_TRUE(set.has_value());
    ASSERT_EQ(set->size(), 1u);
    EXPECT_FALSE(nssf::ta_supported_snssais({info}, tai("000004")).has_value());
}

// ADR-0900, TS 23.501 5.15.5.2.1 (B): the load of the slices decides at a registration.
TEST(NssfSelection, AnOverloadedSliceIsAvoidedWhileAnotherOneIsAllowed) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1), snssai(2)}};
    req.overloaded = {snssai(1)};
    const auto one = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(one.has_value());
    const auto& allowed = one->allowedNssaiList->front().allowedSnssaiList;
    ASSERT_EQ(allowed.size(), 1U);
    EXPECT_EQ(allowed.front().allowedSnssai.sst, 2);
    ASSERT_EQ(one->rejectedNssaiInTa->size(), 1U);
    EXPECT_EQ(one->rejectedNssaiInTa->front().sst, 1);

    req.overloaded = {snssai(1), snssai(2)};
    const auto both = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(both.has_value());
    EXPECT_EQ(both->allowedNssaiList->front().allowedSnssaiList.size(), 2U);
    EXPECT_FALSE(both->rejectedNssaiInTa.has_value());

    req.procedure = nssf::SelectionProcedure::PduSession;
    req.requested = std::vector{snssai(1)};
    EXPECT_TRUE(nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc).has_value());
}

TEST(NssfSliceLoad, AnOldAnswerOfTheNwdafNoLongerCounts) {
    using namespace std::chrono_literals;
    nssf::SliceLoad load({.enabled = true,
                          .nwdaf_base_url = "https://nwdaf",
                          .max_load_percent = 80,
                          .poll_interval = 10s});
    const auto now = nssf::SliceLoad::Clock::now();
    EXPECT_TRUE(load.overloaded(now).empty());
    load.set(
        nssf::load_levels({{"sliceLoadLevelInfos",
                            nlohmann::json::array(
                                {{{"loadLevelInformation", 80}, {"snssais", {{{"sst", 1}}}}},
                                 {{"loadLevelInformation", 79}, {"snssais", {{{"sst", 2}}}}}})}}),
        now);
    ASSERT_EQ(load.overloaded(now).size(), 1U);
    EXPECT_EQ(load.overloaded(now).front().sst, 1);
    EXPECT_EQ(load.overloaded(now + 30s).size(), 1U);
    EXPECT_TRUE(load.overloaded(now + 31s).empty());
}

TEST(NssfSliceLoad, WrongSettingsAreRefused) {
    EXPECT_FALSE(nssf::parse_slice_load(nlohmann::json::object())->enabled);
    EXPECT_FALSE(nssf::parse_slice_load({{"enabled", true}}).has_value());
    EXPECT_FALSE(nssf::parse_slice_load({{"max_load_percent", 101}}).has_value());
    EXPECT_FALSE(nssf::parse_slice_load({{"poll_interval_seconds", 0}}).has_value());
    EXPECT_FALSE(nssf::parse_slice_load({{"enabled", "yes"}}).has_value());
}

// ADR-0934 ---------------------------------------------------------------------------------------

namespace {

std::vector<std::string> allowed_of(const sbi_gen::AuthorizedNetworkSliceInfo& info) {
    std::vector<std::string> out;
    for (const auto& a : info.allowedNssaiList->front().allowedSnssaiList) {
        out.push_back(nssf::snssai_key(a.allowedSnssai) +
                      (a.mappedHomeSnssai ? "=" + nssf::snssai_key(*a.mappedHomeSnssai) : ""));
    }
    return out;
}

std::vector<std::string> configured_of(const sbi_gen::AuthorizedNetworkSliceInfo& info) {
    std::vector<std::string> out;
    for (const auto& c : info.configuredNssai.value_or(std::vector<sbi_gen::ConfiguredSnssai>{})) {
        out.push_back(nssf::snssai_key(c.configuredSnssai) +
                      (c.mappedHomeSnssai ? "=" + nssf::snssai_key(*c.mappedHomeSnssai) : ""));
    }
    return out;
}

using Names = std::vector<std::string>;

const std::vector<sbi_gen::Snssai> kWithGold{snssai(1), snssai(2), snssai(1, "00000a")};
const nlohmann::json kPartner{{"mcc", "999"}, {"mnc", "71"}};

// Home slice 1-0000ff is 1-00000a here.
nssf::SliceMappings gold_for_partner() {
    return {nlohmann::json::array(
                {{{"homePlmnId", kPartner},
                  {"mappingOfNssai",
                   nlohmann::json::array({{{"servingSnssai", {{"sst", 1}, {"sd", "00000a"}}},
                                           {"homeSnssai", {{"sst", 1}, {"sd", "0000ff"}}}}})}}}),
            kWithGold};
}

sbi_gen::SubscribedSnssai grouped(sbi_gen::Snssai s, bool is_default, Names groups) {
    return {.subscribedSnssai = std::move(s),
            .defaultIndication = is_default,
            .subscribedNsSrgList = std::move(groups)};
}

} // namespace

// TS 23.501 5.15.5.2.1 (B): what the subscription does not have is refused, although the network
// has it.
TEST(NssfSelection, ASliceThatIsNotSubscribedIsRefused) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1), snssai(2)},
                               .subscribed = std::vector{subscribed(1, true)}};
    const auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(allowed_of(*out), Names{"1"});
    ASSERT_EQ(out->rejectedNssaiInPlmn.value().size(), 1U);
    EXPECT_EQ(out->rejectedNssaiInPlmn->front().sst, 2);
}

TEST(NssfSelection, APhoneThatAsksForNothingGetsItsDefaultSlices) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .subscribed =
                                   std::vector{subscribed(1, true), subscribed(2, false)}};
    const auto out = nssf::decide_slice_selection(kCatalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(allowed_of(*out), Names{"1"});
    EXPECT_EQ(configured_of(*out), (Names{"1", "2"}));
}

// TS 23.501 5.15.6: the NSSF of the visited network maps the subscribed S-NSSAIs to its own.
TEST(NssfSelection, AVisitorGetsTheSlicesOfThisNetworkForItsOwn) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1, "00000a"), snssai(2)},
                               .subscribed = std::vector{subscribed(1, true)}};
    req.subscribed->push_back({.subscribedSnssai = snssai(1, "0000ff")});
    req.visitor = gold_for_partner().of(kPartner);
    const auto out = nssf::decide_slice_selection(kWithGold, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(allowed_of(*out), Names{"1-00000a=1-0000ff"});
    EXPECT_EQ(configured_of(*out), (Names{"1=1", "1-00000a=1-0000ff"}));
    EXPECT_EQ(out->rejectedNssaiInPlmn.value().front().sst, 2) << "not subscribed at home";

    // The phone's own mapping names another slice of its home network: it is out of date.
    req.phone_mapping = {{.servingSnssai = snssai(1, "00000a"), .homeSnssai = snssai(1, "0000ee")}};
    const auto old = nssf::decide_slice_selection(kWithGold, req, {}, kNrfDisc);
    ASSERT_TRUE(old.has_value());
    EXPECT_EQ(allowed_of(*old), Names{"1=1"}) << "the default one";
}

TEST(NssfSelection, AnotherNetworkWithoutAnAgreementHasTheStandardValuesOnly) {
    const auto mapping = gold_for_partner().of({{"mcc", "999"}, {"mnc", "72"}});
    ASSERT_EQ(mapping.size(), 2U);
    EXPECT_FALSE(nssf::map_slices(kWithGold, {snssai(1, "0000ff")}, mapping).has_value());
    const auto out = nssf::map_slices(kWithGold, {snssai(2), snssai(1, "0000ff")}, mapping);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(allowed_of(*out), Names{"2=2"});
    EXPECT_EQ(out->rejectedNssaiInPlmn.value().size(), 1U);
}

TEST(NssfSelection, APdnConnectionOfAVisitorGetsTheMapping) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::PdnConnection};
    req.subscribed.emplace().push_back({.subscribedSnssai = snssai(1, "0000ff")});
    req.visitor = gold_for_partner().of(kPartner);
    const auto out = nssf::decide_slice_selection(kWithGold, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->mappingOfNssai.value().size(), 1U);
    EXPECT_EQ(nssf::snssai_key(out->mappingOfNssai->front().servingSnssai), "1-00000a");
    EXPECT_EQ(nssf::snssai_key(out->mappingOfNssai->front().homeSnssai), "1-0000ff");
}

TEST(NssfSelection, AMappingToASliceThatIsNotHereIsNoSetting) {
    EXPECT_THROW(
        nssf::SliceMappings(
            nlohmann::json::array({{{"homePlmnId", kPartner},
                                    {"mappingOfNssai",
                                     nlohmann::json::array({{{"servingSnssai", {{"sst", 9}}},
                                                             {"homeSnssai", {{"sst", 1}}}}})}}}),
            kCatalog),
        std::invalid_argument);
}

// TS 23.501 5.15.12: the Allowed NSSAI is of one NSSRG. The others are not refused; the phone gets
// a Configured NSSAI that fits.
TEST(NssfSelection, TheAllowedSlicesShareAGroup) {
    nssf::SelectionRequest req{.procedure = nssf::SelectionProcedure::Registration,
                               .requested = std::vector{snssai(1), snssai(2), snssai(3)},
                               .subscribed = std::vector{grouped(snssai(1), true, {"0001"}),
                                                         grouped(snssai(2), false, {"0002"}),
                                                         grouped(snssai(3), false, {"0001"})}};
    const std::vector catalog{snssai(1), snssai(2), snssai(3)};
    auto out = nssf::decide_slice_selection(catalog, req, {}, kNrfDisc);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(allowed_of(*out), (Names{"1", "3"}));
    EXPECT_FALSE(out->rejectedNssaiInPlmn.has_value());
    EXPECT_FALSE(out->rejectedNssaiInTa.has_value());
    EXPECT_EQ(configured_of(*out), (Names{"1", "3"}));

    for (auto* told : {&req.phone_knows_nssrg, &req.all_despite_nssrg}) {
        *told = true;
        out = nssf::decide_slice_selection(catalog, req, {}, kNrfDisc);
        EXPECT_EQ(configured_of(*out), (Names{"1", "2", "3"}));
        EXPECT_EQ(allowed_of(*out), (Names{"1", "3"}));
        *told = false;
    }
}
