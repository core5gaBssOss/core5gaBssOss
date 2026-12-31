// ADR-0883: application influence on traffic routing (TS 23.502 4.3.6) at the UDR, the PCF and the
// NEF, without a network.
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../../nfs/nef/src/influence.hpp"
#include "../../nfs/pcf/src/influence.hpp"
#include "../../nfs/pcf/src/influence_service.hpp"
#include "../../nfs/pcf/src/stores.hpp"
#include "../../nfs/udr/src/influence.hpp"
#include "../../nfs/udr/src/service_param.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

const json kSlice = json::parse(R"({"sst": 1, "sd": "00000a"})");

json data(const char* server = "192.0.2.9") {
    return {{"dnn", "internet"},
            {"snssai", kSlice},
            {"interGroupId", "AnyUE"},
            {"trafficFilters",
             json::array({{{"flowId", 1},
                           {"flowDescriptions",
                            json::array({std::string("permit out ip from ") + server + " to any",
                                         std::string("permit in ip from any to ") + server})}}})},
            {"trafficRoutes",
             json::array({{{"dnai", "site-9"}, {"routeProfId", "a"}},
                          {{"dnai", "site-1"}, {"routeProfId", "a"}}})}};
}

json context() {
    return {{"supi", "imsi-1"}, {"dnn", "internet"}, {"sliceInfo", {{"sst", 1}, {"sd", "00000A"}}}};
}

pcf::influence::Policies policies() {
    return pcf::influence::parse(json::parse(R"({"traffic_influence_policies": [{"dnn": "internet",
        "dnais": ["site-1"], "precedence": 50, "qosData": {"5qi": 8},
        "chargingData": {"ratingGroup": 1, "online": true}}]})"))
        .value();
}

} // namespace

TEST(UdrInfluence, ASubscriptionIsToldAboutTheDataItsFiltersMatch) {
    json sub{{"dnns", {"internet"}},
             {"notificationUri", "https://pcf/n"},
             {"notifId", "7"},
             {"supportedFeatures", udr::influence::common_features("20000000000040000400")}};
    json other = sub;
    other["dnns"] = {"ims"};
    using udr::influence::notifications;
    const auto made = notifications({sub, other}, "/r/1", std::nullopt, data());
    ASSERT_EQ(made.size(), 1U);
    EXPECT_EQ(made[0].uri, "https://pcf/n");
    EXPECT_EQ(made[0].body,
              json::array({{{"resUri", "/r/1"}, {"trafficInfluData", data()}, {"notifId", "7"}}}));
    // Changed so that it is not this subscription's any more: for this one it is gone.
    auto moved = data();
    moved["dnn"] = "ims";
    const auto gone = notifications({sub, other}, "/r/1", data(), moved);
    ASSERT_EQ(gone.size(), 2U);
    EXPECT_EQ(gone[0].body, json::array({{{"resUri", "/r/1"}, {"notifId", "7"}}}));
    EXPECT_TRUE(gone[1].body[0].contains("trafficInfluData"));
}

TEST(UdrInfluence, ANewSubscriptionGetsWhatThereIsWhenItAskedForIt) {
    json sub{{"dnns", {"internet"}}, {"notificationUri", "u"}, {"supportedFeatures", "40000000"}};
    EXPECT_TRUE(udr::influence::immediate_reports(sub, {{"/r/1", data()}}).empty());
    sub["immRep"] = true;
    const auto reports = udr::influence::immediate_reports(sub, {{"/r/1", data()}});
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].at("resUri"), "/r/1");
    sub["supportedFeatures"] = "0";
    EXPECT_TRUE(udr::influence::immediate_reports(sub, {{"/r/1", data()}}).empty());
}

TEST(UdrInfluence, TheQueryIsReadAndAWrongSliceIsNamed) {
    const auto filter = udr::influence::filter_of_query(
        {{"dnns", "internet,ims"}, {"snssais", json::array({kSlice}).dump()}});
    ASSERT_TRUE(filter);
    EXPECT_TRUE(udr::influence::matches(*filter, data(), udr::influence::ListRule::Includes));
    EXPECT_FALSE(udr::influence::matches(
        *filter, json{{"dnn", "internet"}}, udr::influence::ListRule::Includes));
    EXPECT_EQ(udr::influence::filter_of_query({{"snssais", "x"}}).error(), "snssais");
}

