// ADR-0909: the UCMF's dictionary (TS 23.501 6.2.21, TS 23.003 29.2) and what AFs provision.

#include <map>
#include <string>

#include "aka_crypto/eap_aka_prime.hpp"
#include "dictionary.hpp"
#include "provisionings.hpp"
#include "tbcd_core/radio_capability_id.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using ucmf::Capability;
using ucmf::Dictionary;
using ucmf::Provisionings;
using ucmf::Refusal;
namespace radio_id = tbcd_core::radio_capability_id;

constexpr const char* kTac = "35693803";
constexpr const char* kOtherTac = "86012304";
constexpr const char* kMaker = "0000000ab00000000001"; // type 0, Vendor ID, RCI

class Kept : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override { all[key] = value; }
    void remove(const std::string& key) override { all.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {all.begin(), all.end()};
    }
    std::map<std::string, std::string> all;
};

Dictionary::Settings settings(std::uint8_t version = 0x2A) {
    Dictionary::Settings out;
    out.version = version;
    out.most = 10;
    return out;
}
Capability nr(const std::string& octets) {
    return {.nr = octets, .eutra = {}, .nr_paging = {}, .eutra_paging = {}};
}
json config(const std::string& id, const std::string& octets, const char* tac = kTac) {
    return {
        {"racsId", id},
        {"racsParam5Gs",
         aka_crypto::eap::base64_encode(std::vector<std::uint8_t>(octets.begin(), octets.end()))},
        {"imeiTacs", json::array({tac})}};
}

} // namespace

TEST(RadioCapabilityId, IsCodedAsInNas) {
    // TS 24.501 figure 9.11.3.68.1: digit 1 in bits 4 to 1 of octet 3.
    const std::string id = "12A00000000001";
    EXPECT_EQ(radio_id::element(id),
              (std::vector<std::uint8_t>{0x67, 7, 0x21, 0x0A, 0, 0, 0, 0, 0x10}));
    EXPECT_EQ(radio_id::from_element(radio_id::element(id)), id);
    EXPECT_EQ(radio_id::valid("0000000ab00000000001"), "0000000AB00000000001");
    EXPECT_EQ(radio_id::valid("22A00000000001"), std::nullopt);      // no such type
    EXPECT_EQ(radio_id::valid("0000000AB0000000001"), std::nullopt); // a digit is missing
    EXPECT_EQ(radio_id::valid("1000000AB00000000001"),
              std::nullopt); // the length of the other type
    EXPECT_EQ(radio_id::from_element({0x67, 8, 0x21, 0x0A, 0, 0, 0, 0, 0x10}), std::nullopt);
}

TEST(UcmfDictionary, TheSameCapabilitiesHaveOneId) {
    Kept kept;
    Dictionary dictionary(settings(), kept);
    const auto first = dictionary.assign(kTac, nr("abc"));
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->created);
    EXPECT_EQ(first->entry.radio_capability_id, "12A00000000001");
    const auto again = dictionary.assign(kOtherTac, nr("abc"));
    ASSERT_TRUE(again.has_value());
    EXPECT_FALSE(again->created);
    EXPECT_EQ(again->entry.id, first->entry.id);
    EXPECT_EQ(again->entry.tacs, (std::set<std::string>{kTac, kOtherTac}));
    EXPECT_EQ(dictionary.assign(kTac, nr("abd"))->entry.radio_capability_id, "12A00000000002");
    // The other format of an entry that has both.
    ASSERT_TRUE(
        dictionary.assign(kTac, {.nr = "n", .eutra = "e", .nr_paging = {}, .eutra_paging = {}})
            .has_value());
    EXPECT_EQ(
        dictionary.assign(kTac, {.nr = {}, .eutra = "e", .nr_paging = {}, .eutra_paging = {}})
            ->entry.id,
        3U);
}

