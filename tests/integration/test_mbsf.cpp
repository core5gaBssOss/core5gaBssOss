// ADR-1099: planned broadcasts, TS 26.502 V19 4.6 and 5.3, TS 29.580 V19 5.2 and 5.3. The clock and
// the other functions are the test's own; the whole chain is in test_broadcast.cpp.

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp"
#include "TS29580_Nmbsf_MBSUserService.hpp"
#include "ingest_sessions.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using mbsf::Refusal;
using mbsf::Schedule;
using mbsf::Time;
using nlohmann::json;

const Time kNow{1'800'000'000s};
std::string at(std::chrono::seconds after) {
    return sbi_core::format_rfc3339(kNow + after);
}
json periods(const std::vector<std::pair<std::chrono::seconds, std::chrono::seconds>>& all) {
    auto out = json::array();
    for (const auto& [from, to] : all) {
        out.push_back({{"startTime", at(from)}, {"stopTime", at(to)}});
    }
    return out;
}

TEST(MbsfSchedule, KnowsPeriodsAndRepetitions) {
    const auto always = Schedule::of(json::object());
    EXPECT_TRUE(always->is_on(kNow));
    EXPECT_FALSE(always->is_over(kNow));

    const auto two = Schedule::of({{"actPeriods", periods({{100s, 200s}, {0s, 10s}})}});
    EXPECT_TRUE(two->is_on(kNow + 9s));
    EXPECT_FALSE(two->is_on(kNow + 10s));
    EXPECT_TRUE(two->is_on(kNow + 100s));
    EXPECT_FALSE(two->is_over(kNow + 199s));
    EXPECT_TRUE(two->is_over(kNow + 200s));
    EXPECT_EQ(two->span().start, kNow);
    EXPECT_EQ(two->span().end, kNow + 200s);

    const auto rule = [](int duration, int interval) {
        return Schedule::of(
            {{"actPeriodsRepRule",
              {{"startTime", at(0s)}, {"duration", duration}, {"repetitionInterval", interval}}}});
    };
    const auto daily = rule(3600, 86400);
    EXPECT_FALSE(daily->is_on(kNow - 1s));
    EXPECT_TRUE(daily->is_on(kNow + 86400s * 365 + 3599s));
    EXPECT_FALSE(daily->is_on(kNow + 86400s * 365 + 3600s));
    EXPECT_FALSE(daily->is_over(kNow + 86400s * 365));
    EXPECT_FALSE(rule(0, 10).has_value());
    EXPECT_FALSE(rule(11, 10).has_value());
    EXPECT_FALSE(Schedule::of({{"actPeriods", periods({{10s, 10s}})}}).has_value());
}

// The example of TS 26.517 6.2.2.2.
TEST(MbsfAnnouncement, WritesTheIdentityAsTheStandardDoes) {
    EXPECT_EQ(mbsf::tmgi_number(
                  {{"mbsServiceId", "70A886"}, {"plmnId", {{"mcc", "234"}, {"mnc", "15"}}}}),
              123869108302929ULL);
}

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

class Mbsf : public ::testing::Test {
protected:
    Mbsf() { start(); }
    void start() {
        sessions_.reset();
        news_.reset();
        news_.emplace(
            subscriptions_,
            ue_tracking::Mailbox::Settings{.most = 10, .longest = 24h * 3650, .again = 50ms},
            [this](const std::string&, const std::string&, const json& body) {
                const std::lock_guard lock(mutex_);
                static_cast<void>(body.get<sbi_gen::MBSUserDataIngStatNotif>()); // may throw
                for (const auto& one : body.at("eventNotifs")) {
                    told_.push_back(one.at("statusEvent"));
                }
                return true;
            },
            [](const std::string&, const json& news) { return mbsf::status_notification(news); });
        sessions_.emplace(services_, kept_, settings_, network(), *news_);
    }
    mbsf::Network network() {
        using Made = mbsf::Network::Made;
        mbsf::Network out;
        out.tmgi = [this](const json& body) -> tl::expected<json, Refusal> {
            did("tmgi", body);
            if (const auto no = refusal("tmgi")) {
                return tl::unexpected(*no);
            }
            const json tmgi{{"mbsServiceId", "00000A"},
                            {"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}};
            return json{{"tmgiList", body.value("tmgiList", json::array({tmgi}))},
                        {"expirationTime", sbi_core::format_rfc3339(clock_ + 1000s)}};
        };
        out.reserve = [this](const json& session) -> tl::expected<Made, Refusal> {
            did("reserve", session);
            if (const auto no = refusal("reserve")) {
                return tl::unexpected(*no);
            }
            auto body = session;
            body["ingressTunAddr"] =
                json::array({{{"ipv4Addr", "10.9.9.9"}, {"portNumber", 30000}}});
            return Made{.ref = "smf/" + std::to_string(++number_), .body = body};
        };
        out.distribute = [this](const json& session) -> tl::expected<Made, Refusal> {
            did("distribute", session);
            if (const auto no = refusal("distribute")) {
                return tl::unexpected(*no);
            }
            auto body = session;
            if (body.contains("objDistributionData") &&
                body.at("objDistributionData").at("objAcquisitionMethod") == "PUSH") {
                body["objDistributionData"]["objIngestBaseUrl"] = "https://mbstf/secret/";
            }
            return Made{.ref = "stf/" + std::to_string(++number_), .body = body};
        };
        out.change = [this](const std::string& ref,
                            const json& changes) -> tl::expected<void, Refusal> {
            did("change " + ref, changes);
            if (const auto no = refusal("change")) {
                return tl::unexpected(*no);
            }
            return {};
        };
        out.remove = [this](const std::string& ref) {
            did("remove " + ref, json());
            return !refusal("remove").has_value();
        };
        out.give_back = [this](const json& tmgi) {
            did("give back", tmgi);
            return true;
        };
        out.charged =
            [this](const std::string& payer, const std::string&, const std::function<int()>& go) {
                did("charge " + payer, json());
                if (refusal("charge").has_value()) {
                    return false;
                }
                go();
                return true;
            };
        return out;
    }
    void did(const std::string& what, const json& with) { done_.emplace_back(what, with); }
    // What the others did since the last call.
    std::vector<std::string> done() {
        std::vector<std::string> out;
        for (const auto& [what, with] : done_) {
            out.push_back(what);
        }
        done_.clear();
        return out;
    }
    json with(const std::string& what) const { // the last one of it
        for (auto it = done_.rbegin(); it != done_.rend(); ++it) {
            if (it->first == what) {
                return it->second;
            }
        }
        return {};
    }
    std::optional<Refusal> refusal(const std::string& what) const {
        const auto it = refused_.find(what);
        return it != refused_.end() ? std::optional(it->second) : std::nullopt;
    }
    void pass_to(std::chrono::seconds after) {
        clock_ = kNow + after;
        sessions_->step(clock_);
    }
    std::string service() {
        const json wanted{
            {"extServiceIds", {"https://tv.example/news"}},
            {"servType", "BROADCAST"},
            {"servClass", "urn:oma:bcast:oma_bsc:st:1.0"},
            {"servAnnModes", {"PASSED_BACK"}},
            {"servNameDescs", json::array({{{"servName", "News"}, {"language", "eng"}}})}};
        static_cast<void>(wanted.get<sbi_gen::MBSUserService>());
        return sessions_->create_service("tv", wanted).value().id;
    }
    static json files() {
        return {{"distrMethod", "OBJECT"},
                {"maxContBitRate", "2 Mbps"},
                {"mbsServInfo",
                 {{"afAppId", "tv-company"},
                  {"mbsMediaComps", {{"1", {{"mbsMedCompNum", 1}, {"qosRef", "files"}}}}}}},
                {"objDistrInfo",
                 {{"operatingMode", "SINGLE"},
                  {"objAcqMethod", "PUSH"},
                  {"objAcqIds", json::array()}}}};
    }
    json session(const json& parts, const json& more = json::object()) {
        json out{{"mbsUserServId", service()}, {"mbsDisSessInfos", parts}};
        out.update(more);
        static_cast<void>(out.get<sbi_gen::MBSUserDataIngSession>());
        return out;
    }
    void listen_to(const std::string& id) {
        auto events = json::array();
        for (const char* event : {"USER_DATA_ING_SESS_STARTING",
                                  "USER_DATA_ING_SESS_STARTED",
                                  "SESSION_TERMINATED",
                                  "DIST_SESS_STARTING",
                                  "DIST_SESS_STARTED",
                                  "DIST_SESS_TERMINATED",
                                  "DIST_SESS_SERV_MNGT_FAILURE",
                                  "DIST_SESS_POL_CRTL_FAILURE",
                                  "DATA_INGEST_FAILURE",
                                  "DELIVERY_STARTED",
                                  "SESSION_RELEASED",
                                  "DIST_SESS_ACTIVATED",
                                  "DIST_SESS_EST_FAILURE",
                                  "USER_SER_AD"}) {
            events.push_back({{"statusEvent", event}});
        }
        ASSERT_TRUE(sessions_
                        ->subscribe("tv",
                                    {{"mbsIngSessionId", id},
                                     {"eventSubscs", events},
                                     {"notifUri", "https://tv/news"}})
                        .has_value());
    }
    std::vector<std::string> told(std::size_t count) { // since the last call
        for (int i = 0; i < 100; ++i) {
            {
                const std::lock_guard lock(mutex_);
                if (told_.size() >= count) {
                    break;
                }
            }
            std::this_thread::sleep_for(20ms);
        }
        std::this_thread::sleep_for(50ms); // for one too many
        const std::lock_guard lock(mutex_);
        return std::exchange(told_, {});
    }
    json part(const std::string& id, const std::string& name) const {
        return sessions_->get("tv", id).value().at("mbsDisSessInfos").at(name);
    }

    mbsf::IngestSessions::Settings settings_{.before = 60s,
                                             .again = 30s,
                                             .callbacks = "https://mbsf/callback",
                                             .descriptions = "https://mbsf/sdp",
                                             .first_group = 0xE8010001U, // 232.1.0.1
                                             .groups = 2,
                                             .source = "10.0.0.7",
                                             .port = 5005,
                                             .tick = 1h};
    Memory services_, kept_, subscriptions_;
    Time clock_ = kNow;
    int number_ = 0;
    std::vector<std::pair<std::string, json>> done_;
    std::map<std::string, Refusal> refused_;
    std::mutex mutex_;
    std::vector<std::string> told_;
    std::optional<ue_tracking::Mailbox> news_;
    std::optional<mbsf::IngestSessions> sessions_;
};

using Steps = std::vector<std::string>;

TEST_F(Mbsf, ABroadcastWithoutPeriodsGoesOnTheAirAtOnce) {
    const auto made = sessions_->create("tv", session({{"news", files()}}), kNow);
    ASSERT_TRUE(made.has_value()) << made.error().why;
    EXPECT_NO_THROW(made->body.get<sbi_gen::MBSUserDataIngSession>());
    const auto reserved = with("reserve");
    EXPECT_EQ(reserved.at("mbsSessionId").at("tmgi").at("mbsServiceId"), "00000A");
    EXPECT_EQ(reserved.at("mbsServInfo").at("afAppId"), "tv-company");
    const auto sent = with("distribute");
    EXPECT_NO_THROW(sent.get<sbi_gen::DistSession>());
    EXPECT_EQ(sent.at("mbUpfTunAddr").at("portNumber"), 30000);
    EXPECT_EQ(sent.at("mbr"), "2 Mbps");
    EXPECT_EQ(sent.at("upTrafficFlowInfo").at("destIpAddr").at("ipv4Addr"), "232.1.0.1");
    EXPECT_EQ(done(),
              (Steps{"tmgi", "reserve", "distribute", "charge tv-company", "change stf/2"}));
    const auto& news = made->body.at("mbsDisSessInfos").at("news");
    EXPECT_EQ(news.at("mbsDistSessState"), "ACTIVE");
    EXPECT_EQ(news.at("objDistrInfo").at("objIngUri"), "https://mbstf/secret/");
    EXPECT_EQ(news.at("mbsSessionId").at("tmgi").at("mbsServiceId"), "00000A");
    pass_to(10s);
    EXPECT_TRUE(done().empty()) << "nothing to do";
    EXPECT_FALSE(sessions_->get("another", made->id).has_value());

    EXPECT_EQ(sessions_->remove_service("tv", made->body.at("mbsUserServId"))->status, 403);
    EXPECT_FALSE(sessions_->remove("tv", made->id, clock_).has_value());
    EXPECT_EQ(done(), (Steps{"remove stf/2", "remove smf/1", "give back"}));
    EXPECT_FALSE(sessions_->get("tv", made->id).has_value());
    EXPECT_FALSE(sessions_->remove_service("tv", made->body.at("mbsUserServId")).has_value());
}

TEST_F(Mbsf, EachPeriodHasItsOwnResourcesAndOneIdentity) {
    const auto made = sessions_->create(
        "tv",
        session({{"news", files()}}, {{"actPeriods", periods({{100s, 200s}, {600s, 700s}})}}),
        kNow);
    ASSERT_TRUE(made.has_value()) << made.error().why;
    listen_to(made->id);
    EXPECT_EQ(done(), Steps{"tmgi"});
    EXPECT_EQ(part(made->id, "news").at("mbsDistSessState"), "INACTIVE");
    pass_to(39s);
    EXPECT_TRUE(done().empty());

    pass_to(40s);
    EXPECT_EQ(done(), (Steps{"reserve", "distribute"}));
    const auto sdp = sessions_->description(part(made->id, "news").at("mbsDistSessionId"));
    EXPECT_EQ(part(made->id, "news").at("mbsDistSessState"), "ESTABLISHED");
    const std::string id = part(made->id, "news").at("mbsDistSessionId");
    EXPECT_TRUE(sessions_->heard(id, "DATA_INGEST_SESSION_ESTABLISHED", clock_));
    pass_to(41s);
    EXPECT_EQ(told(5),
              (Steps{"USER_DATA_ING_SESS_STARTING",
                     "DIST_SESS_STARTING",
                     "DIST_SESS_STARTED",
                     "USER_DATA_ING_SESS_STARTED",
                     "USER_SER_AD"}));

    pass_to(100s);
    EXPECT_EQ(done(), (Steps{"charge tv-company", "change stf/2"}));
    EXPECT_TRUE(sessions_->heard(id, "STARTED", clock_));
    EXPECT_EQ(told(2), (Steps{"DIST_SESS_ACTIVATED", "DELIVERY_STARTED"}));

    start(); // a restart in the middle changes nothing
    pass_to(199s);
    EXPECT_TRUE(done().empty());
    pass_to(200s);
    EXPECT_EQ(done(), (Steps{"remove stf/2", "remove smf/1"}));
    EXPECT_EQ(told(2), (Steps{"DIST_SESS_TERMINATED", "SESSION_TERMINATED"}));

    pass_to(500s); // half of the 1,000 seconds of the identity
    EXPECT_TRUE(with("tmgi").contains("tmgiList")) << "the same one for longer";
    done();
    pass_to(540s);
    EXPECT_EQ(with("reserve").at("mbsSessionId").at("tmgi").at("mbsServiceId"), "00000A");
    EXPECT_EQ(sessions_->description(id), sdp) << "phones can use the one that they have";
    pass_to(600s);
    done();
    pass_to(700s);
    EXPECT_EQ(done(), (Steps{"remove stf/4", "remove smf/3", "give back"}));
    EXPECT_FALSE(sessions_->get("tv", made->id).has_value()) << "it ends by itself";
    const auto last = told(7);
    EXPECT_EQ(last.back(), "SESSION_TERMINATED");
    pass_to(701s);
    EXPECT_TRUE(sessions_->subscriptions("tv").empty());
}

TEST_F(Mbsf, FailuresAreToldOnceAndTriedAgain) {
    const auto made = sessions_->create(
        "tv", session({{"news", files()}}, {{"actPeriods", periods({{100s, 900s}})}}), kNow);
    listen_to(made->id);
    done();
    refused_["distribute"] = {.status = 500, .cause = "INSUFFICIENT_RESOURCES", .why = "full"};
    pass_to(40s);
    EXPECT_EQ(done(), (Steps{"reserve", "distribute"}));
    pass_to(41s);
    EXPECT_EQ(done(), Steps{"remove smf/1"}) << "what is of no use is given back";
    pass_to(70s);
    done();
    EXPECT_EQ(told(2), (Steps{"USER_DATA_ING_SESS_STARTING", "DIST_SESS_EST_FAILURE"}));

    refused_.clear();
    refused_["charge"] = {};
    pass_to(100s);
    EXPECT_EQ(told(2), (Steps{"DIST_SESS_STARTING", "DIST_SESS_POL_CRTL_FAILURE"}));
    EXPECT_EQ(part(made->id, "news").at("mbsDistSessState"), "ESTABLISHED");
    refused_.clear();
    pass_to(130s);
    EXPECT_EQ(told(1), Steps{"DIST_SESS_ACTIVATED"});
    done();

    // The MB-SMF ended it, for example without credit: a new one later.
    const std::string id = part(made->id, "news").at("mbsDistSessionId");
    refused_["change"] = {.status = 404, .cause = "", .why = "gone"};
    EXPECT_TRUE(sessions_->heard(id, "TERMINATED", clock_));
    refused_.clear();
    EXPECT_EQ(told(2), (Steps{"SESSION_RELEASED", "DIST_SESS_TERMINATED"}));
    pass_to(131s);
    EXPECT_EQ(part(made->id, "news").at("mbsDistSessState"), "INACTIVE");
    pass_to(160s);
    EXPECT_EQ(part(made->id, "news").at("mbsDistSessState"), "ACTIVE");

    // A function that is silent at the end is asked until it answers.
    refused_["remove"] = {};
    EXPECT_FALSE(sessions_->remove("tv", made->id, clock_).has_value());
    EXPECT_FALSE(sessions_->get("tv", made->id).has_value());
    done();
    refused_.clear();
    start();
    pass_to(170s);
    EXPECT_EQ(done().size(), 3U);
    pass_to(171s);
    EXPECT_TRUE(kept_.kept.empty());
}

TEST_F(Mbsf, WhatCannotStartIsRefusedWithItsCause) {
    refused_["reserve"] = {
        .status = 403, .cause = "MBS_SERVICE_INFO_NOT_AUTHORIZED", .why = "too much"};
    const auto none = sessions_->create("tv", session({{"news", files()}}), kNow);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().status, 403);
    EXPECT_EQ(none.error().causes.at("news").at("cause"), "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    EXPECT_TRUE(kept_.kept.empty());
    EXPECT_EQ(done().back(), "give back");
    refused_.clear();

    const auto refused =
        [&](const char* what, const json& part, const json& more = json::object()) {
            const auto made = sessions_->create("tv", session({{"news", part}}, more), kNow);
            ASSERT_FALSE(made.has_value()) << what;
            EXPECT_EQ(made.error().status, 400) << what;
        };
    auto one = files();
    one["objDistrInfo"]["operatingMode"] = "STREAMING";
    refused("streaming", one);
    one = files();
    one["distrMethod"] = "PACKET";
    refused("no packets", one);
    one = files();
    one["maxContBitRate"] = "fast";
    refused("no rate", one);
    refused("over", files(), {{"actPeriods", periods({{-20s, -10s}})}});
    EXPECT_TRUE(done().empty());
    auto multicast = sessions_->services("tv").at(0);
    multicast["servType"] = "MULTICAST";
    EXPECT_EQ(sessions_->create_service("tv", multicast).error().status, 403);

    // Two group addresses, and a third broadcast.
    ASSERT_TRUE(sessions_->create("tv", session({{"a", files()}, {"b", files()}}), kNow));
    const auto third = sessions_->create("tv", session({{"c", files()}}), kNow);
    EXPECT_EQ(third.error().cause, "INSUFFICIENT_RESOURCES");
}

TEST_F(Mbsf, ARunningBroadcastChangesOnlyItsQualityAndArea) {
    const auto made = sessions_->create("tv", session({{"news", files()}}), kNow);
    ASSERT_TRUE(made.has_value());
    done();
    auto wanted = made->body; // with all that the MBSF added
    wanted["mbsDisSessInfos"]["news"]["tgtServAreas"] = {
        {"taiList",
         json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}})}};
    const auto area = sessions_->replace("tv", made->id, wanted, clock_);
    ASSERT_TRUE(area.has_value()) << area.error().why;
    EXPECT_EQ(with("change smf/1").at(0).at("path"), "/mbsServiceArea");
    EXPECT_EQ(done().size(), 1U);
    const auto announcement = area->at("mbsUserServiceAnmt");
    EXPECT_NO_THROW(area->get<sbi_gen::MBSUserDataIngSession>());
    EXPECT_EQ(announcement.at("names").at(0).at("name"), "News");
    const auto& one = announcement.at("distributionSessionDescriptions").at(0);
    EXPECT_EQ(one.at("availabilityInfos").at(0).at("targetServiceAreas").at(0).at("taiList").size(),
              1U);
    const std::string id = part(made->id, "news").at("mbsDistSessionId");
    EXPECT_EQ(one.at("sessionDescriptionLocator"), "https://mbsf/sdp/" + id + ".sdp");
    const auto sdp = sessions_->description(id).value();
    for (const char* line : {"t=0 0\r\n",
                             "a=mbs-servicetype:broadcast 177862919\r\n",
                             "a=source-filter: incl IN IP4 * 10.0.0.7\r\n",
                             "a=flute-tsi:1\r\n",
                             "m=application 5005 FLUTE/UDP 0\r\n",
                             "c=IN IP4 232.1.0.1/1\r\n"}) {
        EXPECT_NE(sdp.find(line), std::string::npos) << line << "in\n" << sdp;
    }

    auto faster = wanted;
    faster["mbsDisSessInfos"]["news"]["maxContBitRate"] = "9 Mbps";
    EXPECT_EQ(sessions_->replace("tv", made->id, faster, clock_).error().status, 403);
    auto other = wanted;
    other["mbsDisSessInfos"]["news"]["mbsSessionId"]["tmgi"]["mbsServiceId"] = "00000B";
    EXPECT_EQ(sessions_->replace("tv", made->id, other, clock_).error().status, 403);
    EXPECT_TRUE(done().empty());

    // Another part comes, then the first one goes.
    wanted["mbsDisSessInfos"]["film"] = files();
    ASSERT_TRUE(sessions_->replace("tv", made->id, wanted, clock_).has_value());
    EXPECT_EQ(part(made->id, "film").at("mbsDistSessState"), "ACTIVE");
    done();
    wanted["mbsDisSessInfos"].erase("news");
    ASSERT_TRUE(sessions_->replace("tv", made->id, wanted, clock_).has_value());
    EXPECT_EQ(done(), (Steps{"remove stf/2", "remove smf/1", "give back"}));
    EXPECT_FALSE(sessions_->description(id).has_value());

    EXPECT_TRUE(sessions_->moved(part(made->id, "film").at("mbsDistSessionId"),
                                 {{"ipv4Addr", "10.9.9.8"}, {"portNumber", 30001}}));
    EXPECT_EQ(with("change stf/4").at(0).at("path"), "/mbUpfTunAddr");
    EXPECT_FALSE(sessions_->moved("unknown", json::object()));
}

} // namespace
