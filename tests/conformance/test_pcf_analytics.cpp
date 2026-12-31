// ADR-0885: what the PCF does with the NWDAF's ABNORMAL_BEHAVIOUR (TS 23.503 6.1.1.3, TS 29.520).
#include "../../nfs/pcf/src/analytics.hpp"

#include <gtest/gtest.h>

using namespace std::chrono_literals;
using nlohmann::json;
namespace analytics = pcf::analytics;

namespace {
json config(int hold = 1) {
    return {{"analytics_actions",
             {{{"excepId", "UNEXPECTED_LARGE_RATE_FLOW"},
               {"minLevel", 5},
               {"minConfidence", 70},
               {"dnns", {"internet"}},
               {"holdSeconds", hold},
               {"maxSessionAmbr", {{"uplink", "5 Mbps"}, {"downlink", "5 Mbps"}}}}}}};
}

json rules(const char* up = "200 Mbps", const char* down = "1 Mbps") {
    return {{"default",
             {{"sessRuleId", "default"}, {"authSessAmbr", {{"uplink", up}, {"downlink", down}}}}}};
}

struct Pcf {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<json> subscriptions;
    std::string last_method;
    json last_body;
    std::vector<std::pair<std::string, json>> pushed;
    bool nwdaf_up = true;
    bool smf_up = true;
    json own = rules();
    analytics::Service service;

    explicit Pcf(const json& c = config())
        : service(
              *analytics::parse(c),
              {.nwdaf_base_url = "https://nwdaf",
               .notification_uri = "https://pcf/n",
               .resync = 100ms,
               .retry = 20ms},
              [this](const sbi_core::http2::ClientRequest& req)
                  -> tl::expected<sbi_core::http2::ClientResponse, std::string> {
                  const std::lock_guard lock(mutex);
                  if (!nwdaf_up) {
                      return tl::make_unexpected("connection refused");
                  }
                  sbi_core::http2::ClientResponse resp;
                  resp.status = req.method == "POST" ? 201 : 204;
                  last_method = req.method;
                  last_body = json::parse(req.body, nullptr, false);
                  if (req.method == "POST") {
                      resp.headers.emplace("location", "/nnwdaf-eventssubscription/v1/x/1");
                      subscriptions.push_back(json::parse(req.body));
                  }
                  changed.notify_all();
                  return resp;
              },
              [](const std::string& supi, const std::string& dnn) {
                  return supi == "imsi-1" && dnn == "internet"
                             ? std::vector<std::string>{"smpolicy-1"}
                             : std::vector<std::string>{};
              },
              [this](const std::string&) {
                  const std::lock_guard lock(mutex);
                  return std::optional(own);
              },
              [this](const std::string& id, const json& sess_rules) {
                  const std::lock_guard lock(mutex);
                  if (!smf_up) {
                      return false;
                  }
                  pushed.emplace_back(id, sess_rules);
                  changed.notify_all();
                  return true;
              }) {}

    bool until(const std::function<bool()>& reached) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 5s, reached);
    }
    json report(int level, int confidence, const char* dnn = "internet") {
        EXPECT_TRUE(until([&] { return !subscriptions.empty(); }));
        return json::array(
            {{{"notifCorrId", subscriptions.front().at("notifCorrId")},
              {"subscriptionId", "1"},
              {"eventNotifications",
               {{{"event", "ABNORMAL_BEHAVIOUR"},
                 {"abnorBehavrs",
                  {{{"supis", {"imsi-1"}},
                    {"dnn", dnn},
                    {"confidence", confidence},
                    {"excep",
                     {{"excepId", "UNEXPECTED_LARGE_RATE_FLOW"}, {"excepLevel", level}}}}}}}}}}});
    }
};

std::string downlink(const json& sess_rules) {
    return sess_rules.at("default").at("authSessAmbr").at("downlink");
}
std::string uplink(const json& sess_rules) {
    return sess_rules.at("default").at("authSessAmbr").at("uplink");
}
} // namespace

TEST(PcfAnalytics, AWrongActionIsRefusedAtTheStart) {
    const auto with = [](const char* key, const json& value) {
        auto c = config();
        c["analytics_actions"][0][key] = value;
        return analytics::parse(c);
    };
    EXPECT_TRUE(analytics::parse(config()));
    EXPECT_TRUE(analytics::parse(json::object())->empty());
    EXPECT_FALSE(with("excepId", "SOMETHING"));
    EXPECT_FALSE(with("dnns", json::array()));
    EXPECT_FALSE(with("holdSeconds", 0));
    EXPECT_FALSE(with("minConfidence", 101));
    EXPECT_FALSE(with("maxSessionAmbr", {{"uplink", "fast"}, {"downlink", "5 Mbps"}}));
    EXPECT_FALSE(with("maxSessionAmbr", {{"uplink", "0 Mbps"}, {"downlink", "5 Mbps"}}));
}

TEST(PcfAnalytics, ALimitOnlyLowers) {
    const auto low = analytics::limited(rules(), {{"uplink", "5 Mbps"}, {"downlink", "5 Mbps"}});
    EXPECT_EQ(uplink(low), "5 Mbps");
    EXPECT_EQ(downlink(low), "1 Mbps");
    EXPECT_EQ(analytics::bit_rate("1.5 Gbps"), 1.5e9);
    EXPECT_FALSE(analytics::bit_rate("5"));
    EXPECT_FALSE(analytics::bit_rate("nan Mbps"));
}

