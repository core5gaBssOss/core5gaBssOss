// ADR-0897: what the NEF tells the CHF about an API call (TS 32.254 6.2a.1.2.1, 6.3.1.4).

#include "exposure_charging/exposure_charging.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

sbi_core::http2::Request call(const std::string& body) {
    sbi_core::http2::Request req;
    req.method = "POST";
    req.path = "/3gpp-monitoring-event/v1/af-1/subscriptions";
    req.path_params = {{"scsAsId", "af-1"}};
    req.token_sub = "consumer-1";
    req.body = body;
    return req;
}
const std::string kRoute = "/3gpp-monitoring-event/v1/{scsAsId}/subscriptions";

TEST(ExposureCharging, TheRequestNamesTheAfTheApiAndThePhone) {
    const auto event =
        exposure_charging::invocation_of(call(R"({"msisdn":"99970000001"})"), kRoute);
    ASSERT_TRUE(event.has_value());
    const auto request = exposure_charging::charging_request(*event, "nef-1", 44, 201);
    EXPECT_EQ(request.at("subscriberIdentifier"), "af-1");
    EXPECT_EQ(request.at("nfConsumerIdentification").at("nodeFunctionality"), "NEF");
    EXPECT_EQ(request.at("oneTimeEventType"), "PEC");
    const auto& info = request.at("nEFChargingInformation");
    EXPECT_EQ(info.at("aPIName"), "3gpp-monitoring-event");
    EXPECT_EQ(info.at("aPIDirection"), "INVOCATION");
    EXPECT_EQ(info.at("aPIResultCode"), 201);
    EXPECT_EQ(info.at("aPIOperation"), json({{"name", "POST"}, {"description", kRoute}}));
    EXPECT_EQ(info.at("externalIndividualIdentifier"), "msisdn-99970000001");
    const auto& usage = request.at("multipleUnitUsage").at(0);
    EXPECT_EQ(usage.at("ratingGroup"), 44);
    EXPECT_EQ(usage.at("usedUnitContainer").at(0).at("serviceSpecificUnits"), 1);
}

TEST(ExposureCharging, AFailedCallCountsNoUnitAndAQuestionAsksForOne) {
    const auto event = exposure_charging::invocation_of(call("{}"), kRoute);
    ASSERT_TRUE(event.has_value());
    const auto failed = exposure_charging::charging_request(*event, "nef-1", 44, 404);
    EXPECT_EQ(failed.at("multipleUnitUsage")
                  .at(0)
                  .at("usedUnitContainer")
                  .at(0)
                  .at("serviceSpecificUnits"),
              0);
    const auto asked = exposure_charging::charging_request(*event, "nef-1", 44, std::nullopt);
    EXPECT_EQ(asked.at("oneTimeEventType"), "IEC");
    EXPECT_FALSE(asked.at("nEFChargingInformation").contains("aPIResultCode"));
    EXPECT_EQ(asked.at("multipleUnitUsage").at(0).at("requestedUnit").at("serviceSpecificUnits"),
              1);
    EXPECT_FALSE(
        exposure_charging::charging_request(*event, "nef-1", 0, 200).contains("multipleUnitUsage"));
}

TEST(ExposureCharging, IdentifiersGetTheFormOfTs29571) {
    const auto user = [](const std::string& body) {
        return exposure_charging::invocation_of(call(body), kRoute)->user;
    };
    EXPECT_EQ(user(R"({"externalId":"a@b"})"),
              json({{"externalIndividualIdentifier", "extid-a@b"}}));
    EXPECT_EQ(user(R"({"gpsi":"msisdn-1"})"), json({{"externalIndividualIdentifier", "msisdn-1"}}));
    EXPECT_EQ(user(R"({"externalGroupId":"g@b"})"),
              json({{"externalGroupIdentifier", "extgroupid-g@b"}}));
    const auto message = exposure_charging::invocation_of( // ADR-1103
        call(R"({"extGroupId":"g@b","afId":"power"})"),
        "/3gpp-mbs-group-msg/v1/deliveries");
    EXPECT_EQ(message->user, json({{"externalGroupIdentifier", "extgroupid-g@b"}}));
    EXPECT_EQ(message->af_id, "power");
    EXPECT_TRUE(user("not json").empty());
    EXPECT_TRUE(user(R"({"msisdn":5})").empty());
}

