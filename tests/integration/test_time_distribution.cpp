// ADR-0921: the network time over the radio (N89) with scripted peers and no processes: the TSCTSF
// (TS 29.565 5.4) between the UDM, the BSF, the AMFs and the PCF, the NEF (TS 29.522 4.4.24.3)
// before it, the decision of the PCF for the UE and the members the AMF gives to the gNB.

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../../nfs/amf/src/am_policy.hpp"
#include "../../nfs/nef/src/time_distribution.hpp"
#include "../../nfs/pcf/src/access_time.hpp"
#include "../../nfs/tsctsf/src/asti.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using sbi_core::http2::ClientResponse;
using Clock = std::chrono::system_clock;

constexpr const char* kUe = "imsi-999700000000001";
constexpr const char* kUe2 = "imsi-999700000000002";
constexpr const char* kPcf = "https://pcf.test:7783";

ClientResponse answer(int status, const json& body = nullptr, const std::string& location = {}) {
    ClientResponse out;
    out.status = status;
    out.body = body.is_null() ? "" : body.dump();
    if (!location.empty()) {
        out.headers.emplace("location", location);
    }
    return out;
}

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

json here_event() {
    return {{"event", "PCF_UE_BINDING_REGISTRATION"},
            {"pcfForUeInfo",
             {{"pcfIpEndPoints", json::array({{{"ipv4Address", "pcf.test"}, {"port", 7783}}})}}}};
}

class TsctsfTime : public ::testing::Test {
protected:
    struct Sent {
        std::string method;
        std::string url;
        json body;
    };

    TsctsfTime() {
        allowed[kUe] = {{"astiAllowed", true}, {"uuTimeSyncErrBdgt", 500}};
        allowed[kUe2] = allowed[kUe];
        registered = {kUe, kUe2};
    }

    std::optional<ClientResponse> udm(const std::string& path) {
        if (!udm_answers) {
            return std::nullopt;
        }
        for (const auto& [supi, info] : allowed) {
            if (path == "/nudm-sdm/v2/" + supi + "/time-sync-data") {
                return answer(200,
                              {{"afReqAuthorizations", {{"astiAllowedInfo", info}}},
                               {"serviceIds", json::array({{{"reference", "r"}}})}});
            }
        }
        if (path == "/nudm-sdm/v2/msisdn-1/id-translation-result") {
            return answer(200, {{"supi", kUe}, {"gpsi", "msisdn-1"}});
        }
        if (path.starts_with("/nudm-sdm/v2/group-data/group-identifiers?") &&
            path.find("ext-group-id=group") != std::string::npos) {
            return answer(200,
                          {{"ueIdList",
                            json::array({{{"supi", kUe}, {"gpsiList", json::array({"msisdn-1"})}},
                                         {{"supi", kUe2}}})}});
        }
        return answer(404, {{"cause", "DATA_NOT_FOUND"}});
    }

    std::optional<ClientResponse>
    bsf(const std::string& method, const std::string& path, const std::string& body) {
        at_bsf.push_back({method, path, body.empty() ? json() : json::parse(body)});
        if (method == "DELETE") {
            return answer(204);
        }
        auto resource = json::parse(body);
        if (registered.contains(resource.at("supi").get<std::string>())) {
            resource["eventNotifs"] = json::array({here_event()});
        }
        return answer(201, resource, "https://bsf.test" + path + "/s1");
    }

    std::optional<ClientResponse>
    direct(const std::string& method, const std::string& url, const std::string& body) {
        const auto sent = body.empty() ? json() : json::parse(body);
        auto& log = url.starts_with(kPcf) ? at_pcf : at_amf;
        log.push_back({method, url, sent});
        if (method == "DELETE") {
            return answer(204);
        }
        if (url.starts_with(kPcf)) {
            if (pcf_status != 0) {
                return answer(pcf_status);
            }
            return method == "PATCH" ? answer(200, sent)
                                     : answer(201, sent, url + "/c" + std::to_string(++contexts));
        }
        json created{{"subscription", sent.at("subscription")}, {"subscriptionId", "a"}};
        const auto& event = sent.at("subscription").at("eventList").front();
        for (const auto& supi : event.at("notifyForSupiList")) {
            if (inside.contains(supi.get<std::string>())) {
                created["reportList"].push_back(presence_report(supi, "IN_AREA"));
            }
        }
        return answer(201, created, "/namf-evts/v1/subscriptions/" + std::to_string(at_amf.size()));
    }

