// ADR-1108: the MMTel enabler server, TS 29.392, with a scripted NEF. The real one is in
// PcscfCall.AnApplicationCallsAPhoneThroughTheEnablerServer.

#include <map>
#include <string>
#include <vector>

#include "applications.hpp"
#include "calls.hpp"
#include "servers.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using Clock = mmtel::Applications::Clock;

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

json server_setting(const std::string& id, const std::string& address) {
    return {{"server_id", id},
            {"caller", id + "-nf"},
            {"calls", true},
            {"applications", true},
            {"identity", "sip:" + id + "@ims.example"},
            {"event_uri", id == "bank" ? "https://bank/events" : ""},
            {"data_channel_end",
             {{"address", address},
              {"port", 4000},
              {"sctp_port", 5000},
              {"fingerprint", "SHA-256 AB:CD"}}}};
}

json configure(const json& list) {
    return {{"reqId", "shop"}, {"dcAppNum", list.size()}, {"dcAppConfigParamList", list}};
}

class Calls : public ::testing::Test {
protected:
    struct Asked {
        std::string method, url;
        json body;
    };
    std::vector<Asked> asked_;
    int status_ = 0; // of the NEF; 0: as it should be
    std::vector<mmtel::Calls::News> news_;
    Memory calls_kept_, applications_kept_;
    mmtel::Servers servers_ = *mmtel::parse_servers(
        json::array({server_setting("shop", "192.0.2.1"), server_setting("bank", "")}));
    mmtel::Applications applications_{applications_kept_, {.most = 3, .most_octets = 20}};
    mmtel::Calls calls_{calls_kept_,
                        {.self_base = "https://me",
                         .nef_base = "https://nef",
                         .af_id = "mmtel",
                         .most = 5,
                         .most_of_one = 2},
                        [this](const std::string& method,
                               const std::string& url,
                               const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
                            asked_.push_back({method, url, body});
                            sbi_core::http2::ClientResponse out;
                            out.status = status_ != 0 ? status_ : method == "DELETE" ? 204 : 200;
                            if (status_ == 0 && method == "POST") {
                                out.status = 201;
                                auto made = body;
                                made["imsSessionInfo"]["sessionId"] =
                                    "s" + std::to_string(asked_.size());
                                out.body = made.dump();
                            }
                            if (status_ == 404) {
                                out.body = R"({"detail":"nobody","cause":"USER_NOT_FOUND"})";
                            }
                            return out;
                        },
                        [this](const mmtel::Calls::News& one) { news_.push_back(one); }};

    std::string application(const json& more = json::object()) {
        json one{{"appIndex", "1"}};
        one.update(more);
        return applications_.configure("shop", configure(json::array({one})))
            .at("dcAppConfigRespList")
            .at(0)
            .at("appId");
    }
    json app_call(const std::string& id, json more) {
        json wanted{{"terminatingId", "tel:+1"},
                    {"notificationInfo", "https://shop/media"},
                    {"callType", "A2P"}};
        wanted.update(more);
        return calls_.app_call(id, servers_.at(id), applications_, wanted);
    }
    json event(const std::string& kind) const { // about the last session
        const auto& info = asked_.back().body.at("imsSessionInfo");
        return {{"sessionId", info.value("sessionId", "s1")},
                {"eventType", kind},
                {"notifCorrelationId", info.at("notifCorrelationId")},
                {"mediaInfoSet", info.at("mediaInfoSet")}};
    }
    std::string key() const {
        return asked_.back().body.at("imsSessionInfo").at("notifCorrelationId");
    }
};

json session(const std::string& id) {
    return {{"afId", id},
            {"imsSessionInfo",
             {{"sessionInfo", {{"callingId", "tel:+2"}, {"calledId", "tel:+1"}}},
              {"mediaInfoSet",
               json::array({{{"mediaType", "DC"},
                             {"mediaCorrectionId", "a"},
                             {"dcMediaParas", json::array({{{"dcType", "BDC"}}})}}})},
              {"notifUri", "https://" + id + "/calls"},
              {"notifCorrelationId", "c-7"}}}};
}

TEST(MmtelServers, EachIsOneByItsTokenOrCertificate) {
    const auto servers = mmtel::parse_servers(json::array({server_setting("shop", "192.0.2.1")}));
    ASSERT_TRUE(servers);
    EXPECT_TRUE(mmtel::is_caller(servers->at("shop"), {"x", "shop-nf"}));
    EXPECT_FALSE(mmtel::is_caller(servers->at("shop"), {"shop", "localhost"}));
    EXPECT_EQ(servers->at("shop").endpoint.at("ip").at("ipv4Addr"), "192.0.2.1");
    auto wrong = server_setting("shop", "192.0.2.1");
    wrong["data_channel_end"]["fingerprint"] = "AB:CD";
    EXPECT_FALSE(mmtel::parse_servers(json::array({wrong})));
    const auto one = server_setting("shop", "");
    EXPECT_FALSE(mmtel::parse_servers(json::array({one, one}))) << "twice";
}