// ADR-0998.
TEST(UdrServiceParam, WhoAsksForTheDataIsToldOfItsChange) {
    const json policy{{"supi", "imsi-1"}, {"paramOverPc5", "VjJY"}};
    const auto car = std::make_optional(policy);
    const auto other = std::make_optional(json{{"supi", "imsi-3"}});
    const auto sub = [](json filter) {
        filter["dataInd"] = "SVC_PARAM";
        return json{{"notificationUri", "https://pcf/told"}, {"dataFilters", {filter}}};
    };
    const auto told = [&](const json& s, std::optional<json> before, std::optional<json> after) {
        const auto all = udr::service_param::notifications({s}, "/r/1", before, after);
        return all.empty() ? json() : all.at(0).body;
    };
    const auto mine = sub({{"supis", {"imsi-1", "imsi-2"}}});
    const json gone = json::array({{{"resUri", "/r/1"}}});
    EXPECT_EQ(told(mine, std::nullopt, car),
              json::array({{{"resUri", "/r/1"}, {"serParamData", policy}}}));
    EXPECT_EQ(told(mine, car, std::nullopt), gone);
    EXPECT_EQ(told(mine, car, other), gone);
    EXPECT_TRUE(told(mine, car, car).is_null());
    EXPECT_TRUE(told(sub({{"supis", {"imsi-3"}}}), std::nullopt, car).is_null());
    EXPECT_TRUE(told(sub({{"supis", {"imsi-1"}}, {"dnns", {"v2x"}}}), std::nullopt, car).is_null());
    EXPECT_TRUE(told(sub({{"anyUeInd", true}}), std::nullopt, car).is_null());
    auto others = mine;
    others["dataFilters"][0]["dataInd"] = "AM";
    EXPECT_TRUE(told(others, std::nullopt, car).is_null());
    auto named = mine;
    named["notifId"] = "n-1";
    EXPECT_EQ(told(named, std::nullopt, car).at(0).at("notifId"), "n-1");
}

TEST(PcfInfluence, TheDataBecomesARuleWithTheAllowedLocationOnly) {
    const auto all = policies();
    const auto d = pcf::influence::decision_for(all[0], "/a/influenceData/af-1.2", data());
    ASSERT_TRUE(d) << d.error();
    const auto& rule = d->at("pccRules").at("influence-af-1_2");
    ASSERT_EQ(rule.at("flowInfos").size(), 1U) << "both directions of a flow are one filter";
    EXPECT_EQ(rule.at("flowInfos")[0].at("flowDescription"),
              "permit out ip from 192.0.2.9 to assigned");
    EXPECT_EQ(d->at("traffContDecs").at("influence-af-1_2-tc").at("routeToLocs"),
              json::parse(R"([{"dnai": "site-1", "routeProfId": "a"}])"));
    EXPECT_EQ(d->at("chgDecs").at("influence-af-1_2-chg").at("ratingGroup"), 1);
    // A limit this PCF does not keep: no rule, not a wider one.
    auto limited = data();
    limited["validEndTime"] = "2027-01-01T00:00:00Z";
    EXPECT_FALSE(pcf::influence::decision_for(all[0], "/a/1", limited));
}

TEST(PcfInfluence, TheDataIsForItsUesDnnAndSlice) {
    using pcf::influence::applies;
    EXPECT_TRUE(applies(data(), context()));
    auto other = context();
    other["dnn"] = "ims";
    EXPECT_FALSE(applies(data(), other));
    auto one = data();
    one.erase("interGroupId");
    EXPECT_FALSE(applies(one, context())) << "names nobody";
    one["supi"] = "imsi-2";
    EXPECT_FALSE(applies(one, context()));
    one["supi"] = "imsi-1";
    EXPECT_TRUE(applies(one, context()));
}