    static json presence_report(const std::string& supi, const char* state) {
        return {{"type", "PRESENCE_IN_AOI_REPORT"},
                {"supi", supi},
                {"state", {{"active", true}}},
                {"timeStamp", "2026-12-26T10:00:00Z"},
                {"areaList", json::array({{{"presenceInfo", {{"presenceState", state}}}}})}};
    }

    void moves(const std::string& id, const std::string& supi, const char* state) {
        const auto& last =
            std::ranges::find_if(at_amf, [](const auto& one) { return one.method == "POST"; });
        ASSERT_NE(last, at_amf.end());
        asti.presence(
            id,
            {{"notifyCorrelationId", last->body.at("subscription").at("notifyCorrelationId")},
             {"reportList", json::array({presence_report(supi, state)})}});
    }

    static json wanted(json who, json param = {{"asTimeDisEnabled", true}}) {
        who["asTimeDisParam"] = std::move(param);
        who["astiNotifUri"] = "https://af.test/n";
        who["astiNotifId"] = "n1";
        who["suppFeat"] = "f";
        return who;
    }

    std::string created(const json& body) {
        const auto resp = asti.create(body);
        EXPECT_EQ(resp.status, 201) << resp.body;
        const auto location = resp.headers.find("location");
        return location == resp.headers.end()
                   ? std::string{}
                   : location->second.substr(location->second.rfind('/') + 1);
    }

    static json param_of(const Sent& sent) { return sent.body.at("asTimeDisParam"); }

    std::map<std::string, json> allowed; // astiAllowedInfo
    std::set<std::string> registered;    // the BSF has a PCF for them
    std::set<std::string> inside;        // in any area
    bool udm_answers = true;
    int pcf_status = 0; // not 0: this for every request
    int contexts = 0;
    std::vector<Sent> at_bsf;
    std::vector<Sent> at_amf;
    std::vector<Sent> at_pcf;
    std::vector<json> told;
    std::optional<std::vector<tsctsf::Amf>> amfs = {{{.instance = "amf1", .root = "https://amf1"}}};
    Clock::time_point now = *sbi_core::parse_rfc3339("2026-12-26T10:00:00Z");
    std::vector<std::pair<std::string, bool>> clocks; // ADR-1004, for the CHF

    tsctsf::Asti asti{
        {.self_base = "https://tsctsf.test",
         .instance_id = "5ba9a927-1d31-4c8e-8a10-000000000009",
         .default_error_budget_ns = 900,
         .serving_plmn = {{"mcc", "999"}, {"mnc", "70"}},
         .max_configurations = 2},
        {.udm = [this](const auto&, const auto& path, const auto&) { return udm(path); },
         .bsf = [this](const auto& method,
                       const auto& path,
                       const auto& body) { return bsf(method, path, body); },
         .direct = [this](const auto& method,
                          const auto& url,
                          const auto& body) { return direct(method, url, body); },
         .amfs = [this](const json&) { return amfs; },
         .notify = [this](const std::string&, const json& body) { told.push_back(body); },
         .now = [this] { return now; },
         .clock_exact = [this](const std::string& supi,
                               bool active) { clocks.emplace_back(supi, active); }}};
};

} // namespace