TEST_F(Calls, TheApplicationsOfAProviderAreItsOwn) {
    const auto answer = applications_.configure(
        "shop",
        configure({{{"appIndex", "1"}, {"appName", "Counter"}, {"appPkg", "PGI+aGk8L2I+"}},
                   {{"appIndex", "2"}, {"appPkg", "not base64!"}},
                   {{"appIndex", "3"}, {"appPkg", "MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIz"}},
                   {{"appIndex", "4"}, {"appVal", "tomorrow"}}}));
    const auto& list = answer.at("dcAppConfigRespList");
    EXPECT_EQ(list.at(0).at("status"), "SUCCESS");
    for (const auto i : {1U, 2U, 3U}) {
        EXPECT_EQ(list.at(i).at("status"), "FAILED") << list.at(i);
        EXPECT_EQ(list.at(i).at("appIndex"), std::to_string(i + 1));
    }
    const auto id = list.at(0).at("appId").get<std::string>();
    const json which{{"reqId", "shop"}, {"dcAppNum", 1}, {"appIdList", {id}}};
    const auto shown = applications_.retrieve("shop", which);
    EXPECT_EQ(shown.at("dcAppInfoList").at(0).at("appName"), "Counter");
    EXPECT_FALSE(shown.at("dcAppInfoList").at(0).contains("appPkg")) << "table 6.1.6.2.11-1, NOTE";
    EXPECT_EQ(applications_.retrieve("bank", which).at("status"), "FAILED");
    EXPECT_EQ(applications_.remove("bank", which).at("dcAppStatRespList").at(0).at("status"),
              "FAILED");

    const auto now = Clock::now();
    EXPECT_EQ(applications_.package(id, now)->body, "<b>hi</b>");
    EXPECT_TRUE(applications_.package(id, now)->type.starts_with("text/html"));
    const json change{{"reqId", "shop"},
                      {"dcAppNum", 1},
                      {"dcAppUpdateParamList",
                       json::array({{{"appId", id}, {"appVal", "2020-01-01T00:00:00Z"}}})}};
    EXPECT_EQ(applications_.update("shop", change).at("dcAppStatRespList").at(0).at("status"),
              "SUCCESS");
    EXPECT_FALSE(applications_.package(id, now)) << "it has ended";
    EXPECT_TRUE(applications_.unusable("shop", id, now));
    EXPECT_EQ(applications_.remove("shop", which).at("dcAppStatRespList").at(0).at("status"),
              "SUCCESS");
    EXPECT_TRUE(applications_kept_.kept.empty());
}

TEST_F(Calls, AnApplicationServerMakesChangesAndEndsItsCalls) {
    const auto made = calls_.create("shop", session("shop"));
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(made.headers.find("location")->second,
              "https://me/mmtel-callcontrol/v1/ims-sessions/s1");
    EXPECT_EQ(json::parse(made.body).at("afId"), "shop");
    EXPECT_EQ(asked_[0].url, "https://nef/3gpp-ims-sm/v1/ims-sessions");
    EXPECT_EQ(asked_[0].body.at("afId"), "mmtel");
    EXPECT_EQ(asked_[0].body.at("imsSessionInfo").at("notifUri"),
              "https://me/mmtel-callback/v1/sessions/" + key());

    EXPECT_EQ(calls_.notified(servers_, key(), event("SESSION_ESTABLISHMENT_SUCCESS")).status, 204);
    ASSERT_EQ(news_.size(), 1U);
    EXPECT_TRUE(news_[0].is_result);
    EXPECT_EQ(news_[0].to.at(0).first, "https://shop/calls");
    EXPECT_EQ(news_[0].to.at(0).second.at("notifCorrelationId"), "c-7");

    EXPECT_EQ(calls_.remove("bank", "s1").status, 404) << "the call of another one";
    const json other = json::array({{{"op", "replace"}, {"path", "/afId"}, {"value", "bank"}}});
    EXPECT_EQ(calls_.patch("shop", "s1", other).status, 400);
    const json fewer =
        json::array({{{"op", "remove"}, {"path", "/imsSessionInfo/mediaInfoSet/0"}}});
    EXPECT_EQ(calls_.patch("shop", "s1", fewer).status, 200);
    EXPECT_EQ(calls_.notified(servers_, key(), event("MEDIA_CHANGE_SUCCESS")).status, 204);
    EXPECT_FALSE(news_.back().is_result) << "to take something away has no price";

    EXPECT_EQ(calls_.remove("shop", "s1").status, 204);
    EXPECT_EQ(asked_.back().method, "DELETE");
    asked_.erase(asked_.end() - 1);
    EXPECT_EQ(calls_.notified(servers_, key(), event("SESSION_TERMINATION")).status, 204);
    EXPECT_TRUE(calls_kept_.kept.empty());
    EXPECT_EQ(calls_.remove("shop", "s1").status, 404);
}

