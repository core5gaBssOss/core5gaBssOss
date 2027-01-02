// ADR-1094: group identities (TMGI) of multicast and broadcast services, TS 23.247 7.1.1.
// ADR-1095: their sessions, 7.1.1.2 to 7.1.1.7.
// First the rules, then an application function through the real nef, nrf and mbsmf over mTLS with
// OAuth2; what the MB-SMF gave out outlives a restart of it.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS29522_MBSSession.hpp"
#include "TS29522_MBSTMGI.hpp"
#include "TS29532_Nmbsmf_MBSSession.hpp"
#include "TS29537_Npcf_MBSPolicyControl.hpp"
#include "mbs_policy/decision.hpp"
#include "mbs_tmgi.hpp"
#include "sessions.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "tmgis.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

json range(const std::string& first, const std::string& last, const std::string& mnc = "70") {
    return {{"mcc", "999"}, {"mnc", mnc}, {"first_service_id", first}, {"last_service_id", last}};
}
json tmgi(const std::string& id, const std::string& mnc = "70") {
    return {{"mbsServiceId", id}, {"plmnId", {{"mcc", "999"}, {"mnc", mnc}}}};
}

class MbsmfTmgis : public ::testing::Test {
protected:
    // Four identities: two of each of two networks.
    const std::vector<mbsmf::TmgiRange> ranges_ = *mbsmf::parse_ranges(
        json::array({range("00000E", "00000F"), range("ABCDEF", "ABCDF0", "701")}));
    const mbsmf::Tmgis::Limits limits_{.lifetime = 100s, .most = 4, .most_per_consumer = 3};
    const mbsmf::Time start_{1'000'000s};
    Memory memory_;
    mbsmf::Tmgis tmgis_{memory_, ranges_, limits_};
};