TEST_F(TsctsfTime, ARegisteredUeGetsTheTimeThroughItsPcf) {
    const auto id = created(wanted({{"supis", {kUe}}}));
    ASSERT_EQ(at_pcf.size(), 1U);
    EXPECT_EQ(at_pcf[0].url, std::string(kPcf) + "/npcf-am-policyauthorization/v1/app-am-contexts");
    EXPECT_EQ(at_pcf[0].body.at("supi"), kUe);
    EXPECT_EQ(param_of(at_pcf[0]), (json{{"asTimeDistInd", true}, {"uuErrorBudget", 900}}));
    EXPECT_TRUE(at_amf.empty()) << "no area, nobody to watch";
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0],
              (json{{"astiNotifId", "n1"},
                    {"stateConfigs", json::array({{{"supi", kUe}, {"event", "ASTI_ENABLED"}}})}}));

    EXPECT_EQ(json::parse(asti.status({{"supis", {kUe, kUe2}}}).body),
              (json{{"activeUes", json::array({{{"supi", kUe}, {"timeSyncErrBdgt", 900}}})},
                    {"inactiveUes", {kUe2}}}));

    EXPECT_EQ(asti.remove(id).status, 204);
    EXPECT_EQ(at_pcf.back().method, "DELETE");
    EXPECT_TRUE(at_pcf.back().url.ends_with("/app-am-contexts/c1"));
    EXPECT_EQ(at_bsf.back().method, "DELETE");
    EXPECT_EQ(at_bsf.back().url, "/nbsf-management/v1/subscriptions/s1");
    EXPECT_EQ(asti.remove(id).status, 404);
}

TEST_F(TsctsfTime, TheSubscriptionDecidesWhoHowExactAndWhen) {
    // More exact than the subscription allows.
    auto resp = asti.create(
        wanted({{"supis", {kUe}}}, {{"asTimeDisEnabled", true}, {"timeSyncErrBdgt", 400}}));
    EXPECT_EQ(resp.status, 403);
    EXPECT_EQ(json::parse(resp.body).value("cause", ""), "UE_SERVICE_NOT_AUTHORIZED");
    auto body = wanted({{"supis", {kUe}}}, {{"asTimeDisEnabled", true}, {"timeSyncErrBdgt", 400}});
    body.erase("suppFeat");
    EXPECT_FALSE(json::parse(asti.create(body).body).contains("cause")) << "not negotiated";

    // The default is raised to what the subscription allows.
    allowed[kUe]["uuTimeSyncErrBdgt"] = 2000;
    const auto id = created(wanted({{"supis", {kUe}}}));
    EXPECT_EQ(param_of(at_pcf.back()).at("uuErrorBudget"), 2000);
    asti.remove(id);

    // Its periods.
    allowed[kUe]["tempVals"] = json::array(
        {{{"startTime", "2026-12-26T09:00:00Z"}, {"stopTime", "2026-12-26T12:00:00Z"}}});
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}})).status, 403) << "no end asked for";
    const json until_eleven{{"asTimeDisEnabled", true},
                            {"tempValidity", {{"stopTime", "2026-12-26T11:00:00Z"}}}};
    asti.remove(created(wanted({{"supis", {kUe}}}, until_eleven)));

    allowed[kUe] = {{"astiAllowed", false}};
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}})).status, 403);
    // One that may is enough, and the other gets nothing.
    created(wanted({{"supis", {kUe, kUe2}}}));
    EXPECT_EQ(at_pcf.back().body.at("supi"), kUe2);
}

TEST_F(TsctsfTime, WithoutTheUdmNothingIsGiven) {
    udm_answers = false;
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}})).status, 500);
    EXPECT_TRUE(at_pcf.empty());
}

TEST_F(TsctsfTime, AWrongRequestIsRefused) {
    EXPECT_EQ(asti.create(wanted(json::object())).status, 400);
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}, {"gpsis", {"msisdn-1"}}})).status, 400);
    EXPECT_EQ(asti.create(wanted({{"gpsis", {"msisdn-9"}}})).status, 404);
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}},
                                 {{"asTimeDisEnabled", true},
                                  {"tempValidity", {{"stopTime", "2026-12-26T09:00:00Z"}}}}))
                  .status,
              400);
    EXPECT_EQ(asti.replace("none", wanted({{"supis", {kUe}}})).status, 404);
    created(wanted({{"supis", {kUe}}}));
    created(wanted({{"supis", {kUe}}}));
    EXPECT_EQ(asti.create(wanted({{"supis", {kUe}}})).status, 500) << "full";
}