TEST(UcmfDictionary, LastsOverARestart) {
    Kept kept;
    { Dictionary(settings(), kept).assign(kTac, nr(std::string("\0\xFF", 2))); }
    Dictionary dictionary(settings(), kept);
    EXPECT_FALSE(dictionary.version_changed());
    const auto found = dictionary.resolve("12A00000000001");
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->capability.nr, std::string("\0\xFF", 2));
    EXPECT_FALSE(dictionary.assign(kTac, nr(std::string("\0\xFF", 2)))->created);
}

TEST(UcmfDictionary, AnotherVersionIdEndsTheOldIds) {
    Kept kept;
    {
        Dictionary old(settings(1), kept);
        old.assign(kTac, nr("abc"));
        old.add("0000000AB00000000001", {kTac}, nr("def"));
    }
    Dictionary dictionary(settings(2), kept);
    EXPECT_TRUE(dictionary.version_changed());
    EXPECT_EQ(dictionary.resolve("10100000000001").error(), Refusal::OldVersion);
    EXPECT_EQ(dictionary.resolve("10200000000001").error(), Refusal::Unknown);
    EXPECT_TRUE(dictionary.resolve("0000000AB00000000001").has_value()) << "it is the maker's";
    EXPECT_EQ(dictionary.assign(kTac, nr("abc"))->entry.id, 3U) << "a number was used twice";
}

TEST(UcmfDictionary, AModelMayHaveToUseItsManufacturersId) {
    Kept kept;
    {
        Dictionary before(settings(), kept);
        before.assign(kTac, nr("abc"));
        before.assign(kTac, nr("shared"));
        before.assign(kOtherTac, nr("shared"));
    }
    auto now = settings();
    now.manufacturer_tacs = {kTac};
    Dictionary dictionary(now, kept);
    EXPECT_TRUE(dictionary.models_changed());
    EXPECT_EQ(dictionary.assign(kTac, nr("abc")).error(), Refusal::ManufacturersOnly);
    EXPECT_EQ(dictionary.resolve("12A00000000001").error(), Refusal::Unknown);
    EXPECT_EQ(dictionary.resolve("12A00000000002")->tacs, std::set<std::string>{kOtherTac});
}

TEST(UcmfDictionary, RefusesWhatItCannotKeep) {
    Kept kept;
    auto limited = settings();
    limited.most = 1;
    limited.both_formats = true;
    Dictionary dictionary(limited, kept);
    EXPECT_EQ(dictionary.assign(kTac, nr("n")).error(), Refusal::NeedsBothFormats);
    ASSERT_TRUE(
        dictionary.assign(kTac, {.nr = "n", .eutra = "e", .nr_paging = {}, .eutra_paging = {}})
            .has_value());
    EXPECT_FALSE(dictionary.assign(kTac, nr("n"))->created)
        << "one format is enough for a known one";
    EXPECT_EQ(
        dictionary.assign(kTac, {.nr = "m", .eutra = "e", .nr_paging = {}, .eutra_paging = {}})
            .error(),
        Refusal::Full);
}

