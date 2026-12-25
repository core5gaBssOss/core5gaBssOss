// ADR-0662: Nsmf_EventExposure PDU_SES_EST / PDU_SES_REL and the UPF_EVENT relay
// (TS29508_Nsmf_EventExposure.yaml; TS 23.502 V19.9.0 4.15.4.5.2 steps 3-4), the SMF part of UE
// Communication analytics (TS 23.288 V19.7.0 6.7.3.4 steps 2c-2d). Pure logic.

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "ee_relay.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace ee = smf::ee;

json with(json j, const json& patch) {
    j.update(patch);
    return j;
}

ee::SessionInfo session() {
    return ee::session_info("ref-1",
                            json{{"supi", "imsi-999700000000001"},
                                 {"pduSessionId", 5},
                                 {"dnn", "internet"},
                                 {"sNssai", {{"sst", 1}, {"sd", "000001"}}},
                                 {"ueIpv4", "10.45.0.7"},
                                 {"upfIp", "10.0.0.9"}});
}

json usage_sub() {
    return json{{"subId", "3"},
                {"supi", "imsi-999700000000001"},
                {"notifId", "nwdaf-corr-1"},
                {"notifUri", "https://nwdaf:7790/upf-notify"},
                {"nfId", "00000000-0000-4000-8000-0000000000aa"},
                {"notifMethod", "PERIODIC"},
                {"repPeriod", 30},
                {"maxReportNbr", 10},
                {"ImmeRep", true},
                {"eventSubs",
                 json::array({json{
                     {"event", "UPF_EVENT"},
                     {"upfEvents",
                      json::array({json{{"type", "USER_DATA_USAGE_MEASURES"},
                                        {"measurementTypes", json::array({"VOLUME_MEASUREMENT"})},
                                        {"granularityOfMeasurement", "PER_SESSION"}}})}}})}};
}

} // namespace

// TS29508 NsmfEventExposureNotification {notifId, eventNotifs}; EventNotification requires event
// and timeStamp.
TEST(SmfEeRelay, SessionEventsGoToMatchingSubscriptionsOnly) {
    const json est{{"notifId", "n-1"},
                   {"notifUri", "https://c:1/est"},
                   {"supi", "imsi-999700000000001"},
                   {"eventSubs", json::array({json{{"event", "PDU_SES_EST"}}})}};
    const json other_ue = with(est, json{{"supi", "imsi-999700000000002"}});
    const json other_dnn = with(est, json{{"dnn", "ims"}});
    const json any_ue{{"notifId", "n-2"},
                      {"notifUri", "https://c:1/any"},
                      {"anyUeInd", true},
                      {"eventSubs", json::array({json{{"event", "PDU_SES_EST"}}})}};
    const json rel_only =
        with(est, json{{"eventSubs", json::array({json{{"event", "PDU_SES_REL"}}})}});

    const auto out = ee::session_event_notifications({est, other_ue, other_dnn, any_ue, rel_only},
                                                     ee::kPduSesEst,
                                                     session(),
                                                     "2026-12-03T18:00:00Z");
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].uri, "https://c:1/est");
    const auto& n = out[0].body.at("eventNotifs").at(0);
    EXPECT_EQ(out[0].body.at("notifId"), "n-1");
    EXPECT_EQ(n.at("event"), "PDU_SES_EST");
    EXPECT_EQ(n.at("timeStamp"), "2026-12-03T18:00:00Z");
    EXPECT_EQ(n.at("supi"), "imsi-999700000000001");
    EXPECT_EQ(n.at("pduSeId"), 5);
    EXPECT_EQ(n.at("dnn"), "internet");
    EXPECT_EQ(n.at("ipv4Addr"), "10.45.0.7");
    EXPECT_EQ(n.at("snssai").at("sst"), 1);
    EXPECT_EQ(out[1].uri, "https://c:1/any");

    EXPECT_EQ(ee::session_event_notifications(
                  {rel_only}, ee::kPduSesRel, session(), "2026-12-03T18:00:00Z")
                  .size(),
              1U);
}