TEST_F(TsctsfTime, AGroupIsNamedAsTheConsumerKnowsIt) {
    created(wanted({{"exterGrpId", "group@x"}}));
    EXPECT_EQ(at_pcf.size(), 2U);
    std::set<std::string> names;
    for (const auto& one : told) {
        const auto& state = one.at("stateConfigs").front();
        names.insert(state.value("gpsi", state.value("supi", "")));
    }
    EXPECT_EQ(names, (std::set<std::string>{"msisdn-1", kUe2}));
    EXPECT_EQ(json::parse(asti.status({{"gpsis", {"msisdn-1", "msisdn-9"}}}).body),
              (json{{"activeUes", json::array({{{"gpsi", "msisdn-1"}, {"timeSyncErrBdgt", 900}}})},
                    {"inactiveGpsis", {"msisdn-9"}}}));
}

TEST_F(TsctsfTime, OnlyInTheAreaFromTheAmf) {
    auto body = wanted({{"supis", {kUe}}});
    body["covReq"] = json::array({{{"tacList", {"00000a", "000002"}}}});
    allowed[kUe]["coverageArea"] = json::array({tai("00000A"), tai("000009")});
    const auto id = created(body);
    ASSERT_EQ(at_amf.size(), 1U);
    EXPECT_EQ(at_amf[0].url, "https://amf1/namf-evts/v1/subscriptions");
    const auto& sub = at_amf[0].body.at("subscription");
    const auto& event = sub.at("eventList").front();
    EXPECT_EQ(event.at("type"), "PRESENCE_IN_AOI_REPORT");
    EXPECT_EQ(event.at("areaList").front().at("presenceInfo").at("trackingAreaList"),
              json::array({tai("00000A")}))
        << "what is asked for and allowed";
    EXPECT_EQ(event.at("notifyForSupiList"), json::array({kUe}));
    EXPECT_TRUE(at_pcf.empty()) << "it is not there";
    EXPECT_TRUE(told.empty());

    moves(id, kUe, "IN_AREA");
    ASSERT_EQ(at_pcf.size(), 1U);
    EXPECT_EQ(param_of(at_pcf[0]).at("asTimeDistInd"), true);
    moves(id, kUe, "OUT_OF_AREA");
    ASSERT_EQ(at_pcf.size(), 2U);
    EXPECT_EQ(at_pcf[1].method, "PATCH");
    EXPECT_EQ(param_of(at_pcf[1]), (json{{"asTimeDistInd", false}}));
    ASSERT_EQ(told.size(), 2U);
    EXPECT_EQ(told[1].at("stateConfigs")[0].at("event"), "ASTI_DISABLED");

    allowed[kUe]["coverageArea"] = json::array({tai("000009")});
    EXPECT_EQ(asti.replace(id, body).status, 403) << "no common area";
}

TEST_F(TsctsfTime, AnAmfThatComesLaterIsAskedToo) {
    auto body = wanted({{"supis", {kUe}}});
    body["covReq"] = json::array({{{"tacList", {"000001"}}}});
    amfs = std::nullopt; // the NRF gives no answer
    const auto id = created(body);
    EXPECT_TRUE(at_amf.empty());
    amfs = {{{.instance = "amf1", .root = "https://amf1"}}};
    inside = {kUe};
    asti.refresh();
    EXPECT_EQ(at_amf.size(), 1U);
    ASSERT_EQ(at_pcf.size(), 1U) << "its first report says that the UE is there";
    asti.refresh();
    EXPECT_EQ(at_amf.size(), 1U);
    amfs = std::nullopt;
    asti.refresh();
    EXPECT_EQ(at_amf.size(), 1U) << "no answer is no news";
    asti.remove(id);
    EXPECT_EQ(at_amf.back().method, "DELETE");
    EXPECT_EQ(at_amf.back().url, "https://amf1/namf-evts/v1/subscriptions/1");
}

