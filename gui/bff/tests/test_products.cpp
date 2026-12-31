// ADR-1043: a product of the operator screens and what the catalogue makes of it.
#include <fstream>

#include "products.hpp"

#include <gtest/gtest.h>

using namespace oam_gui_bff;
using nlohmann::json;

namespace {

json product() {
    return json::parse(R"({
        "name": "City drone", "segment": "enterprise", "speedProfile": "gold",
        "term": {"amount": 30, "unit": "day", "price": 99},
        "prices": [
            {"name": "in town", "services": [10], "amount": 1, "unit": "GB", "price": 2.5,
             "when": [{"parameter": "PDUSession.**.tac", "test": "startsWith", "value": "00a"},
                      {"parameter": "fact.slice-load", "test": "between", "value": [10, 30]},
                      {"parameter": "sNSSAI", "test": "isNot", "value": {"sst": 1}},
                      {"parameter": "ratType", "test": "is", "value": ["NR", "WLAN"]},
                      {"parameter": "easid", "test": "isMissing"}],
             "included": {"name": "data", "amount": 20, "unit": "GB", "then": "stop"}},
            {"name": "flight", "services": [82, 83], "amount": 1, "unit": "UNIT", "price": 5,
             "chargedIf": {"fact": "arrived", "test": "is", "value": true, "otherwisePercent": 10},
             "refuseIf": {"fact": "strange", "test": "isNot", "value": false, "message": "Call us"},
             "share": {"percent": 20, "to": "imsi-999700000000009"}}]})");
}

// The offering and its prices as the catalogue gives them back.
json there_and_back(const json& one) {
    std::vector<std::string> ids;
    json stored = json::array();
    for (auto price : product_prices(one)) {
        ids.push_back("p" + std::to_string(ids.size()));
        price["id"] = ids.back();
        stored.push_back(price);
    }
    return product_of(product_offering(one, ids), stored);
}

json rule(const json& price, const std::string& name) {
    for (const auto& one : price.at("prodSpecCharValueUse")) {
        if (one.at("name") == name) {
            return one.at("productSpecCharacteristicValue")[0].at("value");
        }
    }
    return nullptr;
}

} // namespace

TEST(Products, AProductBecomesPricesWithTheRulesOfTheChf) {
    ASSERT_EQ(check_product(product()), std::vector<std::string>{});
    const auto prices = product_prices(product());
    ASSERT_EQ(prices.size(), 3U) << "two for its use, one paid once";
    EXPECT_EQ(prices[0].at("name"), "City drone: in town");
    EXPECT_EQ(prices[0].at("unitOfMeasure"), json({{"amount", 1}, {"units", "GB"}}));
    EXPECT_EQ(rule(prices[0], "ratingGroup"), 10);
    EXPECT_EQ(rule(prices[1], "ratingGroup"), json({82, 83}));
    EXPECT_EQ(rule(prices[0], "chargingScope"), json::parse(R"({
        "PDUSession.**.tac": {"prefix": "00a"}, "fact.slice-load": {"min": 10, "max": 30},
        "sNSSAI": {"not": {"sst": 1}}, "ratType": ["NR", "WLAN"], "easid": {"exists": false}})"));
    EXPECT_EQ(rule(prices[1], "chargedIf"),
              json::parse(R"({"fact": "arrived", "is": true, "otherwisePercent": 10})"));
    EXPECT_EQ(rule(prices[1], "refuseIf"),
              json::parse(R"({"fact": "strange", "isNot": false, "message": "Call us"})"));
    EXPECT_EQ(prices[2].at("priceType"), "oneTime");
    EXPECT_EQ(prices[2].at("price"), json::parse(R"({"unit": "EUR", "value": 99})"));

    const auto offering = product_offering(product(), {"1", "2", "3"});
    EXPECT_EQ(offering.at("productOfferingPrice"),
              json::parse(R"([{"id": "1"}, {"id": "2"}, {"id": "3"}])"));
    EXPECT_EQ(offering.at("marketSegment"), json::parse(R"([{"id": "enterprise"}])"));
    EXPECT_EQ(offering.at("serviceCandidate"), json::parse(R"({"id": "gold"})"));
}

