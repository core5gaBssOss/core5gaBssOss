// ADR-0920: IMS application servers and event subscriptions at the HSS (TS 23.228 AD.3.2, TS 29.562
// 5.2.2.2.3 and 5.7) with a scripted IMS AS. No processes.

#include "sbi_core/datetime.hpp"

#include <algorithm>

#include "ims_events.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const std::string kSip = "impu-sip:alice@ims.example.org";
const std::string kTel = "impu-tel:+999700000101"; // the same registration set

class ScriptedAs : public sbi_core::ImsAs {
public:
    std::optional<std::vector<Found>> find(const std::string& instance) override {
        return std::vector<Found>{
            {.instance = instance, .root = "https://" + instance, .events = {"ADC_ESTABLISHMENT"}}};
    }
    std::optional<Answer> subscribe(const std::string& root, const json& body) override {
        asked.emplace_back(root, body);
        auto taken = body;
        if (over) {
            taken["imsReportingOptions"]["expiry"] = sbi_core::format_rfc3339(
                std::chrono::system_clock::now() - std::chrono::seconds(1));
        }
        return Answer{.status = 201,
                      .body = {{"imsEventsSubscription", taken}},
                      .location = root + "/nimsas-ee/v1/subscriptions/1"};
    }
    void unsubscribe(const std::string& location) override { ended.push_back(location); }

    std::vector<std::pair<std::string, json>> asked;
    std::vector<std::string> ended;
    bool over = false;
};

class HssImsEvents : public ::testing::Test {
protected:
    hss::ImsStore ims_ =
        hss::ImsStore::create(
            {hss::parse_ims_subscription(
                 {{"privateIdentities",
                   json::array({{{"impi", "phone@ims.example.org"}, {"imsi", "999700000000101"}}})},
                  {"implicitRegistrationSets",
                   json::array(
                       {{{"publicIdentities",
                          json::array({{{"impu", kSip.substr(5)}}, {{"impu", kTel.substr(5)}}})},
                         {"profile", json::object()}}})},
                  {"allowedVisitedNetworks", json::array({"ims.example.org"})},
                  {"scscfSelectionAssistanceInfo",
                   {{"scscfNames", json::array({"sip:scscf1.ims.example.org"})}}}})
                 .value()})
            .value();
    ScriptedAs as_;
    hss::SubscriptionStore subscriptions_{{.max_entries = 10, .max_per_consumer = 10}};
    std::vector<std::pair<std::string, json>> notices_;
    hss::ImsEvents events_{
        ims_, as_, subscriptions_, [this](const std::string& url, const json& b) {
            notices_.emplace_back(url, b);
        }};

    static json subscription() {
        return {{"notifId", "n1"},
                {"notificationURI", "https://nef.test/n"},
                {"subscrImsEvents", {{"1", {{"imsEvent", "ADC_ESTABLISHMENT"}}}}}};
    }
    void registers(const std::string& instance, const std::string& ue = kSip) {
        const auto r = events_.put_as(ue,
                                      instance,
                                      {{"imsasInstanceId", instance},
                                       {"asType", "MMTEL_AS"},
                                       {"deregCallbackUri", "https://" + instance + "/gone"}},
                                      "https://hss.test/x");
        EXPECT_LT(r.status, 300);
        events_.hand_over(ue);
    }
    std::string subscribe(const std::string& ue = kSip) {
        const auto r = events_.subscribe(ue, "nef", subscription(), "https://hss.test/subs");
        EXPECT_EQ(r.status, 201) << r.body;
        const auto at = r.headers.find("location");
        return at == r.headers.end() ? "" : at->second.substr(at->second.rfind('/') + 1);
    }
};

TEST_F(HssImsEvents, ASubscriptionWaitsForTheApplicationServerThatRegisters) {
    const auto id = subscribe();
    EXPECT_TRUE(as_.asked.empty()) << "nobody serves the user yet";
    registers("as-1", kTel); // through the other identity of the set
    ASSERT_EQ(as_.asked.size(), 1U);
    EXPECT_EQ(as_.asked[0].first, "https://as-1");
    EXPECT_EQ(as_.asked[0].second["subscriberId"], kSip.substr(5));
    EXPECT_EQ(as_.asked[0].second["notificationCorrelationId"], "n1");
    EXPECT_EQ(events_.unsubscribe(kSip, id).status, 204);
    EXPECT_EQ(as_.ended.size(), 1U);
}

TEST_F(HssImsEvents, AnotherApplicationServerTakesTheSubscriptionAndTheOldOneLosesIt) {
    subscribe();
    registers("as-1");
    registers("as-2");
    ASSERT_EQ(notices_.size(), 1U);
    EXPECT_EQ(notices_[0].first, "https://as-1/gone");
    EXPECT_EQ(as_.asked.back().first, "https://as-2");
    EXPECT_EQ(as_.ended, std::vector<std::string>{"https://as-1/nimsas-ee/v1/subscriptions/1"});
    as_.ended.clear();
    registers("as-2");
    EXPECT_TRUE(as_.ended.empty()) << "it registered again: the subscription stays";
}

TEST_F(HssImsEvents, ASubscriptionThatMadeItsLastReportIsNotHandedOverAgain) {
    subscribe();
    registers("as-1");
    as_.over = true;
    registers("as-1");
    EXPECT_TRUE(subscriptions_.of_ue(kSip).empty());
    as_.over = false;
    const auto before = as_.asked.size();
    registers("as-2");
    EXPECT_EQ(as_.asked.size(), before);
}

TEST_F(HssImsEvents, AnExpiredSubscriptionIsNotHandedOver) {
    auto body = subscription();
    body["imsReportingOptions"]["expiry"] = "2020-01-01T00:00:00Z";
    EXPECT_EQ(events_.subscribe(kSip, "nef", body, "https://hss.test/subs").status, 201);
    registers("as-1");
    EXPECT_TRUE(as_.asked.empty());
    EXPECT_TRUE(subscriptions_.of_ue(kSip).empty());
}

TEST_F(HssImsEvents, EventsTheServerDoesNotDetectAreRefused) {
    registers("as-1");
    auto body = subscription();
    body["subscrImsEvents"]["1"]["imsEvent"] = "BDC_RELEASE";
    EXPECT_EQ(events_.subscribe(kSip, "nef", body, "https://hss.test/subs").status, 403);
    EXPECT_EQ(events_.subscribe("impu-sip:no@x.test", "nef", body, "u").status, 404);
    EXPECT_EQ(events_.subscribe("impi-phone", "nef", body, "u").status, 404);
}

} // namespace