TEST_F(Calls, WhatTheNetworkRefusesIsSaidAndNothingIsKept) {
    status_ = 404;
    const auto no = calls_.create("shop", session("shop"));
    EXPECT_EQ(no.status, 404);
    EXPECT_EQ(json::parse(no.body).at("cause"), "USER_NOT_FOUND");
    EXPECT_EQ(app_call("shop", {{"dcMediaInfo", true}}).at("failureCause"), "nobody");
    status_ = 401; // the fault of this server, not of the asker
    EXPECT_EQ(calls_.create("shop", session("shop")).status, 503);
    EXPECT_TRUE(calls_kept_.kept.empty());
    status_ = 0;
    EXPECT_EQ(calls_.create("shop", session("shop")).status, 201);
    EXPECT_EQ(calls_.create("shop", session("shop")).status, 201);
    EXPECT_EQ(calls_.create("shop", session("shop")).status, 403) << "two are the most of one";
}

TEST_F(Calls, ACallHasTheListOfApplicationsOrOneOfThem) {
    EXPECT_EQ(app_call("shop", json::object()).at("callResult"), "FAILED") << "voice alone";
    const auto list = app_call("shop", {{"dcMediaInfo", true}});
    EXPECT_EQ(list.at("callResult"), "SUCCESS");
    EXPECT_EQ(list.at("sessionId"), "s1");
    EXPECT_EQ(list.at("originatingId"), "sip:shop@ims.example");
    const auto media = [&] { return asked_.back().body.at("imsSessionInfo").at("mediaInfoSet"); };
    EXPECT_EQ(media().at(0).at("dcMediaParas").at(0).at("dcType"), "BDC");

    const auto id = application();
    const auto one = app_call("shop", {{"appProfileRequested", {{"appId", id}}}});
    EXPECT_EQ(one.at("callResult"), "SUCCESS");
    const auto para = media().at(0).at("dcMediaParas").at(0);
    EXPECT_EQ(para.at("adcType"), "P2A");
    EXPECT_EQ(para.at("appBindingInfo").at("applicationId"), id);
    EXPECT_EQ(para.at("mdc2EndpointInfo").at("mdc2EndpointDcAs").at("portNumber"), 4000);

    EXPECT_EQ(app_call("bank", {{"appProfileRequested", {{"appId", id}}}}).at("callResult"),
              "FAILED")
        << "the application of another one";
    EXPECT_EQ(app_call("bank", {{"callType", "P2P"}, {"dcMediaInfo", true}}).at("failureCause"),
              "originatingId is needed");
}

TEST_F(Calls, AnApplicationComesIntoACallAndItsServerHearsWhere) {
    const auto id = application();
    ASSERT_EQ(app_call("shop", {{"dcMediaInfo", true}}).at("callResult"), "SUCCESS");
    const auto add = [&](const std::string& who, const std::string& session) {
        return calls_.add_application(
            who,
            servers_.at(who),
            applications_,
            {{"dcAppId", id}, {"sessionId", session}, {"notificationInfo", "https://shop/more"}});
    };
    EXPECT_EQ(add("shop", "s9").at("result"), "FAILED");
    EXPECT_EQ(add("bank", "s1").at("result"), "FAILED");
    ASSERT_EQ(add("shop", "s1").at("result"), "SUCCESS");
    EXPECT_EQ(asked_.back().method, "PUT");
    EXPECT_EQ(asked_.back().body.at("imsSessionInfo").at("mediaInfoSet").size(), 2U);
    EXPECT_EQ(calls_.notified(servers_, key(), event("MEDIA_CHANGE_SUCCESS")).status, 204);
    ASSERT_EQ(news_.back().to.size(), 1U);
    EXPECT_EQ(news_.back().api, "mmtel-dcappcall");
    EXPECT_TRUE(news_.back().is_result);
    const auto& [uri, told] = news_.back().to[0];
    EXPECT_EQ(uri, "https://shop/more");
    EXPECT_EQ(told.at("mediaResourceInfo").at("mediaInfoSet").size(), 2U);
}

TEST_F(Calls, NewsGoToTheAddressThatTheOperatorHasSet) {
    auto quiet = session("bank");
    quiet["imsSessionInfo"].erase("notifUri");
    quiet["imsSessionInfo"].erase("notifCorrelationId");
    ASSERT_EQ(calls_.create("bank", quiet).status, 201);
    EXPECT_EQ(calls_.notified(servers_, key(), event("SESSION_ESTABLISHMENT_FAILURE")).status, 204);
    ASSERT_EQ(news_.size(), 1U);
    EXPECT_FALSE(news_[0].is_result);
    ASSERT_EQ(news_[0].to.size(), 1U);
    EXPECT_EQ(news_[0].to[0].first, "https://bank/events"); // 5.4.2.2.2
    EXPECT_EQ(news_[0].to[0].second.at("notifCorrelationId"), "s1");
    EXPECT_TRUE(calls_kept_.kept.empty()) << "a call that did not come about";
    EXPECT_EQ(calls_.notified(servers_, "nobody", event("SESSION_TERMINATION")).status, 404);
}

} // namespace
