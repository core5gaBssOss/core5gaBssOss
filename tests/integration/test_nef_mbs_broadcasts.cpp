// ADR-1101: planned broadcasts of companies outside, TS 29.522 V19 4.4.29.5 and 4.4.29.6. The MBSF
// is the test's own; the whole chain is in test_broadcast.cpp.

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "mbs_broadcasts.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using Kind = nef::MbsBroadcasts::Kind;

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

// Keeps what it gets, and gives it back.
class NefBroadcasts : public ::testing::Test {
protected:
    NefBroadcasts() { start(); }
    void start() {
        nef_.emplace(
            kept_,
            nef::MbsBroadcasts::Settings{
                .self_base = "https://nef", .nrf_base = "https://nrf", .most = 5, .most_of_one = 2},
            [this](const std::string& method, const std::string& url, const std::string& body) {
                return mbsf(method, url, body);
            },
            [this](const std::string& who, const std::string& uri, const json& news) {
                told_.emplace_back(who, uri, news);
            },
            [](const std::string& caller, const std::string& wanted) -> std::optional<std::string> {
                if (caller == "stranger") {
                    return std::nullopt;
                }
                const std::string own = caller == "tv" ? "tv-company" : "radio-company";
                return wanted.empty() || wanted == own ? std::optional(own) : std::nullopt;
            });
    }
    std::optional<ClientResponse>
    mbsf(const std::string& method, const std::string& url, const std::string& body) {
        const auto answer = [](long status, const json& what) {
            ClientResponse out;
            out.status = status;
            out.body = what.is_null() ? "" : what.dump();
            return out;
        };
        if (url.starts_with("https://nrf")) {
            return answer(
                200,
                {{"nfInstances",
                  json::array(
                      {{{"nfServices",
                         json::array({{{"serviceName", "nmbsf-mbs-us"},
                                       {"apiPrefix", "https://mbsf:7864"},
                                       {"scheme", "https"},
                                       {"fqdn", "mbsf"},
                                       {"ipEndPoints", json::array({{{"port", 7864}}})},
                                       {"versions",
                                        json::array({{{"apiVersionInUri", "v1"},
                                                      {"apiFullVersion", "1.2.0"}}})}}})}}})}});
        }
        asked_ = json::parse(body, nullptr, false);
        if (silent_) {
            return std::nullopt;
        }
        if (method == "POST") {
            if (asked_.value("servClass", "") == "bad") {
                return answer(403, {{"status", 403}, {"cause", "X"}, {"causes", {{"news", "Y"}}}});
            }
            auto made = answer(201, asked_);
            const auto path = url.substr(url.find("/nmbsf"));
            const auto id = std::to_string(++number_);
            made.headers.emplace("location", path + "/" + id);
            stored_[url.substr(0, url.find("/nmbsf")) + path + "/" + id] = asked_;
            return made;
        }
        const auto it = stored_.find(url);
        if (it == stored_.end()) {
            return answer(404, {{"status", 404}, {"cause", "RESOURCE_URI_STRUCTURE_NOT_FOUND"}});
        }
        if (method == "DELETE") {
            stored_.erase(it);
            return answer(204, json());
        }
        if (method == "PUT") {
            it->second = asked_;
        } else if (method == "PATCH") {
            it->second.merge_patch(asked_);
        }
        return answer(200, it->second);
    }
    static std::string id_of(const nef::MbsBroadcasts::Response& made) {
        const auto& at = made.headers.find("location")->second;
        return at.substr(at.rfind('/') + 1);
    }
    std::string service(const std::string& caller) {
        return id_of(nef_->create(
            Kind::Service, caller, "/3gpp-mbs-us/v1/mbs-user-services", json::object()));
    }
    nef::MbsBroadcasts::Response session(const std::string& caller, const json& part) {
        return nef_->create(
            Kind::Session,
            caller,
            "/3gpp-mbs-ud-ingest/v1/sessions",
            {{"mbsUserServId", service(caller)}, {"mbsDisSessInfos", {{"news", part}}}});
    }

    Memory kept_;
    std::map<std::string, json> stored_; // at the MBSF, by URL
    json asked_;                         // the last body
    bool silent_ = false;
    int number_ = 0;
    std::vector<std::tuple<std::string, std::string, json>> told_;
    std::optional<nef::MbsBroadcasts> nef_;
};

TEST_F(NefBroadcasts, EachCompanySeesOnlyItsOwn) {
    const auto made = nef_->create(
        Kind::Service, "tv", "/3gpp-mbs-us/v1/mbs-user-services", {{"servClass", "news"}});
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(made.headers.find("location")->second,
              "https://nef/3gpp-mbs-us/v1/mbs-user-services/1");
    EXPECT_EQ(nef_->one(Kind::Service, "GET", "tv", "1").status, 200);
    for (const char* method : {"GET", "DELETE"}) {
        EXPECT_EQ(nef_->one(Kind::Service, method, "radio", "1").status, 404);
    }
    EXPECT_EQ(nef_->one(Kind::Session, "GET", "tv", "1").status, 404) << "another kind";
    EXPECT_EQ(nef_->list(Kind::Service, "radio").body, "[]");
    const auto theirs = nef_->create(Kind::Session,
                                     "radio",
                                     "/s",
                                     {{"mbsUserServId", "1"}, {"mbsDisSessInfos", json::object()}});
    EXPECT_EQ(theirs.status, 400) << "a session for the service of another";

    start(); // a restart
    EXPECT_EQ(json::parse(nef_->list(Kind::Service, "tv").body).size(), 1U);
    service("tv");
    EXPECT_EQ(nef_->create(Kind::Service, "tv", "/s", json::object()).status, 403) << "two at most";
    stored_.clear(); // the MBSF ended them: there is room again
    EXPECT_EQ(nef_->create(Kind::Service, "tv", "/s", json::object()).status, 201);
}

