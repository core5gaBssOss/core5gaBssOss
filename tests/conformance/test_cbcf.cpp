// ADR-0910: the CBCF (TS 23.041 9A): the text of a warning, its serial numbers and its life, and
// the NGAP messages that carry it.

#include <chrono>
#include <map>
#include <string>

#include "../integration/warning_answers.hpp"
#include "page_coding.hpp"
#include "warnings.hpp"

#include <gtest/gtest.h>

namespace {

using cbcf::pages_of;
using cbcf::Warnings;
using nlohmann::json;
using std::chrono::seconds;
namespace warning = ngap::warning;
using Bytes = std::vector<std::uint8_t>;

const auto kNow = cbcf::Clock::time_point(seconds(1798286400)); // 2026-12-26T12:00:00Z

class Kept : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override { all[key] = value; }
    void remove(const std::string& key) override { all.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {all.begin(), all.end()};
    }
    std::map<std::string, std::string> all;
};

json request(const std::string& text = "Test") {
    return {{"messageIdentifier", 4380}, {"text", text}, {"repetitionSeconds", 60}};
}

// The septets of a page, by TS 23.038 6.1.2.2 read the other way.
Bytes septets(const Bytes& contents, std::size_t page) {
    const auto at = 1 + page * 83;
    const std::size_t octets = contents.at(at + 82);
    Bytes out;
    for (std::size_t i = 0; (i + 1) * 7 <= octets * 8; ++i) {
        unsigned value = 0;
        for (std::size_t bit = 0; bit < 7; ++bit) {
            const auto n = i * 7 + bit;
            value |= ((contents[at + n / 8] >> (n % 8)) & 1U) << bit;
        }
        out.push_back(static_cast<std::uint8_t>(value));
    }
    return out;
}

} // namespace