TEST(MbsmfRanges, MustBeReadableAndApart) {
    EXPECT_TRUE(mbsmf::parse_ranges(json::array({range("000000", "FFFFFF")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array()).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000002", "000001")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("1", "000001")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("00000G", "00000H")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000001", "000002", "7")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000001", "000005"), range("000005", "9")}))
                     .has_value());
    EXPECT_FALSE(
        mbsmf::parse_ranges(json::array({range("000001", "000005"), range("000005", "000009")}))
            .has_value());
    EXPECT_TRUE(mbsmf::parse_ranges(
                    json::array({range("000001", "000005"), range("000005", "000009", "71")}))
                    .has_value())
        << "another network";
}

TEST_F(MbsmfTmgis, AreGivenOutOnceAndAllOrNone) {
    const auto three = tmgis_.allocate("nef", 3, start_);
    ASSERT_TRUE(three.has_value());
    EXPECT_EQ(three->tmgis, json::array({tmgi("00000E"), tmgi("00000F"), tmgi("ABCDEF", "701")}));
    EXPECT_EQ(three->until, start_ + 100s);
    const auto too_many = tmgis_.allocate("nef", 1, start_);
    ASSERT_FALSE(too_many.has_value()) << "three for each consumer";
    EXPECT_EQ(too_many.error().status, 403);
    const auto none = tmgis_.allocate("mbsf", 2, start_);
    ASSERT_FALSE(none.has_value()) << "one is left";
    EXPECT_EQ(none.error().cause, "INSUFFICIENT_RESOURCES");
    EXPECT_EQ(tmgis_.in_use(start_), 3U);
    EXPECT_EQ(tmgis_.allocate("mbsf", 1, start_)->tmgis, json::array({tmgi("ABCDF0", "701")}));
    for (const int number : {0, -1, 256}) {
        EXPECT_EQ(tmgis_.allocate("other", number, start_).error().cause, "MANDATORY_IE_INCORRECT");
    }
}

TEST_F(MbsmfTmgis, EndByThemselvesUnlessTheyGetANewLifetime) {
    const auto two = tmgis_.allocate("nef", 2, start_)->tmgis;
    const auto again = tmgis_.refresh(json::array({tmgi("00000e")}), start_ + 99s);
    ASSERT_TRUE(again.has_value()) << "small letters are the same identity";
    EXPECT_EQ(again->until, start_ + 199s);
    EXPECT_EQ(again->tmgis, json::array({tmgi("00000E")}));
    EXPECT_EQ(tmgis_.in_use(start_ + 100s), 1U);
    const auto late = tmgis_.refresh(two, start_ + 101s);
    ASSERT_FALSE(late.has_value());
    EXPECT_EQ(late.error().status, 404);
    EXPECT_EQ(late.error().cause, "UNKNOWN_TMGI");
    EXPECT_EQ(tmgis_.in_use(start_ + 199s), 0U) << "the refused request changed nothing";
}

TEST_F(MbsmfTmgis, AreGivenBackAndUsedAgainAsLateAsPossible) {
    const auto two = tmgis_.allocate("nef", 2, start_)->tmgis;
    ASSERT_TRUE(tmgis_.allocate("mbsf", 1, start_).has_value());
    EXPECT_EQ(tmgis_.deallocate(json::array({two[0], tmgi("123456")}), start_)->cause,
              "UNKNOWN_TMGI");
    EXPECT_EQ(tmgis_.in_use(start_), 3U) << "all or none";
    EXPECT_FALSE(tmgis_.deallocate(json::array({two[0]}), start_).has_value());
    EXPECT_EQ(tmgis_.allocate("nef", 1, start_)->tmgis, json::array({tmgi("ABCDF0", "701")}))
        << "not the one just given back";
    tmgis_.deallocate_all("nef", start_);
    EXPECT_EQ(tmgis_.in_use(start_), 1U) << "the one of the other consumer";
}

TEST_F(MbsmfTmgis, AreKnownAfterARestart) {
    ASSERT_TRUE(tmgis_.allocate("nef", 2, start_).has_value());
    mbsmf::Tmgis later(memory_, ranges_, limits_);
    EXPECT_EQ(later.allocate("mbsf", 1, start_ + 1s)->tmgis, json::array({tmgi("ABCDEF", "701")}));
    EXPECT_FALSE(later.allocate("nef", 2, start_ + 1s).has_value()) << "it still counts them";
    EXPECT_TRUE(later.refresh(json::array({tmgi("00000E")}), start_ + 1s).has_value());
}

TEST_F(MbsmfTmgis, HaveANewLifetimeWhenTheSettingChanges) {
    tmgis_.set({.lifetime = 10s, .most = 4, .most_per_consumer = 1});
    EXPECT_EQ(tmgis_.allocate("nef", 1, start_)->until, start_ + 10s);
    EXPECT_FALSE(tmgis_.allocate("nef", 1, start_).has_value());
}

// --- the quality of a session, TS 23.247 6.14 and TS 29.537 5.3.6.2.3 ---

mbs_policy::Rules the_rules() {
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/mbsmf.json");
    return mbs_policy::rules_of(json::parse(in));
}
json service(const std::vector<json>& components) {
    json out{{"mbsMediaComps", json::object()}};
    int number = 0;
    for (auto one : components) {
        one["mbsMedCompNum"] = ++number;
        out["mbsMediaComps"][std::to_string(number)] = one;
    }
    return out;
}

TEST(MbsPolicy, ReadsAndWritesBitRates) {
    EXPECT_EQ(mbs_policy::bits_per_second("1.5 Mbps"), 1'500'000U);
    EXPECT_EQ(mbs_policy::bits_per_second("128 Kbps"), 128'000U);
    for (const char* wrong : {"", "5", "5Mbps", " Mbps", "5 mbps", "1.2.3 Gbps", "-1 bps"}) {
        EXPECT_FALSE(mbs_policy::bits_per_second(wrong).has_value()) << wrong;
    }
    EXPECT_EQ(mbs_policy::bit_rate(1'500'000), "1500 Kbps");
    EXPECT_EQ(mbs_policy::bit_rate(12'000'000), "12 Mbps");
}

TEST(MbsPolicy, GivesWhatTheOperatorOffers) {
    const auto decision = mbs_policy::decide(
        the_rules(),
        service({{{"mbsMediaInfo", {{"mbsMedType", "VIDEO"}, {"maxReqMbsBwDl", "8 Mbps"}}},
                  {"mbsFlowDescs", json::array({"permit out udp from 10.1.1.1 to 232.0.0.1"})}},
                 {{"qosRef", "radio"}},
                 {{"qosRef", "files"}}}));
    ASSERT_TRUE(decision.has_value()) << decision.error().why;
    EXPECT_NO_THROW(decision->get<sbi_gen::MbsPolicyDecision>());
    const auto& qos = decision->at("mbsQosDecs");
    EXPECT_EQ(qos.at("qos-1").at("5qi"), 4);
    EXPECT_EQ(qos.at("qos-1").at("gbrDl"), "5 Mbps");
    EXPECT_EQ(qos.at("qos-1").at("mbrDl"), "8 Mbps");
    EXPECT_EQ(qos.at("qos-2").at("arp").at("priorityLevel"), 8);
    EXPECT_FALSE(qos.at("qos-3").contains("gbrDl")) << "5QI 9 guarantees nothing";
    EXPECT_EQ(decision->at("authMbsSessAmbr"), "28384 Kbps");
    EXPECT_EQ(decision->at("mbsPccRules").at("rule-1").at("mbsDlIpFlowInfo").size(), 1U);
}

TEST(MbsPolicy, RefusesWhatItCannotOrMayNotGive) {
    const auto cause = [](const json& wanted) {
        const auto decision = mbs_policy::decide(the_rules(), wanted);
        return decision.has_value() ? std::string("none") : decision.error().cause;
    };
    EXPECT_EQ(cause(service({{{"qosRef", "cinema"}}})), "INVALID_MBS_SERVICE_INFO");
    EXPECT_EQ(cause(service({json::object()})), "INVALID_MBS_SERVICE_INFO");
    EXPECT_EQ(cause(service({{{"mbsQoSReq", {{"5qi", 1}}}}})), "INVALID_MBS_SERVICE_INFO")
        << "5QI 1 needs a rate";
    EXPECT_EQ(
        cause(service(
            {{{"mbsQoSReq", {{"5qi", 1}, {"guarBitRate", "2 Mbps"}, {"maxBitRate", "1 Mbps"}}}}})),
        "INVALID_MBS_SERVICE_INFO");
    EXPECT_EQ(cause(service(
                  {{{"mbsMediaInfo", {{"mbsMedType", "VIDEO"}, {"maxReqMbsBwDl", "13 Mbps"}}}}})),
              "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    EXPECT_EQ(cause(service({{{"mbsQoSReq", {{"5qi", 9}, {"maxBitRate", "51 Mbps"}}}}})),
              "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    EXPECT_EQ(cause(service({{{"qosRef", "files"}}, {{"qosRef", "files"}}, {{"qosRef", "files"}}})),
              "MBS_SERVICE_INFO_NOT_AUTHORIZED")
        << "60 Mbit/s together";
    auto two = json::parse(R"([{"name":"a","five_qi":9,"priority":1,"max_mbit_per_s":1}])");
    EXPECT_TRUE(mbs_policy::parse_qualities(two).has_value());
    two.push_back(two[0]);
    EXPECT_FALSE(mbs_policy::parse_qualities(two).has_value());
    two[1]["name"] = "b";
    two[1]["guaranteed_mbit_per_s"] = 2;
    EXPECT_FALSE(mbs_policy::parse_qualities(two).has_value());
}

// --- sessions, TS 29.532 5.3.2 ---

json a_tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}
json tais(const std::vector<std::string>& tacs) {
    auto out = json::array();
    for (const auto& tac : tacs) {
        out.push_back(a_tai(tac));
    }
    return {{"taiList", out}};
}

class MbsmfSessions : public ::testing::Test {
protected:
    using Sessions = mbsmf::Sessions;
    json broadcast(const json& more = json::object()) const {
        json out{{"serviceType", "BROADCAST"}, {"tmgiAllocReq", true}};
        out.update(more);
        return out;
    }
    std::string cause(const json& wanted) {
        const auto made = sessions_->create("nef", wanted, start_);
        return made.has_value() ? "none" : made.error().cause;
    }
    std::vector<json> told() {
        const std::lock_guard lock(mutex_);
        return told_;
    }
    void start(nf_config::StateMap& kept, nf_config::StateMap& subscriptions) {
        sessions_.reset();
        news_.reset();
        news_.emplace(
            subscriptions,
            ue_tracking::Mailbox::Settings{.most = 2, .longest = 1h, .again = 20ms},
            [this](const std::string&, const std::string& uri, const json& notification) {
                const std::lock_guard lock(mutex_);
                told_.push_back({{"uri", uri}, {"body", notification}});
                return true;
            },
            [](const std::string&, const json& some) { return mbsmf::status_notification(some); });
        sessions_.emplace(
            kept,
            Sessions::Settings{.most = 3,
                               .areas = json::array({a_tai("000001"), a_tai("00000A")}),
                               .frequency_areas = {{.id = "0000A1", .tai = a_tai("000001")},
                                                   {.id = "0000A2", .tai = a_tai("00000a")}}},
            tmgis_,
            mbsmf::Policies{
                .create = [this](const json& context)
                    -> tl::expected<mbsmf::Policies::Made, mbsmf::Refusal> {
                    asked_.push_back(context);
                    if (refuse_) {
                        return tl::unexpected(mbsmf::Refusal{
                            .status = 403, .cause = "MBS_POLICY_CONTEXT_DENIED", .why = ""});
                    }
                    return mbsmf::Policies::Made{.ref = "p", .decision = json()};
                },
                .update = [this](const std::string&,
                                 const json& change) -> tl::expected<json, mbsmf::Refusal> {
                    asked_.push_back(change);
                    return json();
                },
                .remove = [this](const std::string&) { ++removed_; }},
            *news_);
    }
    void SetUp() override { start(memory_, subscriptions_); }

    Memory memory_, subscriptions_, identities_;
    const mbsmf::Time start_ =
        std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    mbsmf::Tmgis tmgis_{identities_,
                        {{.mcc = "999", .mnc = "70", .first = 1, .last = 100}},
                        {.lifetime = 100s, .most = 50, .most_per_consumer = 50}};
    std::vector<json> asked_;
    bool refuse_ = false;
    int removed_ = 0;
    std::mutex mutex_;
    std::vector<json> told_;
    std::optional<ue_tracking::Mailbox> news_;
    std::optional<Sessions> sessions_;
};

TEST_F(MbsmfSessions, AreMadeWithAnIdentityAnAreaAndAPolicy) {
    const auto made = sessions_->create(
        "nef", broadcast({{"mbsServiceArea", tais({"000001", "000077"})}, {"dnn", "tv"}}), start_);
    ASSERT_TRUE(made.has_value()) << made.error().why;
    EXPECT_NO_THROW(made->session.get<sbi_gen::ExtMbsSession>());
    EXPECT_EQ(made->session.at("redMbsServArea"), tais({"000001"})) << "the part that it serves";
    EXPECT_EQ(made->session.at("mbsFsaIdList"), json::array({"0000A1"}));
    EXPECT_EQ(made->session.at("mbsSessionId").at("tmgi"), made->session.at("tmgi"));
    EXPECT_TRUE(made->session.contains("expirationTime"));
    EXPECT_FALSE(made->session.contains("dnn")) << "writeOnly";
    EXPECT_EQ(asked_.at(0).at("dnn"), "tv");
    EXPECT_NO_THROW(asked_.at(0).get<sbi_gen::MbsPolicyCtxtData>());
    EXPECT_FALSE(sessions_->release(made->ref, start_).has_value());
    EXPECT_EQ(removed_, 1);
    EXPECT_EQ(sessions_->release(made->ref, start_)->cause, "UNKNOWN_MBS_SESSION");
}

TEST_F(MbsmfSessions, AreRefusedWithTheCauseOfTheStandard) {
    EXPECT_EQ(cause({{"serviceType", "BROADCAST"}}), "MANDATORY_IE_MISSING");
    EXPECT_EQ(cause(broadcast({{"locationDependent", true}})), "MANDATORY_IE_MISSING");
    EXPECT_EQ(cause(broadcast({{"mbsServiceArea", tais({"000077"})}})),
              "MBS_POLICY_CONTEXT_DENIED");
    EXPECT_EQ(cause(broadcast({{"terminationTime", "2020-01-01T00:00:00Z"}})),
              "OPTIONAL_IE_INCORRECT");
    const json tmgi = tmgis_.allocate("nef", 1, start_)->tmgis.at(0);
    auto other = tmgi;
    other["mbsServiceId"] = "000063";
    const auto with = [](const json& one) {
        return json{{"serviceType", "MULTICAST"}, {"mbsSessionId", {{"tmgi", one}}}};
    };
    EXPECT_EQ(cause(with(other)), "UNKNOWN_TMGI");
    EXPECT_EQ(cause(with(tmgi)), "none");
    EXPECT_EQ(cause(with(tmgi)), "MBS_SESSION_ALREADY_CREATED");
    refuse_ = true;
    const auto before = tmgis_.in_use(start_);
    EXPECT_EQ(cause(broadcast()), "MBS_POLICY_CONTEXT_DENIED");
    EXPECT_EQ(tmgis_.in_use(start_), before) << "the identity is given back";
    refuse_ = false;
    EXPECT_EQ(cause(broadcast()), "none");
    EXPECT_EQ(cause(broadcast()), "none");
    EXPECT_EQ(cause(broadcast()), "INSUFFICIENT_RESOURCES");
}

TEST_F(MbsmfSessions, OfOneIdentityCanHaveAnAreaEach) {
    const json tmgi = tmgis_.allocate("nef", 1, start_)->tmgis.at(0);
    const auto in = [&](const json& area) {
        return json{{"serviceType", "BROADCAST"},
                    {"locationDependent", true},
                    {"mbsSessionId", {{"tmgi", tmgi}}},
                    {"mbsServiceArea", area}};
    };
    const json cell{{"ncgiList",
                     json::array({{{"tai", a_tai("000001")},
                                   {"cellList",
                                    json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                                  {"nrCellId", "000000001"}}})}}})}};
    const auto first = sessions_->create("nef", in(tais({"000001"})), start_);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->session.at("areaSessionId"), 1);
    EXPECT_EQ(asked_.at(0).at("areaSessPolId"), 1);
    EXPECT_EQ(cause(in(tais({"000001"}))), "MBS_SESSION_ALREADY_CREATED");
    EXPECT_EQ(cause(in(tais({"000001", "00000a"}))), "OVERLAPPING_MBS_SERVICE_AREA");
    EXPECT_EQ(cause(in(cell)), "OVERLAPPING_MBS_SERVICE_AREA") << "a cell of that tracking area";
    const auto second = sessions_->create("nef", in(tais({"00000A"})), start_);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->session.at("areaSessionId"), 2);
    const auto wider = sessions_->update(second->ref,
                                         json::array({{{"op", "replace"},
                                                       {"path", "/mbsServiceArea"},
                                                       {"value", tais({"00000A", "000001"})}}}),
                                         start_);
    ASSERT_FALSE(wider.has_value());
    EXPECT_EQ(wider.error().cause, "OVERLAPPING_MBS_SERVICE_AREA");
    const json subscription{{"mbsSessionId", {{"tmgi", tmgi}}},
                            {"areaSessionId", 3},
                            {"notifyUri", "x"},
                            {"eventList", json::array()}};
    EXPECT_EQ(sessions_->subscribe("nef", subscription, start_).error().cause,
              "UNKNOWN_MBS_SERVICE_AREA");
}