TEST_F(TsctsfTime, AUeThatRegistersLaterGetsItThenAndAgain) {
    registered.clear();
    created(wanted({{"supis", {kUe}}}));
    EXPECT_TRUE(at_pcf.empty());
    asti.pcf_for_ue(kUe, {{"eventNotifs", json::array({here_event()})}});
    ASSERT_EQ(at_pcf.size(), 1U);
    // It leaves and comes back.
    asti.pcf_for_ue(kUe,
                    {{"eventNotifs", json::array({{{"event", "PCF_UE_BINDING_DEREGISTRATION"}}})}});
    ASSERT_EQ(told.size(), 2U);
    EXPECT_EQ(told[1].at("stateConfigs")[0].at("event"), "ASTI_DISABLED");
    asti.pcf_for_ue(kUe, {{"eventNotifs", json::array({here_event()})}});
    EXPECT_EQ(at_pcf.back().method, "POST");
    EXPECT_EQ(told.back().at("stateConfigs")[0].at("event"), "ASTI_ENABLED");
    const std::vector<std::pair<std::string, bool>> all{{kUe, true}, {kUe, false}, {kUe, true}};
    EXPECT_EQ(clocks, all);
}

TEST_F(TsctsfTime, AContextThatThePcfEndsIsDeletedAndAskedForAgain) {
    const auto id = created(wanted({{"supis", {kUe}}}));
    asti.pcf_ended(id, kUe, {{"appAmContextId", "other"}, {"termCause", "UE_DEREGISTERED"}});
    EXPECT_EQ(at_pcf.size(), 1U);
    asti.pcf_ended(id, kUe, {{"appAmContextId", "c1"}, {"termCause", "UE_DEREGISTERED"}});
    ASSERT_EQ(at_pcf.size(), 3U);
    EXPECT_EQ(at_pcf[1].method, "DELETE");
    EXPECT_EQ(at_pcf[2].method, "POST");
}

TEST_F(TsctsfTime, StartsAndEndsOnTime) {
    created(
        wanted({{"supis", {kUe}}},
               {{"asTimeDisEnabled", true},
                {"tempValidity",
                 {{"startTime", "2026-12-26T10:10:00Z"}, {"stopTime", "2026-12-26T10:20:00Z"}}}}));
    asti.tick();
    EXPECT_TRUE(at_pcf.empty());
    now += 10min;
    asti.tick();
    ASSERT_EQ(at_pcf.size(), 1U);
    now += 10min;
    asti.tick();
    ASSERT_EQ(told.size(), 2U);
    EXPECT_EQ(told[1].at("stateConfigs")[0].at("event"), "ASTI_DISABLED");
    EXPECT_EQ(at_pcf.back().method, "DELETE");
    EXPECT_EQ(at_bsf.back().method, "DELETE") << "the configuration is gone";
}

TEST_F(TsctsfTime, APcfThatRefusesIsAskedAgain) {
    pcf_status = 500;
    created(wanted({{"supis", {kUe}}}));
    EXPECT_TRUE(told.empty());
    pcf_status = 0;
    asti.tick();
    EXPECT_EQ(told.size(), 1U);
    const auto before = at_pcf.size();
    asti.tick();
    EXPECT_EQ(at_pcf.size(), before);
}

TEST_F(TsctsfTime, AReplacementKeepsWhatIsTheSame) {
    const auto id = created(wanted({{"supis", {kUe}}}));
    const auto resp = asti.replace(
        id, wanted({{"supis", {kUe2}}}, {{"asTimeDisEnabled", true}, {"timeSyncErrBdgt", 700}}));
    EXPECT_EQ(resp.status, 200);
    ASSERT_EQ(at_pcf.size(), 3U);
    EXPECT_EQ(at_pcf[1].method, "DELETE");
    EXPECT_EQ(at_pcf[2].body.at("supi"), kUe2);
    asti.replace(id, wanted({{"supis", {kUe2}}}, {{"asTimeDisEnabled", false}}));
    ASSERT_EQ(at_pcf.size(), 4U);
    EXPECT_EQ(at_pcf[3].method, "PATCH");
    EXPECT_EQ(param_of(at_pcf[3]), (json{{"asTimeDistInd", false}}));
}