TEST(UcmfProvisioning, EachIdCountsByItself) {
    Kept kept, also;
    Dictionary dictionary(settings(), kept);
    Provisionings provisionings(dictionary, also, 10);
    const std::string second = "0000000AB00000000002";
    const auto made = provisionings.create({{kMaker, config(kMaker, "abc")}});
    ASSERT_TRUE(std::holds_alternative<Provisionings::Done>(made));

    // One is there already, one is new, one is no ID.
    const auto mixed = provisionings.create({{kMaker, config(kMaker, "abc")},
                                             {second, config(second, "def")},
                                             {"12A00000000001", config("12A00000000001", "x")}});
    ASSERT_TRUE(std::holds_alternative<Provisionings::Done>(mixed));
    const auto& data = std::get<Provisionings::Done>(mixed).racs_data;
    EXPECT_EQ(data.at("racsConfigs").size(), 1U);
    EXPECT_TRUE(data.at("racsConfigs").contains(second));
    std::map<std::string, std::string> reports;
    for (const auto& [key, report] : data.at("racsReports").items()) {
        reports[report.at("racsIds").at(0)] = report.at("failureCode");
    }
    EXPECT_EQ(reports,
              (std::map<std::string, std::string>{{kMaker, "RACS_ID_DUPLICATED"},
                                                  {"12A00000000001", "OTHER_REASON"}}));

    const auto none = provisionings.create({{kMaker, config(kMaker, "abc")}});
    ASSERT_TRUE(std::holds_alternative<Provisionings::NothingDone>(none));
    EXPECT_EQ(
        std::get<Provisionings::NothingDone>(none).reports,
        json::array({{{"racsIds", json::array({kMaker})}, {"failureCode", "RACS_ID_DUPLICATED"}}}));
    EXPECT_EQ(also.all.size(), 2U) << "a resource without an ID";
}

TEST(UcmfProvisioning, ChangesReachTheDictionaryAndLast) {
    Kept kept, also;
    const std::string first = "0000000AB00000000001", second = "0000000AB00000000002";
    std::string id;
    {
        Dictionary dictionary(settings(), kept);
        Provisionings provisionings(dictionary, also, 10);
        id =
            std::get<Provisionings::Done>(provisionings.create({{first, config(first, "abc")}})).id;
        // PATCH: only the models of the first change, the second comes.
        ASSERT_TRUE(std::holds_alternative<Provisionings::Done>(*provisionings.patch(
            id,
            {{first, {{"imeiTacs", json::array({kOtherTac})}}}, {second, config(second, "def")}})));
        EXPECT_EQ(dictionary.resolve(first)->tacs, std::set<std::string>{kOtherTac});
        EXPECT_EQ(dictionary.resolve(first)->capability.nr, ucmf::as_ngap_capability("abc"));
        // null takes one away; the last one stays, DELETE is for that.
        ASSERT_TRUE(std::holds_alternative<Provisionings::Done>(
            *provisionings.patch(id, {{first, nullptr}})));
        EXPECT_FALSE(dictionary.resolve(first).has_value());
        EXPECT_TRUE(std::holds_alternative<Provisionings::NothingDone>(
            *provisionings.patch(id, {{second, nullptr}})));
    }
    Dictionary dictionary(settings(), kept);
    Provisionings provisionings(dictionary, also, 10);
    EXPECT_TRUE(provisionings.get(id)->at("racsConfigs").contains(second));
    // PUT: what is not in it goes.
    ASSERT_TRUE(std::holds_alternative<Provisionings::Done>(
        *provisionings.replace(id, {{first, config(first, "new")}})));
    EXPECT_FALSE(dictionary.resolve(second).has_value());
    EXPECT_TRUE(provisionings.remove(id));
    EXPECT_FALSE(dictionary.resolve(first).has_value());
    EXPECT_FALSE(provisionings.replace("no", {{first, config(first, "x")}}).has_value());
}

TEST(UcmfProvisioning, TheContainerListIsWrappedForNgap) {
    // UERadioAccessCapabilityInformation, unaligned PER (TS 38.331 11.2.2): 0, 000, 0, the length,
    // the octets.
    EXPECT_EQ(ucmf::as_ngap_capability("\xFF"), std::string("\x00\x0F\xF8", 3));
    const auto longer = ucmf::as_ngap_capability(std::string(200, '\0'));
    ASSERT_TRUE(longer.has_value());
    EXPECT_EQ(longer->size(), 203U);
    EXPECT_EQ(longer->substr(0, 3), std::string("\x04\x06\x40", 3)); // 00000 10 00000011001000 ...
    EXPECT_FALSE(ucmf::as_ngap_capability("").has_value());
    EXPECT_FALSE(ucmf::as_ngap_capability(std::string(16384, 'x')).has_value());
}