// ADR-0881: a session with IPv6 only.
TEST(SmfEeRelay, AnIpv6SessionIsNamedByItsPrefix) {
    auto s = session();
    s.ue_ipv4.clear();
    s.ue_ipv6_prefix = "2001:db8:45:1::/64";
    const json est{{"notifId", "n-1"},
                   {"notifUri", "https://c:1/est"},
                   {"supi", "imsi-999700000000001"},
                   {"eventSubs", json::array({json{{"event", "PDU_SES_EST"}}})}};
    const auto out =
        ee::session_event_notifications({est}, ee::kPduSesEst, s, "2026-12-03T18:00:00Z");
    ASSERT_EQ(out.size(), 1U);
    const auto& n = out[0].body.at("eventNotifs").at(0);
    EXPECT_EQ(n.at("ipv6Prefixes"), json::array({"2001:db8:45:1::/64"}));
    EXPECT_FALSE(n.contains("ipv4Addr"));
    const auto bodies = ee::upf_subscription_bodies(usage_sub(), s);
    ASSERT_EQ(bodies.size(), 1U);
    EXPECT_EQ(bodies[0].at("subscription").at("ueIpAddress"),
              (json{{"ipv6Prefix", "2001:db8:45:1::/64"}}));
}

// ADR-0901, TS 29.508 NsmfEventExposure expiry.
TEST(SmfEeRelay, ASubscriptionEndsAtItsExpiry) {
    const auto now = std::chrono::system_clock::now();
    EXPECT_FALSE(ee::expired(json::object(), now));
    EXPECT_FALSE(ee::expired(json::object({{"expiry", "2099-01-01T00:00:00Z"}}), now));
    EXPECT_TRUE(ee::expired(json::object({{"expiry", "2020-01-01T00:00:00Z"}}), now));
    EXPECT_TRUE(ee::expired(json::object({{"expiry", "soon"}}), now));
}

// TS 23.502 4.15.4.5.2 step 4: the SMF sends the request to the UPF with the consumer's
// notification address and correlation, the UPF events, and the session as the target.
TEST(SmfEeRelay, UpfEventBecomesANupfSubscriptionForTheSession) {
    const auto bodies = ee::upf_subscription_bodies(usage_sub(), session());
    ASSERT_EQ(bodies.size(), 1U);
    const auto& sub = bodies[0].at("subscription");
    EXPECT_EQ(sub.at("eventNotifyUri"), "https://nwdaf:7790/upf-notify");
    EXPECT_EQ(sub.at("notifyCorrelationId"), "nwdaf-corr-1");
    EXPECT_EQ(sub.at("nfId"), "00000000-0000-4000-8000-0000000000aa");
    EXPECT_EQ(sub.at("ueIpAddress").at("ipv4Addr"), "10.45.0.7");
    EXPECT_EQ(sub.at("supi"), "imsi-999700000000001");
    EXPECT_EQ(sub.at("dnn"), "internet");
    EXPECT_EQ(sub.at("snssai").at("sd"), "000001");
    const auto& mode = sub.at("eventReportingMode");
    EXPECT_EQ(mode.at("trigger"), "PERIODIC");
    EXPECT_EQ(mode.at("repPeriod"), 30);
    EXPECT_EQ(mode.at("maxReports"), 10);
    const auto& ev = sub.at("eventList").at(0);
    EXPECT_EQ(ev.at("type"), "USER_DATA_USAGE_MEASURES");
    EXPECT_EQ(ev.at("immediateFlag"), true); // ImmeRep
    EXPECT_EQ(ev.at("granularityOfMeasurement"), "PER_SESSION");

    auto no_ip = session();
    no_ip.ue_ipv4.clear();
    EXPECT_TRUE(ee::upf_subscription_bodies(usage_sub(), no_ip).empty());

    auto on_event = usage_sub();
    on_event.erase("notifMethod");
    EXPECT_EQ(ee::upf_subscription_bodies(on_event, session())[0]
                  .at("subscription")
                  .at("eventReportingMode")
                  .at("trigger"),
              "CONTINUOUS");
}