TEST_F(MbsmfSessions, AreChangedOnlyWhereTheStandardAllowsIt) {
    const auto made = sessions_->create("nef", broadcast(), start_);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(made->session.at("mbsFsaIdList"), json::array({"0000A1", "0000A2"}));
    const auto change = [&](const std::string& path, const json& value) {
        return sessions_->update(
            made->ref, json::array({{{"op", "add"}, {"path", path}, {"value", value}}}), start_);
    };
    EXPECT_EQ(change("/serviceType", "MULTICAST").error().cause, "MODIFICATION_NOT_ALLOWED");
    EXPECT_EQ(change("/activityStatus", "INACTIVE").error().cause, "MODIFICATION_NOT_ALLOWED")
        << "only of a multicast session";
    EXPECT_EQ(change("/mbsServInfo", 5).error().cause, "MANDATORY_IE_INCORRECT");
    const auto asked = asked_.size();
    const auto area = change("/mbsServiceArea", tais({"00000A"}));
    ASSERT_TRUE(area.has_value()) << area.error().why;
    EXPECT_FALSE(area->has_value()) << "nothing was made smaller";
    EXPECT_EQ(asked_.size(), asked) << "the PCF has nothing to do with the area";
    const auto smaller = change("/mbsServiceArea", tais({"00000A", "000099"}));
    ASSERT_TRUE(smaller.has_value() && smaller->has_value());
    EXPECT_EQ((*smaller)->at("redMbsServArea"), tais({"00000A"}));
    EXPECT_EQ((*smaller)->at("mbsFsaIdList"), json::array({"0000A2"}));
    EXPECT_TRUE(change("/contactPcfInd", true).has_value());
    EXPECT_EQ(asked_.back(), json::object());
    EXPECT_TRUE(change("/mbsServInfo", service({{{"qosRef", "radio"}}})).has_value());
    EXPECT_TRUE(asked_.back().contains("mbsServInfo"));
    EXPECT_EQ(asked_.size(), asked + 2);
}