TEST(PcfInfluence, AWrongPolicyIsRefusedAtTheStart) {
    using pcf::influence::parse;
    EXPECT_TRUE(parse(json::object())->empty());
    EXPECT_FALSE(parse(json::parse(R"({"traffic_influence_policies": [{"dnn": "a"}]})")));
    EXPECT_FALSE(parse(json::parse(R"({"traffic_influence_policies": [
        {"dnn": "a", "dnais": ["x"], "qosData": {"5qi": 8}},
        {"dnn": "a", "dnais": ["y"], "qosData": {"5qi": 8}}]})")));
}

namespace {

// A PCF whose UDR is this object.
struct Pcf {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::pair<std::string, json>> pushed;
    json reports = json::array();
    bool smf_takes = true;
    std::string notif_id;
    pcf::SmPolicyStore sm_policies;
    pcf::AppSessionBindings bindings;
    pcf::influence::Service service{
        policies(),
        {.udr_base_url = "https://udr",
         .notification_uri = "https://pcf/n",
         .resync = 200ms,
         .retry = 20ms},
        sm_policies,
        bindings,
        [this](const sbi_core::http2::ClientRequest& r)
            -> tl::expected<sbi_core::http2::ClientResponse, std::string> {
            sbi_core::http2::ClientResponse a;
            if (r.method == "DELETE") {
                a.status = 204;
                return a;
            }
            auto body = json::parse(r.body);
            const std::lock_guard lock(mutex);
            notif_id = body.at("notifId");
            body["immReports"] = reports;
            a.status = r.method == "POST" ? 201 : 200;
            a.headers.emplace("location", "https://udr/nudr-dr/v2/subs/1");
            a.body = body.dump();
            changed.notify_all();
            return a;
        },
        [this](const std::string& id, const json& update) {
            const std::lock_guard lock(mutex);
            pushed.emplace_back(id, update);
            changed.notify_all();
            return smf_takes;
        }};

    bool until(const std::function<bool()>& reached) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 5s, reached);
    }
    // The service's own thread uses these from the start: only under the lock.
    void set_reports(json now) {
        const std::lock_guard lock(mutex);
        reports = std::move(now);
    }
    std::string id_of_subscription() {
        const std::lock_guard lock(mutex);
        return notif_id;
    }
    std::pair<std::string, json> push(std::size_t i) {
        const std::lock_guard lock(mutex);
        return pushed.at(i);
    }
    std::string session() {
        json control{{"context", context()}, {"policy", json::object()}};
        return service.create_sm_policy(control);
    }
};

json report(const char* server = "192.0.2.9") {
    return {{"resUri", "/r/af-1"}, {"trafficInfluData", data(server)}};
}

} // namespace

TEST(PcfInfluence, ARunningSessionGetsTheRuleAndLosesItAgain) {
    Pcf pcf;
    ASSERT_TRUE(pcf.until([&] { return !pcf.notif_id.empty(); }));
    const auto id = pcf.session();
    auto notification = report();
    notification["notifId"] = "somebody else's";
    EXPECT_FALSE(pcf.service.on_notification(json::array({notification})));
    notification["notifId"] = pcf.id_of_subscription();
    pcf.set_reports(json::array({report()})); // the UDR has it from now on
    EXPECT_TRUE(pcf.service.on_notification(json::array({notification})));
    ASSERT_TRUE(pcf.until([&] { return !pcf.pushed.empty(); }));
    EXPECT_EQ(pcf.push(0).first, id);
    EXPECT_TRUE(pcf.push(0).second.at("pccRules").at("influence-af-1").is_object());
    // The UDR's notification of the end is lost: the next renewal shows it.
    pcf.set_reports(json::array());
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() >= 2; }));
    EXPECT_TRUE(pcf.push(1).second.at("pccRules").at("influence-af-1").is_null());
}