TEST(TsctsfAmfs, OnlyThoseThatMayServeTheArea) {
    const auto amf = [](const char* id, json info) {
        json profile{{"nfInstanceId", id},
                     {"nfStatus", "REGISTERED"},
                     {"ipv4Addresses", {"10.0.0.1"}},
                     {"nfServiceList",
                      {{"1",
                        {{"serviceName", "namf-evts"},
                         {"scheme", "https"},
                         {"nfServiceStatus", "REGISTERED"},
                         {"ipEndPoints", json::array({{{"port", 7778}}})}}}}}};
        if (!info.is_null()) {
            profile["amfInfo"] = std::move(info);
        }
        return profile;
    };
    const json found{{"nfInstances",
                      {amf("a", nullptr),
                       amf("b", {{"taiList", json::array({tai("000001")})}}),
                       amf("c", {{"taiList", json::array({tai("000002")})}})}}};
    std::vector<std::string> names;
    for (const auto& one : tsctsf::amfs_serving(found, json::array({tai("000001")}), "namf-evts")) {
        names.push_back(one.instance);
        EXPECT_EQ(one.root, "https://10.0.0.1:7778");
    }
    EXPECT_EQ(names, (std::vector<std::string>{"a", "b"}));
}

// --- the PCF for the UE ---

TEST(PcfAccessTime, AnyThatWantsItGetsItAndTheMostExactCounts) {
    pcf::AccessTime time;
    EXPECT_FALSE(time.has_association(kUe));
    EXPECT_TRUE(time.associated("a1", kUe, "https://amf/n").first);
    EXPECT_TRUE(time.has_association(kUe));
    auto update = time.set("c1", kUe, "https://t/1", {{"asTimeDistInd", false}});
    ASSERT_TRUE(update.has_value());
    EXPECT_EQ(update->notification_uri, "https://amf/n");
    EXPECT_EQ(update->param.at("asTimeDistInd"), false);
    update = time.set("c2", kUe, "https://t/2", {{"asTimeDistInd", true}, {"uuErrorBudget", 900}});
    ASSERT_TRUE(update.has_value());
    EXPECT_EQ(update->param.at("uuErrorBudget"), 900);
    update = time.set("c3", kUe, "https://t/3", {{"asTimeDistInd", true}, {"uuErrorBudget", 500}});
    ASSERT_TRUE(update.has_value());
    EXPECT_EQ(update->param.at("uuErrorBudget"), 500);
    EXPECT_FALSE(time.remove("c2").has_value()) << "nothing changes";
    // A new association starts with it; with the last one the contexts end.
    EXPECT_EQ(time.associated("a2", kUe, "https://amf2/n").param.at("uuErrorBudget"), 500);
    EXPECT_FALSE(time.ended("a1").last);
    const auto end = time.ended("a2");
    EXPECT_TRUE(end.last);
    EXPECT_EQ(end.contexts.size(), 2U);
    EXPECT_FALSE(time.has_association(kUe));
}

// --- the AMF ---

TEST(AmfAccessTime, WhatTheGnbIsTold) {
    EXPECT_EQ(amf::access_time_of({{"rfsp", 1}}), std::nullopt);
    EXPECT_EQ(amf::access_time_of(
                  {{"asTimeDisParam", {{"asTimeDistInd", true}, {"uuErrorBudget", 900}}}}),
              (amf::AccessTime{.enabled = true, .error_budget_ns = 900}));
    EXPECT_EQ(amf::access_time_of({{"asTimeDisParam", {{"asTimeDistInd", false}}}}),
              amf::AccessTime{});
    EXPECT_FALSE(amf::ngap::encode_policy_change(
                     1, 2, std::nullopt, amf::AccessTime{.enabled = true, .error_budget_ns = 900})
                     .empty());
}

// --- the NEF ---

namespace {

class NefTime : public ::testing::Test {
protected:
    nef::AfDocumentStore store{{.max_entries = 10, .max_per_consumer = 10}};
    std::vector<std::tuple<std::string, std::string, json>> sent;
    std::vector<std::pair<std::string, json>> told;
    std::optional<ClientResponse> next; // instead of the usual answer
    nef::TimeDistribution time{
        "https://tsctsf.test",
        "https://nef.test",
        store,
        [this](const std::string& method,
               const std::string& url,
               const std::string& body) -> std::optional<ClientResponse> {
            sent.emplace_back(method, url, body.empty() ? json() : json::parse(body));
            if (next) {
                return *std::exchange(next, std::nullopt);
            }
            if (url.ends_with("/retrieve")) {
                return answer(200, {{"inactiveGpsis", {"msisdn-1"}}});
            }
            return method == "POST"
                       ? answer(201, json::object(), "/ntsctsf-asti/v1/configurations/t1")
                   : method == "PUT" ? answer(200, json::object())
                                     : answer(204);
        },
        [this](const std::string&, const std::string& url, const json& body) {
            told.emplace_back(url, body);
        }};