TEST_F(MbsmfSessions, EndWithTheirIdentityAndTellWhoAskedForIt) {
    const auto made = sessions_->create("nef", broadcast(), start_);
    ASSERT_TRUE(made.has_value());
    const json ssm{{"sourceIpAddr", {{"ipv4Addr", "10.1.1.1"}}},
                   {"destIpAddr", {{"ipv4Addr", "232.0.0.1"}}}};
    const auto hidden = sessions_->create(
        "nef", {{"serviceType", "MULTICAST"}, {"mbsSessionId", {{"ssm", ssm}}}}, start_);
    ASSERT_TRUE(hidden.has_value());
    EXPECT_FALSE(hidden->session.contains("tmgi")) << "nobody asked for one";
    const auto subscription = [&](const std::string& event) {
        return json{{"mbsSessionId", made->session.at("mbsSessionId")},
                    {"notifyUri", "https://nef/" + event},
                    {"notifyCorrelationId", "c"},
                    {"eventList", json::array({{{"eventType", event}}})}};
    };
    ASSERT_TRUE(sessions_->subscribe("nef", subscription("MBS_REL_TMGI_EXPIRY"), start_));
    ASSERT_TRUE(sessions_->subscribe("nef", subscription("BROADCAST_DELIVERY_STATUS"), start_));
    EXPECT_EQ(sessions_->subscribe("nef", subscription("x"), start_).error().cause,
              "INSUFFICIENT_RESOURCES");

    start(memory_, subscriptions_); // it knows all of that after a restart
    EXPECT_EQ(sessions_->count(), 2U);
    sessions_->sweep(start_ + 60s);
    EXPECT_EQ(sessions_->count(), 2U);
    sessions_->sweep(start_ + 120s);
    EXPECT_EQ(sessions_->count(), 1U) << "the MB-SMF renews the identity that nobody knows";
    EXPECT_EQ(removed_, 1);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !told().empty(); }, 5s));
    std::this_thread::sleep_for(100ms);
    ASSERT_EQ(told().size(), 1U) << "the other one asked for something else";
    EXPECT_EQ(told()[0].at("uri"), "https://nef/MBS_REL_TMGI_EXPIRY");
    EXPECT_NO_THROW(told()[0].at("body").get<sbi_gen::StatusNotifyReqData>());
    EXPECT_EQ(told()[0].at("body").at("eventList").at("notifyCorrelationId"), "c");
    EXPECT_FALSE(sessions_->release(hidden->ref, start_ + 120s).has_value());
    EXPECT_EQ(tmgis_.in_use(start_ + 120s), 0U);
}