TEST(CbcfPages, ATextOfTheGsmAlphabetIsPackedSeptets) {
    const auto pages = pages_of("hellohello", "en").value();
    EXPECT_EQ(pages.coding, 0x01);
    ASSERT_EQ(pages.contents.size(), 1U + 83U);
    EXPECT_EQ(pages.contents[0], 1);
    // The well-known coding of "hellohello".
    const Bytes known{0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
    EXPECT_TRUE(std::equal(known.begin(), known.end(), pages.contents.begin() + 1));
    EXPECT_EQ(pages.contents[83], 9) << "the useful octets";
    EXPECT_EQ(pages_of("a", "").value().coding, 0x0F);
}

TEST(CbcfPages, CharactersOfTheExtensionTableAndPadding) {
    const auto pages = pages_of("€[é", "").value();
    EXPECT_EQ(septets(pages.contents, 0), (Bytes{0x1B, 0x65, 0x1B, 0x3C, 0x05}));
    // Seven characters leave seven bits: a carriage return, or phones show an "@".
    EXPECT_EQ(septets(pages_of("abcdefg", "").value().contents, 0).back(), 0x0D);
}

TEST(CbcfPages, PagesHold93CharactersAndDoNotCutOne) {
    const auto two = pages_of(std::string(94, 'x'), "").value();
    EXPECT_EQ(two.contents[0], 2);
    EXPECT_EQ(septets(two.contents, 0).size(), 93U);
    EXPECT_EQ(septets(two.contents, 1), Bytes{'x'});
    const auto cut = pages_of(std::string(92, 'x') + "€", "").value();
    EXPECT_EQ(septets(cut.contents, 0).size(), 92U);
    EXPECT_EQ(septets(cut.contents, 1), (Bytes{0x1B, 0x65}));
    EXPECT_TRUE(pages_of(std::string(15 * 93, 'x'), "").has_value());
    EXPECT_FALSE(pages_of(std::string(15 * 93 + 1, 'x'), "").has_value());
}

TEST(CbcfPages, OtherAlphabetsAreUcs2) {
    const auto pages = pages_of("تحذير", "ar").value();
    EXPECT_EQ(pages.coding, 0x11);
    EXPECT_EQ(pages.contents[83], 2 + 10);
    // "ar" in two septets, then U+062A.
    EXPECT_EQ(Bytes(pages.contents.begin() + 1, pages.contents.begin() + 5),
              (Bytes{0x61, 0x39, 0x06, 0x2A}));
    EXPECT_EQ(pages_of("تحذير", "").value().coding, 0x48);
    EXPECT_EQ(pages_of("Pozor", "cs").value().coding, 0x10) << "no code of its own in group 0000";
    EXPECT_FALSE(pages_of("\xF0\x9F\x94\xA5", "").has_value()) << "outside UCS2";
    EXPECT_FALSE(pages_of("\xC3", "").has_value());
    EXPECT_FALSE(pages_of("\xC0\x80", "").has_value());
    EXPECT_FALSE(pages_of("a", "eng").has_value());
    EXPECT_FALSE(pages_of("", "").has_value());
}

TEST(CbcfNgap, AWarningAndItsCancelAreReadBack) {
    warning::WriteReplace w;
    w.message_id = 4370;
    w.serial = 0x4012;
    w.repetition_seconds = 131071;
    w.broadcasts = 65535;
    w.etws_type = 0x0580;
    w.concurrent = true;
    const auto pages = pages_of("Test", "en").value();
    w.coding = pages.coding;
    w.contents = pages.contents;
    for (const warning::Area& area :
         {warning::Area{},
          warning::Area{std::vector<warning::Tai>{{{"999", "70"}, 1}, {{"310", "410"}, 0xFFFFFF}}},
          warning::Area{std::vector<warning::Cell>{{{"999", "70"}, 0xFFFFFFFFF}}},
          warning::Area{std::vector<warning::EmergencyArea>{{5}}}}) {
        w.area = area;
        for (const auto& [bytes, procedure] :
             {std::pair{warning::encode(w), warning::kWriteReplace},
              std::pair{warning::encode_cancel(4370, 0x4012, area), warning::kPwsCancel}}) {
            const auto read = warning::read(bytes);
            ASSERT_TRUE(read.has_value());
            EXPECT_EQ(read->procedure, procedure);
            EXPECT_TRUE(read->request);
            EXPECT_EQ(read->message_id, 4370);
            EXPECT_EQ(read->serial, 0x4012);
        }
    }
    w.area = std::vector<warning::Tai>{};
    EXPECT_TRUE(warning::encode(w).empty()) << "an empty list is not all cells";
    w.area = std::vector<warning::Tai>{{{"999", "7"}, 1}};
    EXPECT_TRUE(warning::encode(w).empty());
    EXPECT_FALSE(warning::read({}).has_value());
    EXPECT_FALSE(warning::read({0x00, 0x33, 0x00, 0x01}).has_value());
}

TEST(CbcfNgap, WhatGnbsSay) {
    const auto done =
        warning::read(nf_test::warning_answer(warning::kWriteReplace, 4370, 0x4010, {7, 8}));
    ASSERT_TRUE(done.has_value());
    EXPECT_FALSE(done->request);
    EXPECT_TRUE(done->has_area_list);
    ASSERT_EQ(done->cells.size(), 2U);
    EXPECT_EQ(done->cells[1], (warning::Cell{{"999", "70"}, 8}));
    EXPECT_FALSE(
        warning::read(nf_test::warning_answer(warning::kWriteReplace, 4370, 1, {}))->has_area_list);
    const auto cancelled =
        warning::read(nf_test::warning_answer(warning::kPwsCancel, 4370, 0x4010, {7}));
    ASSERT_TRUE(cancelled.has_value());
    EXPECT_EQ(cancelled->procedure, warning::kPwsCancel);
    EXPECT_EQ(cancelled->cells.size(), 1U);
    const auto restart = warning::read(nf_test::warning_restart(0x910, {7}));
    ASSERT_TRUE(restart.has_value());
    EXPECT_EQ(restart->procedure, warning::kPwsRestart);
    EXPECT_EQ(restart->gnb, (warning::GnbId{{"999", "70"}, 0x910, 32}));
    EXPECT_EQ(restart->cells.size(), 1U);
}

TEST(CbcfWarnings, SerialNumbersAreNotUsedTwiceInADay) {
    Kept state;
    Warnings warnings(state, 5000);
    const auto first = warnings.create(request(), "cbe", kNow).value();
    EXPECT_EQ(first.at("serialNumber"), 0x4000) << "PLMN wide, code 0, update 0";
    EXPECT_EQ(warnings.create(request(), "cbe", kNow)->at("serialNumber"), 0x4010);
    auto other = request();
    other["messageIdentifier"] = 4370;
    other["scope"] = "CELL";
    EXPECT_EQ(warnings.create(other, "cbe", kNow)->at("serialNumber"), 0xC000);
    ASSERT_TRUE(warnings.cancel(first.at("id"), kNow));
    EXPECT_EQ(warnings.create(request(), "cbe", kNow + seconds(86399))->at("serialNumber"), 0x4020);
    EXPECT_EQ(warnings.create(request(), "cbe", kNow + seconds(86400))->at("serialNumber"), 0x4000);
    for (int i = 0; i < 1021; ++i) {
        ASSERT_TRUE(warnings.create(request(), "cbe", kNow + seconds(86400)).has_value());
    }
    EXPECT_EQ(warnings.create(request(), "cbe", kNow + seconds(86400)).error().status, 503);
}

TEST(CbcfWarnings, AnUpdateIsSentBeforeTheOldTextIsCancelled) {
    Kept state;
    Warnings warnings(state, 10);
    auto with_area = request();
    with_area["area"] = {
        {"trackingAreas",
         json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}})}};
    const std::string id = warnings.create(with_area, "cbe", kNow)->at("id");
    auto orders = warnings.orders("a", kNow);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_TRUE(orders[0].message.concurrent) << "it leaves the other warnings on air";
    warnings.delivered("a", orders[0]);
    EXPECT_TRUE(warnings.orders("a", kNow).empty());
    EXPECT_EQ(warnings.orders("b", kNow).size(), 1U) << "another AMF does not have it";

    EXPECT_EQ(warnings.replace(id, request("New"), "cbe", kNow)->at("serialNumber"), 0x4001);
    orders = warnings.orders("a", kNow);
    ASSERT_EQ(orders.size(), 2U);
    EXPECT_FALSE(orders[0].cancel);
    EXPECT_EQ(orders[0].message.serial, 0x4001);
    EXPECT_TRUE(orders[1].cancel);
    EXPECT_EQ(orders[1].message.serial, 0x4000);
    EXPECT_EQ(orders[1].message.area, warnings.orders("b", kNow)[1].message.area);
    EXPECT_TRUE(std::holds_alternative<std::vector<warning::Tai>>(orders[1].message.area));
    // The one of before was delivered late: the new one still has to go.
    auto old = orders[0];
    old.message.serial = 0x4000;
    warnings.delivered("a", old);
    EXPECT_EQ(warnings.orders("a", kNow).size(), 2U);

    // The update number comes round: what is on air is never cancelled.
    for (int i = 0; i < 16; ++i) {
        ASSERT_TRUE(warnings.replace(id, request(), "cbe", kNow).has_value());
    }
    for (const auto& order : warnings.orders("a", kNow)) {
        EXPECT_NE(order.cancel, order.message.serial == 0x4001);
    }
    auto another = request();
    another["messageIdentifier"] = 4370;
    EXPECT_EQ(warnings.replace(id, another, "cbe", kNow).error().status, 400);
    EXPECT_EQ(warnings.replace("x", request(), "cbe", kNow).error().status, 404);
    ASSERT_TRUE(warnings.cancel(id, kNow));
    EXPECT_EQ(warnings.replace(id, request(), "cbe", kNow).error().status, 409);
    EXPECT_FALSE(warnings.cancel("x", kNow));
}