TEST_F(NefBroadcasts, NobodyPaysForAnother) {
    const json other{{"afAppId", "radio-company"},
                     {"mbsMediaComps", {{"1", {{"mbsMedCompNum", 1}}}}}};
    const auto no = session("tv", {{"mbsServInfo", other}});
    EXPECT_EQ(no.status, 403);
    EXPECT_EQ(json::parse(no.body).at("cause"), "MBS_SERVICE_INFO_NOT_AUTHORIZED");

    const auto made = session("tv", {{"maxContBitRate", "2 Mbps"}});
    ASSERT_EQ(made.status, 201);
    const auto payer = [this] {
        return asked_.at("mbsDisSessInfos").at("news").at("mbsServInfo").at("afAppId");
    };
    EXPECT_EQ(payer(), "tv-company") << "nobody was named";
    EXPECT_EQ(asked_.at("mbsDisSessInfos")
                  .at("news")
                  .at("mbsServInfo")
                  .at("mbsMediaComps")
                  .at("1")
                  .at("mbsMediaInfo")
                  .at("maxReqMbsBwDl"),
              "2 Mbps");
    const auto id = id_of(made);
    const auto patch = [&](const json& part) {
        return nef_->one(Kind::Session, "PATCH", "tv", id, {{"mbsDisSessInfos", {{"news", part}}}});
    };
    EXPECT_EQ(patch({{"mbsServInfo", {{"afAppId", "radio-company"}}}}).status, 403);
    EXPECT_EQ(patch({{"mbsServInfo", {{"afAppId", nullptr}}}}).status, 403);
    EXPECT_EQ(patch({{"mbsServInfo", nullptr}}).status, 400);
    EXPECT_EQ(patch({{"maxContBitRate", "3 Mbps"}}).status, 200);
    EXPECT_FALSE(asked_.at("mbsDisSessInfos").at("news").contains("mbsServInfo")) << "it stays";
    auto whole = stored_.begin()->second; // the session
    whole["mbsDisSessInfos"]["news"]["mbsServInfo"].erase("afAppId");
    EXPECT_EQ(nef_->one(Kind::Session, "PUT", "tv", id, whole).status, 200);
    EXPECT_EQ(payer(), "tv-company");
}

TEST_F(NefBroadcasts, TheNewsReachWhoAskedForThem) {
    const auto made = session("tv", json::object());
    const json wanted{{"mbsIngSessionId", id_of(made)}, {"notifUri", "https://tv/news"}};
    EXPECT_EQ(nef_->create(Kind::Subscription, "radio", "/s", wanted).status, 400);
    const auto subscribed = nef_->create(Kind::Subscription, "tv", "/s", wanted);
    ASSERT_EQ(subscribed.status, 201) << subscribed.body;
    EXPECT_EQ(json::parse(subscribed.body).at("notifUri"), "https://tv/news");
    const auto own = asked_.at("notifUri").get<std::string>();
    EXPECT_TRUE(own.starts_with("https://nef/nnef-callback/v1/mbs-ingest-notify/"));
    const auto hook = own.substr(own.rfind('/') + 1);

    const auto id = id_of(subscribed);
    EXPECT_EQ(json::parse(nef_->one(Kind::Subscription, "GET", "tv", id).body).at("notifUri"),
              "https://tv/news");
    EXPECT_EQ(
        nef_->one(Kind::Subscription, "PATCH", "tv", id, {{"notifUri", "https://tv/other"}}).status,
        200);
    EXPECT_EQ(asked_.at("notifUri"), own);
    EXPECT_EQ(nef_->notified(hook, {{"news", 1}}).status, 204);
    ASSERT_EQ(told_.size(), 1U);
    EXPECT_EQ(told_[0], std::make_tuple("tv", "https://tv/other", json{{"news", 1}}));
    EXPECT_EQ(nef_->notified("guess", json::object()).status, 404);
    EXPECT_EQ(nef_->one(Kind::Subscription, "DELETE", "tv", id).status, 204);
    EXPECT_EQ(nef_->notified(hook, json::object()).status, 404);
}

TEST_F(NefBroadcasts, TheRefusalOfTheMbsfIsPassedOn) {
    const auto no = nef_->create(Kind::Service, "tv", "/s", {{"servClass", "bad"}});
    EXPECT_EQ(no.status, 403);
    EXPECT_EQ(json::parse(no.body).at("causes").at("news"), "Y");
    const auto id = service("tv");
    silent_ = true;
    EXPECT_EQ(nef_->one(Kind::Service, "DELETE", "tv", id).status, 500);
    silent_ = false;
    EXPECT_EQ(nef_->one(Kind::Service, "DELETE", "tv", id).status, 204) << "it was not forgotten";
}

} // namespace