TEST_F(MbsmfSessions, EndAtTheirTime) {
    const auto made = sessions_->create(
        "nef", broadcast({{"terminationTime", sbi_core::format_rfc3339(start_ + 30s)}}), start_);
    ASSERT_TRUE(made.has_value());
    sessions_->sweep(start_ + 29s);
    EXPECT_EQ(sessions_->count(), 1U);
    sessions_->sweep(start_ + 30s);
    EXPECT_EQ(sessions_->count(), 0U);
}

// --- which MB-SMF the NEF takes, TS 29.522 4.4.29.2.2 ---

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}
json an_mbsmf(const std::string& address, const json& info) {
    return {
        {"nfInstanceId", address},
        {"nfStatus", "REGISTERED"},
        {"mbSmfInfo", info},
        {"nfServices",
         json::array({{{"serviceName", "nmbsmf-tmgi"},
                       {"scheme", "https"},
                       {"ipEndPoints", json::array({{{"ipv4Address", address}, {"port", 1}}})}}})}};
}

TEST(NefMbsmfSelection, TakesTheOneThatServesTheWholeArea) {
    const json found{
        {"nfInstances",
         json::array({an_mbsmf("10.0.0.1", {{"taiList", json::array({tai("000001")})}}),
                      an_mbsmf("10.0.0.2",
                               {{"taiRangeList",
                                 json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                               {"tacRangeList",
                                                json::array({{{"start", "00000a"},
                                                              {"end", "00000F"}}})}}})}})})}};
    const auto area = [](std::vector<json> tais) { return json{{"taiList", tais}}; };
    EXPECT_EQ(*nef::mbsmf_for(found, json()), "https://10.0.0.1:1");
    EXPECT_EQ(*nef::mbsmf_for(found, area({tai("000001")})), "https://10.0.0.1:1");
    EXPECT_EQ(*nef::mbsmf_for(found, area({tai("00000B"), tai("00000f")})), "https://10.0.0.2:1");
    EXPECT_EQ(nef::mbsmf_for(found, area({tai("000001"), tai("00000B")})).error(),
              "MBS_SERVICE_AREA_TOO_LARGE");
    EXPECT_EQ(nef::mbsmf_for(found, area({tai("000077")})).error(),
              "MBS_SERVICE_AREA_NOT_SUPPORTED");
    const json cells{{"ncgiList", json::array({{{"tai", tai("000077")}, {"cellList", {}}}})}};
    EXPECT_EQ(nef::mbsmf_for(found, cells).error(), "MBS_SERVICE_AREA_NOT_SUPPORTED");
    const json everywhere{{"nfInstances", json::array({an_mbsmf("10.0.0.3", json::object())})}};
    EXPECT_EQ(*nef::mbsmf_for(everywhere, cells), "https://10.0.0.3:1") << "no list: all areas";
    EXPECT_EQ(nef::mbsmf_for({{"nfInstances", json::array()}}, json()).error(), "") << "none";
}