TEST(CbcfWarnings, AWarningEndsByItselfAlsoAfterARestart) {
    Kept state;
    std::string id;
    {
        Warnings warnings(state, 10);
        auto r = request();
        r["endsAt"] = "2026-12-26T12:10:00Z";
        r["broadcasts"] = 100;
        id = warnings.create(r, "cbe", kNow)->at("id");
        EXPECT_EQ(warnings.next_end(), kNow + seconds(600));
    }
    Warnings warnings(state, 10);
    EXPECT_EQ(warnings.next_end(), kNow + seconds(600));
    const auto on_air = warnings.on_air(kNow + seconds(300));
    ASSERT_EQ(on_air.size(), 1U);
    EXPECT_EQ(on_air[0].message.broadcasts, 95) << "for a gNB that starts again";
    EXPECT_TRUE(warnings.on_air(kNow + seconds(600)).empty());
    const auto orders = warnings.orders("a", kNow + seconds(600));
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_TRUE(orders[0].cancel);
    EXPECT_EQ(warnings.get(id, kNow + seconds(600))->at("state"), "ENDED");
    Warnings again(state, 10);
    EXPECT_EQ(again.orders("a", kNow + seconds(700)).size(), 1U);
    EXPECT_FALSE(again.get(id, kNow + seconds(600 + 86400)).has_value());
    EXPECT_TRUE(state.all.empty());

    auto few = request();
    few["broadcasts"] = 3;
    ASSERT_TRUE(again.create(few, "cbe", kNow).has_value());
    EXPECT_EQ(again.next_end(), kNow + seconds(180));
}