TEST(PcfInfluence, ANewSessionHasTheRuleInItsFirstDecision) {
    Pcf pcf;
    pcf.set_reports(json::array({report()}));
    json control;
    for (int i = 0; i < 200; ++i) {
        control = {{"context", context()}, {"policy", json::object()}};
        pcf.service.create_sm_policy(control);
        if (control.at("policy").contains("pccRules")) {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_TRUE(control.at("policy").at("pccRules").contains("influence-af-1"));
}

// ADR-1029
TEST(PcfInfluence, OtherPoliciesAreTakenWhileItRuns) {
    Pcf pcf;
    const auto id = pcf.session();
    pcf.set_reports(json::array({report()})); // after the session: it gets the rule by a push
    ASSERT_TRUE(pcf.until([&] { return !pcf.pushed.empty(); }));
    EXPECT_TRUE(pcf.service.policy_of(id).has_value());
    pcf.service.take({});
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 2; }));
    EXPECT_TRUE(pcf.push(1).second.at("pccRules").at("influence-af-1").is_null());
    EXPECT_FALSE(pcf.service.policy_of(id).has_value());
    pcf.service.take(policies());
    ASSERT_TRUE(pcf.until([&] { return pcf.pushed.size() == 3; }));
    EXPECT_TRUE(pcf.push(2).second.at("pccRules").at("influence-af-1").is_object());
}

TEST(NefInfluence, ARequestForAnAddressIsAnAppSessionAndABindingQuery) {
    const auto sub = json{{"ipv4Addr", "10.45.0.1"},
                          {"dnn", "internet"},
                          {"snssai", kSlice},
                          {"trafficFilters", data().at("trafficFilters")},
                          {"trafficRoutes", data().at("trafficRoutes")}}
                         .get<sbi_gen::TrafficInfluSub_TrafficInfluence>();
    EXPECT_TRUE(nef::influence::by_address(sub));
    EXPECT_FALSE(nef::influence::invalid(sub));
    EXPECT_EQ(nef::influence::binding_query(sub).substr(0, 32), "ipv4Addr=10.45.0.1&dnn=internet&");
    const auto req = nef::influence::app_session_request(sub, "https://nef/n");
    EXPECT_EQ(req.at("ueIpv4"), "10.45.0.1");
    EXPECT_EQ(req.at("sliceInfo"), kSlice);
    const auto& component = req.at("medComponents").at("1");
    EXPECT_EQ(component.at("afRoutReq").at("routeToLocs").size(), 2U);
    EXPECT_EQ(component.at("medSubComps").at("1").at("fDescs").size(), 2U);
    // The PCF takes from it what the operator allows.
    EXPECT_FALSE(pcf::influence::refusal(&policies()[0], req));
    EXPECT_TRUE(pcf::influence::refusal(nullptr, req));
    auto changed = req;
    changed["medComponents"]["1"]["medSubComps"]["1"]["fDescs"] = {"permit out 17 from any to any"};
    const auto patch = nef::influence::app_session_patch(req, changed);
    EXPECT_EQ(patch.at("medComponents").at("1").at("medCompN"), 1);
    EXPECT_EQ(patch.at("medComponents").at("1").at("medSubComps").at("1").at("fNum"), 1);
    EXPECT_FALSE(patch.contains("ueIpv4"));
}

TEST(NefInfluence, NamesOneTargetAndOneKindOfTraffic) {
    const auto why = [](json j) {
        return nef::influence::invalid(j.get<sbi_gen::TrafficInfluSub_TrafficInfluence>())
            .has_value();
    };
    EXPECT_FALSE(why({{"afAppId", "a"}, {"anyUeInd", true}}));
    EXPECT_TRUE(why({{"afAppId", "a"}}));
    EXPECT_TRUE(why({{"afAppId", "a"}, {"anyUeInd", false}}));
    EXPECT_TRUE(why({{"anyUeInd", true}}));
    EXPECT_TRUE(why({{"afAppId", "a"}, {"anyUeInd", true}, {"gpsi", "msisdn-1"}}));
}

TEST(NefInfluence, ThePcfsAddressIsInTheBinding) {
    using nef::influence::pcf_of;
    EXPECT_EQ(
        pcf_of(json::parse(R"({"pcfIpEndPoints": [{"ipv4Address": "10.0.0.3", "port": 7}]})")),
        "https://10.0.0.3:7");
    EXPECT_EQ(pcf_of(json{{"pcfFqdn", "pcf.example"}}), "https://pcf.example");
    EXPECT_FALSE(pcf_of(json::object()));
}