TEST(Products, ItIsShownAsItWasEntered) {
    auto shown = there_and_back(product());
    EXPECT_EQ(shown.at("currency"), "EUR");
    EXPECT_EQ(shown.at("sellable"), true);
    shown.erase("currency");
    shown.erase("sellable");
    auto entered = product();
    const auto by_name = [](json& one) { // the catalogue keeps a scope as an object
        auto& when = one.at("prices")[0].at("when");
        std::sort(when.begin(), when.end(), [](const json& a, const json& b) {
            return a.at("parameter") < b.at("parameter");
        });
    };
    by_name(shown);
    by_name(entered);
    EXPECT_EQ(shown, entered);
}

TEST(Products, WhatTheScreenCannotShowIsNamed) {
    json price = product_prices(product())[0];
    price["id"] = "1";
    price["prodSpecCharValueUse"].push_back(json::parse(
        R"({"name": "ofAnotherTool", "productSpecCharacteristicValue": [{"value": 1}]})"));
    const auto shown = product_of(product_offering(product(), {"1", "2"}), json::array({price}));
    EXPECT_EQ(shown.at("notShown"),
              json({"a price that is not in the catalogue", "ofAnotherTool"}));
}

TEST(Products, WhatTheChfWouldNotUnderstandIsRefused) {
    const auto wrong = [](const char* change) {
        auto one = product();
        one.merge_patch(json::parse(change));
        return !check_product(one).empty();
    };
    const auto wrong_price = [](const char* change) {
        auto one = product();
        one["prices"][0].merge_patch(json::parse(change));
        return !check_product(one).empty();
    };
    EXPECT_FALSE(wrong("{}"));
    EXPECT_TRUE(wrong(R"({"term": null})")) << "an included amount has to end";
    EXPECT_TRUE(wrong(R"({"prices": []})"));
    EXPECT_TRUE(wrong(R"({"discount": 5})"));
    EXPECT_TRUE(wrong_price(R"({"price": -1})"));
    EXPECT_TRUE(wrong_price(R"({"unit": "TB"})"));
    EXPECT_TRUE(wrong_price(R"({"unit": "MIN"})")) << "the included amount is data";
    EXPECT_TRUE(wrong_price(R"({"unitsPerGrant": 5})")) << "not a price by time";
    EXPECT_TRUE(wrong_price(R"({"unitPooling": {"octetsPerSecond": 5}})"));
    for (const auto* when : {R"([{"parameter": "a", "test": "atLeast", "value": "5"}])",
                             R"([{"parameter": "a", "test": "between", "value": [5, 1]}])",
                             R"([{"parameter": "a", "test": "startsWith", "value": 5}])",
                             R"([{"parameter": "a", "test": "is"}])",
                             R"([{"parameter": "a", "test": "isThere", "value": 1}])",
                             R"([{"parameter": "a", "test": "like", "value": 1}])",
                             R"([{"parameter": "a", "test": "is", "value": 1},
                                 {"parameter": "a", "test": "is", "value": 2}])"}) {
        EXPECT_TRUE(wrong_price((R"({"when": )" + std::string(when) + "}").c_str())) << when;
    }
}

// The ready products of the screen: the ideas and packages of docs/PRODUCT_IDEAS.md and
// docs/PRODUCT_PACKAGES.md.
TEST(Products, EveryTemplateIsAProductThatCanBeProposed) {
    std::ifstream file(PRODUCT_TEMPLATES_PATH);
    const auto templates = json::parse(file).at("templates");
    ASSERT_GE(templates.size(), 108U);
    for (const auto& one : templates) {
        if (!one.contains("product")) {
            continue; // a purse
        }
        auto errors = check_product(one.at("product"));
        std::erase_if(errors,
                      [](const auto& e) { return e.find("share.to:") != std::string::npos; });
        EXPECT_EQ(errors, std::vector<std::string>{}) << one.at("name");
        EXPECT_FALSE(there_and_back(one.at("product")).contains("notShown")) << one.at("name");
    }
}