TEST(PcfAnalytics, SubscribesForAnyUeOnTheDnnsOfItsActions) {
    Pcf pcf;
    ASSERT_TRUE(pcf.until([&] { return !pcf.subscriptions.empty(); }));
    const auto& event = pcf.subscriptions[0].at("eventSubscriptions").at(0);
    EXPECT_EQ(event.at("event"), "ABNORMAL_BEHAVIOUR");
    EXPECT_EQ(event.at("tgtUe").at("anyUe"), true);
    EXPECT_EQ(event.at("dnns"), json::array({"internet"}));
    EXPECT_EQ(event.at("excepRequs").at(0).at("excepId"), "UNEXPECTED_LARGE_RATE_FLOW");
}

TEST(PcfAnalytics, ASessionIsLimitedAndGetsItsRulesBack) {
    Pcf pcf;
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 90)));
    // A session that starts now has the limit at once.
    EXPECT_EQ(uplink(pcf.service.apply("imsi-1", "internet", rules())), "5 Mbps");
    EXPECT_EQ(uplink(pcf.service.apply("imsi-2", "internet", rules())), "200 Mbps");
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 1; }));
    EXPECT_EQ(uplink(pcf.pushed[0].second), "5 Mbps");
    // The NWDAF is gone: the limit ends all the same.
    {
        const std::lock_guard lock(pcf.mutex);
        pcf.nwdaf_up = false;
    }
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 2; }));
    EXPECT_EQ(pcf.pushed[1].second, rules());
    EXPECT_EQ(uplink(pcf.service.apply("imsi-1", "internet", rules())), "200 Mbps");
}

TEST(PcfAnalytics, OnlyWhatTheTableSaysCounts) {
    Pcf pcf;
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(4, 90)));
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 69)));
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 90, "ims")));
    auto foreign = pcf.report(6, 90);
    foreign[0]["notifCorrId"] = "somebody else's";
    EXPECT_FALSE(pcf.service.on_notification(foreign));
    EXPECT_EQ(pcf.service.limits_started(), 0U);
    EXPECT_EQ(uplink(pcf.service.apply("imsi-1", "internet", rules())), "200 Mbps");
}

// ADR-1029
TEST(PcfAnalytics, OtherActionsAreTakenWhileItRuns) {
    Pcf pcf;
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(4, 90)));
    EXPECT_EQ(pcf.service.limits_started(), 0U);
    auto stricter = config();
    stricter["analytics_actions"][0]["minLevel"] = 3;
    stricter["analytics_actions"][0]["dnns"] = {"internet", "ims"};
    pcf.service.take(*analytics::parse(stricter));
    ASSERT_TRUE(pcf.until([&] {
        return pcf.last_method == "PUT" &&
               pcf.last_body.at("eventSubscriptions").at(0).at("dnns").size() == 2;
    })) << "the NWDAF is told";
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(4, 90)));
    EXPECT_EQ(pcf.service.limits_started(), 1U);
    pcf.service.take({});
    ASSERT_TRUE(pcf.until([&] { return pcf.last_method == "DELETE"; }));
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(9, 90, "ims")));
    EXPECT_EQ(pcf.service.limits_started(), 1U);
    // The limit that has started ends at its time, without actions too.
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 2; }));
    EXPECT_EQ(pcf.pushed[1].second, rules());
    pcf.service.take(*analytics::parse(config()));
    ASSERT_TRUE(pcf.until([&] { return pcf.subscriptions.size() == 2; }));
}

TEST(PcfAnalytics, WithoutALimitItIsOnlyCounted) {
    auto c = config();
    c["analytics_actions"][0].erase("maxSessionAmbr");
    Pcf pcf(c);
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 90)));
    EXPECT_EQ(pcf.service.limits_started(), 1U);
    EXPECT_EQ(uplink(pcf.service.apply("imsi-1", "internet", rules())), "200 Mbps");
    std::this_thread::sleep_for(1200ms);
    EXPECT_TRUE(pcf.pushed.empty());
}

TEST(PcfAnalytics, TheLowerOfSpendingLimitAndAnalyticsLimitHolds) {
    Pcf pcf(config(60));
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 90)));
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 1; }));
    // The spending limit set the session to more than the analytics allow.
    {
        const std::lock_guard lock(pcf.mutex);
        pcf.own = rules("100 Mbps", "100 Mbps");
    }
    pcf.service.policy_changed("smpolicy-1", "imsi-1", "internet");
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 2; }));
    EXPECT_EQ(downlink(pcf.pushed[1].second), "5 Mbps");
}

TEST(PcfAnalytics, AnSmfThatDoesNotAnswerIsAskedAgain) {
    Pcf pcf(config(60));
    {
        const std::lock_guard lock(pcf.mutex);
        pcf.smf_up = false;
    }
    EXPECT_TRUE(pcf.service.on_notification(pcf.report(6, 90)));
    std::this_thread::sleep_for(100ms);
    {
        const std::lock_guard lock(pcf.mutex);
        pcf.smf_up = true;
    }
    EXPECT_TRUE(pcf.until([&] { return pcf.pushed.size() == 1; }));
}