// --- the real programs ---

std::string clean_valkey() { // empty: there is none
    const char* env = std::getenv("MBSMF_REDIS_URL");
    const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
    try {
        sw::redis::Redis redis(url);
        std::vector<std::string> keys;
        redis.keys("mbsmf-test*", std::back_inserter(keys));
        for (const auto& key : keys) {
            redis.del(key);
        }
    } catch (const std::exception&) {
        return "";
    }
    return url;
}

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Mbsmf : public ::testing::Test {
protected:
    Mbsmf() : af_(ioc_, "127.0.0.1", 0, test_tls()) {
        af_.add_route("POST", "/over", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        af_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Mbsmf() override {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }

    void SetUp() override {
        const auto valkey = clean_valkey();
        if (valkey.empty()) {
            GTEST_SKIP() << "no Valkey";
        }
        settings("nef", "NEF_CONFIG_FILE", {{"store_sweep_interval_seconds", 1}});
        valkey_ = valkey;
        settings_of_mbsmf({"000001"});
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nef_.emplace(NEF_PATH);
        nf_test::wait_tcp_listening(7790);
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return allocate("nobody", {{"tmgiNumber", 1}}).status == 500; }, 20s))
            << "there is no MB-SMF yet";
        start_mbsmf();
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return allocate("nobody", {{"tmgiNumber", 1}}).status == 200; }, 20s));
    }
    void TearDown() override {
        ::unsetenv("NEF_CONFIG_FILE");
        ::unsetenv("MBSMF_CONFIG_FILE");
    }
    void settings_of_mbsmf(const std::vector<std::string>& tacs) {
        auto areas = json::array();
        for (const auto& tac : tacs) {
            areas.push_back({{"mcc", "999"}, {"mnc", "70"}, {"tac", tac}});
        }
        settings("mbsmf",
                 "MBSMF_CONFIG_FILE",
                 {{"state_name", "mbsmf-test"},
                  {"redis_url", valkey_},
                  {"tmgi_lifetime_seconds", 4},
                  {"service_areas", areas}});
    }
    void start_mbsmf() {
        mbsmf_.emplace(MBSMF_PATH);
        nf_test::wait_tcp_listening(7862);
    }
    static void settings(const std::string& nf, const char* variable, const json& more) {
        std::ifstream in(std::string(CONFIG_TEMPLATES) + "/" + nf + ".json");
        auto config = json::parse(in);
        config.merge_patch(more);
        const auto file = std::string(::testing::TempDir()) + nf + "-mbs-test.json";
        std::ofstream(file) << config.dump();
        ::setenv(variable, file.c_str(), 1);
    }

    struct Answer {
        int status = 0;
        json body;
    };
    Answer send(const std::string& method, const std::string& url, const json& body = json()) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp.has_value()
                   ? Answer{static_cast<int>(resp->status), json::parse(resp->body, nullptr, false)}
                   : Answer{};
    }
    Answer allocate(const std::string& af, const json& params, const json& more = json::object()) {
        json body{{"afId", af}, {"tmgiParams", params}};
        body.update(more);
        return send("POST", "https://127.0.0.1:7790/3gpp-mbs-tmgi/v1/allocate", body);
    }
    Answer give_back(const std::string& af, const json& tmgis) {
        return send("POST",
                    "https://127.0.0.1:7790/3gpp-mbs-tmgi/v1/deallocate",
                    {{"afId", af}, {"tmgis", tmgis}});
    }
    std::vector<json> told() {
        const std::lock_guard lock(mutex_);
        return told_;
    }

    std::string valkey_;
    std::mutex mutex_;
    std::vector<json> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server af_;
    std::thread thread_;
    http2::Client client_{test_tls()};
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, mbsmf_;
};