TEST(ExposureCharging, OnlyNorthboundApisCount) {
    EXPECT_FALSE(
        exposure_charging::invocation_of(call("{}"), "/nnef-eventexposure/v1/subscriptions")
            .has_value());
    EXPECT_FALSE(exposure_charging::invocation_of(call("{}"), "/nnef-callback/v1/x").has_value());
    EXPECT_EQ(
        exposure_charging::invocation_of(call("{}"), "/uae-ntz/v1/configurations", "/uae-")->api,
        "uae-ntz");
    auto nameless = call("{}");
    nameless.path_params.clear();
    EXPECT_EQ(exposure_charging::invocation_of(nameless, "/3gpp-ueid/v1/retrieve")->af_id,
              "consumer-1");
}

TEST(ExposureCharging, AnApiAndItsNotificationsHavePricesOfTheirOwn) {
    const auto settings = exposure_charging::parse_exposure_charging(
        {{"enabled", true},
         {"chf_base_url", "https://chf:7784"},
         {"rating_group", 9},
         {"rating_groups", {{"3gpp-mbs-session", 29}, {"3gpp-mbs-session:NOTIFICATION", 30}}}});
    ASSERT_TRUE(settings.has_value()) << settings.error();
    EXPECT_EQ(settings->rating_group_of("3gpp-mbs-session", "INVOCATION"), 29);
    EXPECT_EQ(settings->rating_group_of("3gpp-mbs-session", "NOTIFICATION"), 30);
    EXPECT_EQ(settings->rating_group_of("3gpp-mbs-tmgi", "NOTIFICATION"), 9);
}

TEST(ExposureCharging, AWrongSettingIsRefused) {
    EXPECT_FALSE(exposure_charging::parse_exposure_charging(json::object())->enabled);
    const json good{{"enabled", true},
                    {"chf_base_url", "https://chf:7784"},
                    {"mode", "IEC"},
                    {"no_answer", "allow"},
                    {"rating_group", 44},
                    {"rating_groups", {{"3gpp-aiot", 45}}}};
    const auto parsed = exposure_charging::parse_exposure_charging(good);
    ASSERT_TRUE(parsed.has_value()) << parsed.error();
    EXPECT_TRUE(parsed->ask_first);
    EXPECT_TRUE(parsed->serve_without_answer);
    for (const json& change : {json{{"mode", "ECUR"}},
                               json{{"no_answer", "maybe"}},
                               json{{"rating_group", 0}},
                               json{{"rating_group", -1}},
                               json{{"rating_groups", {{"3gpp-aiot", 0}}}},
                               json{{"chf_base_url", ""}},
                               json{{"charge", {"BOTH"}}},
                               json{{"timeout_ms", 0}},
                               json{{"apis", "all"}},
                               json{{"only_results", "all"}},
                               json{{"unknown", 1}}}) {
        auto wrong = good;
        wrong.update(change);
        EXPECT_FALSE(exposure_charging::parse_exposure_charging(wrong).has_value()) << wrong;
    }
}

TEST(ExposureCharging, AnAfIdentifierBelongsToItsCallers) {
    const auto functions = exposure_charging::parse_application_functions(
        {{"Consumer-1", {"af-1", "af-2"}}, {"other", {"af-3"}}});
    ASSERT_TRUE(functions.has_value()) << functions.error();
    auto req = call("{}");
    EXPECT_TRUE(exposure_charging::may_act_as(*functions, req, kRoute));
    req.path_params["scsAsId"] = "af-3";
    EXPECT_FALSE(exposure_charging::may_act_as(*functions, req, kRoute));
    EXPECT_TRUE(exposure_charging::may_act_as({}, req, kRoute))
        << "not checked without the setting";
    EXPECT_TRUE(exposure_charging::may_act_as(
        *functions, req, "/nnef-callback/v1/monitoring-notify/{afId}/{id}"));
    req.token_sub.clear();
    EXPECT_FALSE(exposure_charging::may_act_as(*functions, req, kRoute))
        << "a caller without a token";
    EXPECT_FALSE(exposure_charging::parse_application_functions({{"a", "af-1"}}).has_value());

    // Ambient IoT has it in the body (ADR-0981).
    auto tags = call(R"({"afId":"af-3"})");
    tags.path_params.clear();
    EXPECT_FALSE(exposure_charging::may_act_as(*functions, tags, "/3gpp-aiot/v1/request-inv"));
    EXPECT_EQ(exposure_charging::invocation_of(tags, "/3gpp-aiot/v1/request-inv")->af_id, "af-3");
    tags.body = R"({"afId":"af-2"})";
    EXPECT_TRUE(exposure_charging::may_act_as(*functions, tags, "/3gpp-aiot/v1/request-inv"));
}

} // namespace