TEST(SmfEeRelay, UpfEventNeedsOneSupiAndAtLeastOneUpfEvent) {
    EXPECT_FALSE(ee::check_upf_event_subscription(usage_sub()).has_value());
    auto any = usage_sub();
    any.erase("supi");
    any["anyUeInd"] = true;
    ASSERT_TRUE(ee::check_upf_event_subscription(any).has_value());
    EXPECT_EQ(ee::check_upf_event_subscription(any)->pointer, "/anyUeInd");
    auto empty = usage_sub();
    empty["eventSubs"][0]["upfEvents"] = json::array();
    ASSERT_TRUE(ee::check_upf_event_subscription(empty).has_value());
    EXPECT_EQ(ee::check_upf_event_subscription(empty)->pointer, "/eventSubs/0/upfEvents");
    EXPECT_FALSE(ee::check_upf_event_subscription(
                     json{{"eventSubs", json::array({json{{"event", "PDU_SES_EST"}}})}})
                     .has_value());
}

// TS29510 SearchResult.nfInstances[].nfServices[]: the nupf-ee endpoint of the session's UPF.
TEST(SmfEeRelay, NupfEeBaseComesFromTheSessionsUpfProfile) {
    const auto svc = [](const char* ip, int port) {
        return json{{"serviceName", "nupf-ee"},
                    {"scheme", "https"},
                    {"ipEndPoints", json::array({json{{"ipv4Address", ip}, {"port", port}}})}};
    };
    const json result{{"nfInstances",
                       json::array({json{{"ipv4Addresses", json::array({"10.0.0.8"})},
                                         {"nfServices", json::array({svc("10.0.0.8", 7796)})}},
                                    json{{"ipv4Addresses", json::array({"10.0.0.9"})},
                                         {"nfServices", json::array({svc("10.0.0.9", 7797)})}}})}};
    EXPECT_EQ(ee::nupf_ee_base(result, "10.0.0.9"), "https://10.0.0.9:7797");
    EXPECT_EQ(ee::nupf_ee_base(result, "10.9.9.9"), "https://10.0.0.8:7796");
    EXPECT_FALSE(ee::nupf_ee_base(json{{"nfInstances", json::array()}}, "").has_value());
}

TEST(SmfEeRelay, UpfLinksAreTakenBySubscriptionOrBySession) {
    ee::UpfLinks links;
    links.add("1", {"ref-a", "https://u/1"});
    links.add("1", {"ref-b", "https://u/2"});
    links.add("2", {"ref-a", "https://u/3"});
    const auto by_session = links.take_session("ref-a");
    EXPECT_EQ(by_session.size(), 2U);
    const auto by_sub = links.take_subscription("1");
    ASSERT_EQ(by_sub.size(), 1U);
    EXPECT_EQ(by_sub[0].upf_subscription_url, "https://u/2");
    EXPECT_TRUE(links.take_subscription("2").empty());
}

TEST(SmfEeRelay, DispatcherRunsTasksAndRefusesBeyondCapacity) {
    std::atomic<int> ran{0};
    {
        ee::Dispatcher d(2);
        std::atomic<bool> release{false};
        ASSERT_TRUE(d.post([&] {
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ++ran;
        }));
        // The worker holds the first task; wait until it has taken it off the queue.
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT_TRUE(d.post([&] { ++ran; }));
        EXPECT_TRUE(d.post([&] { ++ran; }));
        EXPECT_FALSE(d.post([&] { ++ran; })); // queue full
        release = true;
        for (int i = 0; i < 200 && ran.load() < 3; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    EXPECT_EQ(ran.load(), 3);
}