TEST_F(Mbsmf, AnApplicationGetsGroupIdentitiesForATime) {
    const auto given = allocate(
        "radio",
        {{"tmgiNumber", 3}},
        {{"suppFeat", "3"},
         {"notificationUri", "https://127.0.0.1:" + std::to_string(af_.local_port()) + "/over"}});
    ASSERT_EQ(given.status, 200) << given.body;
    EXPECT_NO_THROW(given.body.get<sbi_gen::TmgiAllocResponse>());
    EXPECT_EQ(given.body.at("suppFeat"), "0");
    const auto tmgis = given.body.at("tmgiInfo").at("tmgiList");
    ASSERT_EQ(tmgis.size(), 3U);
    const auto until = [](const json& answer) {
        return *sbi_core::parse_rfc3339_to_time_t(
            answer.at("tmgiInfo").at("expirationTime").get<std::string>());
    };

    // Only its own, and only what exists.
    EXPECT_EQ(allocate("other", {{"tmgiList", tmgis}}).status, 404);
    const auto stranger = give_back("other", tmgis);
    EXPECT_EQ(stranger.status, 404);
    EXPECT_EQ(stranger.body.at("cause"), "UNKNOWN_TMGI");
    EXPECT_EQ(allocate("radio", {{"tmgiNumber", 1}, {"tmgiList", tmgis}}).status, 400);
    EXPECT_EQ(allocate("radio", json::object()).status, 400);
    const auto many = allocate("radio", {{"tmgiNumber", 256}});
    EXPECT_TRUE(many.status == 403 || many.status == 400) << many.status << many.body;

    // The MB-SMF starts again and still knows them.
    mbsmf_.reset();
    start_mbsmf();
    std::this_thread::sleep_for(1100ms);
    Answer again;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            again = allocate("radio", {{"tmgiList", json::array({tmgis[0], tmgis[1]})}});
            return again.status == 200;
        },
        3s))
        << again.status << again.body;
    EXPECT_GT(until(again.body), until(given.body));
    EXPECT_EQ(give_back("radio", json::array({tmgis[1]})).status, 204);
    EXPECT_EQ(give_back("radio", json::array({tmgis[1]})).status, 404);

    // The time is over: first for the one that was not refreshed, then for the other. The one that
    // was given back is not told.
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told().size() >= 2; }, 12s));
    std::set<json> over;
    for (const auto& one : told()) {
        EXPECT_NO_THROW(one.get<sbi_gen::ExpiryNotif>());
        over.insert(one.at("tmgis").begin(), one.at("tmgis").end());
    }
    EXPECT_EQ(over, (std::set<json>{tmgis[0], tmgis[2]}));
    EXPECT_EQ(allocate("radio", {{"tmgiList", json::array({tmgis[0]})}}).status, 404);
}

TEST_F(Mbsmf, TheAreaOfTheServiceMustBeServed) {
    const auto in = [&](const json& tais) {
        return allocate("radio", {{"tmgiNumber", 1}}, {{"mbsServiceArea", {{"taiList", tais}}}});
    };
    EXPECT_EQ(in(json::array({tai("000001")})).status, 200);
    const auto half = in(json::array({tai("000001"), tai("000002")}));
    EXPECT_EQ(half.status, 403);
    EXPECT_EQ(half.body.at("cause"), "MBS_SERVICE_AREA_TOO_LARGE");
    EXPECT_EQ(in(json::array({tai("000002")})).body.at("cause"), "MBS_SERVICE_AREA_NOT_SUPPORTED");

    // The same MB-SMF with a larger area: the NRF has to let it replace its profile.
    settings_of_mbsmf({"000001", "000002"});
    mbsmf_.reset();
    start_mbsmf();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return in(json::array({tai("000001"), tai("000002")})).status == 200; }, 10s));
}

// What another function of the core (MBSF) sees at the MB-SMF itself.
TEST_F(Mbsmf, AFunctionOfTheCoreAsksTheMbSmfItself) {
    const std::string tmgis = "https://127.0.0.1:7862/nmbsmf-tmgi/v1/tmgi";
    const auto given = send("POST", tmgis, {{"tmgiNumber", 2}});
    ASSERT_EQ(given.status, 200) << given.body;
    const auto list = given.body.at("tmgiList");
    const auto with = [&](const json& some) {
        return tmgis + "?tmgi-list=" + sbi_core::uri::encode_query_value(some.dump());
    };
    EXPECT_EQ(send("DELETE", with(json::array({list[0]}))).status, 204);
    const auto gone = send("DELETE", with(list));
    EXPECT_EQ(gone.status, 404);
    EXPECT_EQ(gone.body.at("cause"), "UNKNOWN_TMGI");
    EXPECT_EQ(send("DELETE", tmgis + "?tmgi-list=x").status, 400);
    EXPECT_EQ(send("DELETE", with(json::array())).status, 400);
    EXPECT_EQ(send("DELETE", tmgis).status, 204) << "all of the caller";
    EXPECT_EQ(send("DELETE", with(json::array({list[1]}))).status, 404);
    EXPECT_EQ(send("POST", tmgis, json::object()).status, 400);
    EXPECT_EQ(send("POST", tmgis, {{"tmgiNumber", 0}}).status, 403);
}