TEST(CbcfWarnings, TheCellsThatBroadcast) {
    Kept state;
    Warnings warnings(state, 10);
    const std::string id = warnings.create(request(), "cbe", kNow)->at("id");
    const auto answer = [&](long procedure, const std::vector<std::uint64_t>& cells) {
        warnings.answered(
            warning::read(nf_test::warning_answer(procedure, 4380, 0x4000, cells)).value(),
            nullptr);
    };
    answer(warning::kWriteReplace, {1, 2, 3});
    answer(warning::kWriteReplace, {3});
    auto shown = warnings.get(id, kNow).value();
    ASSERT_EQ(shown.at("broadcastingCells").size(), 3U);
    EXPECT_EQ(shown.at("broadcastingCells")[0].at("nrCellId"), "000000001");
    warnings.lost({{{"999", "70"}, 2}});
    answer(warning::kPwsCancel, {1});
    shown = warnings.get(id, kNow).value();
    ASSERT_EQ(shown.at("broadcastingCells").size(), 1U);
    EXPECT_EQ(shown.at("broadcastingCells")[0].at("nrCellId"), "000000003");
}

TEST(CbcfWarnings, WrongRequestsAreRefusedAndNamed) {
    const auto refused = [](const char* name, const json& value) {
        auto r = request();
        r[name] = value;
        const auto made = cbcf::message_of(r);
        return made.has_value() ? std::string("accepted") : made.error().attribute;
    };
    EXPECT_EQ(refused("messageIdentifier", 4351), "messageIdentifier");
    EXPECT_EQ(refused("messageIdentifier", 6400), "messageIdentifier");
    EXPECT_EQ(refused("scope", "WORLD"), "scope");
    EXPECT_EQ(refused("repetitionSeconds", 0), "repetitionSeconds");
    EXPECT_EQ(refused("repetitionSeconds", 131072), "repetitionSeconds");
    EXPECT_EQ(refused("broadcasts", -1), "broadcasts");
    EXPECT_EQ(refused("endsAt", "tomorrow"), "endsAt");
    EXPECT_EQ(refused("etws", {{"type", "FLOOD"}}), "etws");
    EXPECT_EQ(refused("trackingAreas", json::array()), "trackingAreas") << "not all cells";
    for (const json& area : {json::object(),
                             json{{"trackingAreas", json::array()}},
                             json{{"cells", json::array({"1"})}},
                             json{{"emergencyAreas", json::array({"1"})}},
                             json{{"countries", json::array({"AE"})}},
                             json("all")}) {
        EXPECT_EQ(refused("area", area), "area") << area;
    }
    EXPECT_FALSE(cbcf::message_of(json::array()).has_value());
    EXPECT_FALSE(
        cbcf::message_of({{"messageIdentifier", 4380}, {"repetitionSeconds", 1}}).has_value())
        << "neither a text nor ETWS";
    auto etws = request();
    etws.erase("text");
    etws["etws"] = {{"type", "TSUNAMI"}, {"emergencyUserAlert", true}, {"popup", true}};
    EXPECT_EQ(cbcf::message_of(etws)->etws_type, 0x0380);
    etws["etws"]["type"] = "EARTHQUAKE";
    EXPECT_EQ(cbcf::message_of(etws)->etws_type, 0x0180);
}