    static json wanted() {
        return {
            {"gpsis", {"msisdn-1"}},
            {"asTimeDisParam", {{"asTimeDisEnabled", true}, {"timeSyncErrBdgt", 900}}},
            {"coverageArea", {{"trackingAreaList", json::array({tai("000001"), tai("000002")})}}},
            {"astiNotifUri", "https://af.test/n"},
            {"astiNotifId", "af-1"},
            {"suppFeat", "1f"}};
    }
    sbi_core::http2::Response create(const json& body, std::string& id) {
        id = store.create("af1", body, "c").value();
        return time.create("af1", id, body);
    }
    static constexpr const char* kAtTsctsf =
        "https://tsctsf.test/ntsctsf-asti/v1/configurations/t1";
};

} // namespace

TEST_F(NefTime, TheTsctsfGetsItAndTheAfHearsOfIt) {
    std::string id;
    const auto resp = create(wanted(), id);
    ASSERT_EQ(resp.status, 201) << resp.body;
    EXPECT_EQ(resp.headers.find("location")->second,
              "https://nef.test/3gpp-asti/v1/af1/configurations/" + id);
    EXPECT_EQ(json::parse(resp.body).at("suppFeat"), "b");
    const auto& body = std::get<2>(sent.at(0));
    EXPECT_EQ(body.at("gpsis"), json::array({"msisdn-1"}));
    EXPECT_EQ(body.at("covReq"),
              json::array({{{"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                            {"tacList", {"000001", "000002"}}}}));
    EXPECT_EQ(body.at("astiNotifUri"), "https://nef.test/nnef-callback/v1/asti-notify/af1/" + id);

    const json state{{"gpsi", "msisdn-1"}, {"event", "ASTI_ENABLED"}};
    const json unnamed{{"supi", kUe}, {"event", "ASTI_ENABLED"}};
    EXPECT_EQ(
        time.notified("af1", id, {{"astiNotifId", id}, {"stateConfigs", {state, unnamed}}}).status,
        204);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].first, "https://af.test/n");
    EXPECT_EQ(told[0].second,
              (json{{"astiNotifId", "af-1"}, {"stateConfigs", json::array({state})}}))
        << "never a SUPI";
    EXPECT_EQ(time.notified("af2", id, {{"stateConfigs", json::array()}}).status, 404);

    EXPECT_EQ(json::parse(time.status({{"gpsis", {"msisdn-1"}}}).body),
              (json{{"inactiveUes", {"msisdn-1"}}}));

    EXPECT_EQ(time.replace("af1", id, wanted()).status, 200);
    EXPECT_EQ(std::get<1>(sent.back()), kAtTsctsf);
    next = answer(404); // it ended there
    EXPECT_EQ(time.replace("af1", id, wanted()).status, 200);
    EXPECT_EQ(std::get<0>(sent.back()), "POST");

    next = answer(503);
    EXPECT_EQ(time.remove("af1", id).status, 500);
    next = answer(404);
    EXPECT_EQ(time.remove("af1", id).status, 204);
    EXPECT_EQ(time.remove("af1", id).status, 404);
}

TEST_F(NefTime, ARefusalKeepsNothing) {
    std::string id;
    next = answer(403, {{"cause", "UE_SERVICE_NOT_AUTHORIZED"}});
    const auto resp = create(wanted(), id);
    EXPECT_EQ(resp.status, 403);
    EXPECT_EQ(json::parse(resp.body).at("cause"), "UE_SERVICE_NOT_AUTHORIZED");
    EXPECT_FALSE(store.get("af1", id).has_value());

    auto body = wanted();
    body["coverageArea"] = {{"countries", {"999"}}};
    sent.clear();
    EXPECT_EQ(create(body, id).status, 400);
    body = wanted();
    body["exterGroupId"] = "g@x";
    EXPECT_EQ(create(body, id).status, 400);
    EXPECT_TRUE(sent.empty());
}