// An application makes, changes and ends a session: NEF, MB-SMF, NRF and PCF are the real programs.
TEST_F(Mbsmf, AnApplicationHasASessionWithAQuality) {
    const auto port = std::to_string(af_.local_port());
    const std::string nef = "https://127.0.0.1:7790/3gpp-mbs-session/v1/mbs-sessions";
    const auto make = [&](const json& more) {
        json session{{"serviceType", "BROADCAST"}, {"tmgiAllocReq", true}};
        session.update(more);
        return send("POST", nef, {{"afId", "tv"}, {"suppFeat", "2"}, {"mbsSession", session}});
    };
    const json film{{"mbsServInfo", service({{{"qosRef", "television"}}})}};
    EXPECT_EQ(make(film).status, 500) << "no PCF: no session";

    std::optional<nf_test::SpawnedProcess> pcf;
    pcf.emplace(PCF_PATH);
    nf_test::wait_tcp_listening(7783);
    Answer made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            auto wanted = film;
            wanted["mbsServiceArea"] = {{"taiList", json::array({tai("000001")})}};
            wanted["mbsSessionSubsc"] = {
                {"notifyUri", "https://127.0.0.1:" + port + "/over"},
                {"notifyCorrelationId", "film"},
                {"eventList", json::array({{{"eventType", "MBS_REL_TMGI_EXPIRY"}}})}};
            made = make(wanted);
            return made.status == 201;
        },
        20s))
        << made.body;
    EXPECT_NO_THROW(made.body.get<sbi_gen::MbsSessionCreateRsp>());
    const auto& session = made.body.at("mbsSession");
    const auto& subscription = session.at("mbsSessionSubsc");
    EXPECT_TRUE(subscription.contains("expiryTime"));
    EXPECT_EQ(
        send("GET",
             "https://127.0.0.1:7790" + subscription.at("mbsSessionSubscUri").get<std::string>())
            .status,
        200);

    const auto refused = make({{"mbsServInfo", service({{{"qosRef", "cinema"}}})}});
    EXPECT_EQ(refused.status, 400) << refused.body;
    EXPECT_EQ(refused.body.value("cause", ""), "INVALID_MBS_SERVICE_INFO") << "says the PCF";
    EXPECT_EQ(make({{"mbsServiceArea", {{"taiList", json::array({tai("000001"), tai("000002")})}}}})
                  .body.value("cause", ""),
              "MBS_SERVICE_AREA_TOO_LARGE");

    // A second one is changed and ended by the application.
    http2::ClientRequest post;
    post.method = "POST";
    post.url = nef;
    post.headers.emplace("content-type", "application/json");
    post.body = json{{"afId", "tv"},
                     {"suppFeat", "2"},
                     {"mbsSession", {{"serviceType", "BROADCAST"}, {"tmgiAllocReq", true}}}}
                    .dump();
    const auto second = client_.send(post);
    ASSERT_TRUE(second.has_value() && second->status == 201);
    const auto at = "https://127.0.0.1:7790" + second->headers.find("location")->second;
    const auto change = [&](const std::string& path, const json& value) {
        http2::ClientRequest req;
        req.method = "PATCH";
        req.url = at;
        req.headers.emplace("content-type", "application/json-patch+json");
        req.body = json::array({{{"op", "add"}, {"path", path}, {"value", value}}}).dump();
        const auto resp = client_.send(req);
        return resp.has_value()
                   ? Answer{static_cast<int>(resp->status), json::parse(resp->body, nullptr, false)}
                   : Answer{};
    };
    EXPECT_EQ(change("/mbsServInfo", service({{{"qosRef", "radio"}}})).status, 204);
    EXPECT_EQ(change("/mbsServInfo", service({{{"qosRef", "cinema"}}})).body.value("cause", ""),
              "INVALID_MBS_SERVICE_INFO");
    const auto smaller =
        change("/mbsServiceArea", {{"taiList", json::array({tai("000001"), tai("000002")})}});
    EXPECT_EQ(smaller.status, 200);
    EXPECT_NO_THROW(smaller.body.get<sbi_gen::MbsSessionUpdateResp>());
    EXPECT_EQ(smaller.body.at("reducedMbsServArea"),
              (json{{"taiList", json::array({tai("000001")})}}));
    EXPECT_EQ(change("/serviceType", "MULTICAST").status, 403);
    EXPECT_EQ(send("DELETE", at).status, 204);
    EXPECT_EQ(send("DELETE", at).body.value("cause", ""), "MBS_SESSION_CONTEXT_NOT_FOUND");

    // The first ends with its group identity, after 4 seconds, and the application hears of it.
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !told().empty(); }, 15s));
    const auto news = told()[0];
    EXPECT_NO_THROW(news.get<sbi_gen::MbsSessionStatusNotif>()) << news;
    EXPECT_EQ(news.at("eventList").value("notifyCorrelationId", ""), "film");
    EXPECT_EQ(news.at("eventList").at("eventReportList")[0].at("eventType"), "MBS_REL_TMGI_EXPIRY");
}

} // namespace
