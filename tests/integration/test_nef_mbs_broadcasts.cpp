// ADR-1101: planned broadcasts of companies outside, TS 29.522 V19 4.4.29.5 and 4.4.29.6. The MBSF
// is the test's own; the whole chain is in test_broadcast.cpp. ADR-1103: messages to groups,
// 4.4.29.7.

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "group_messages.hpp"
#include "mbs_broadcasts.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using namespace std::chrono_literals;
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

class GroupMessage : public NefBroadcasts {
protected:
    static constexpr const char* kPath = "/3gpp-mbs-group-msg/v1/deliveries";

    GroupMessage() { begin(60s); }
    void begin(std::chrono::seconds repeat) {
        messages_.emplace(
            records_,
            kept_,
            nef::GroupMessages::Settings{.broadcasts = {.self_base = "https://nef",
                                                        .nrf_base = "https://nrf",
                                                        .most = 5,
                                                        .most_of_one = 2},
                                         .bit_rate = "300 Kbps",
                                         .most_octets = 20,
                                         .repeat = repeat},
            [this](const std::string& method, const std::string& url, const std::string& body) {
                auto answer = mbsf(method, url, body);
                if (answer.has_value() && answer->status == 200 && url.contains("/sessions/")) {
                    auto session = json::parse(answer->body);
                    session["mbsDisSessInfos"]["message"]["objDistrInfo"]["objIngUri"] =
                        "https://mbstf/key/";
                    if (method == "PATCH") {
                        session["mbsUserServiceAnmt"] = {{"class", "c"}};
                    }
                    answer->body = session.dump();
                }
                return answer;
            },
            [this](const std::string& url,
                   const std::vector<std::uint8_t>& content,
                   const std::string& etag) {
                if (takes_) {
                    sent_.emplace_back(url, std::string(content.begin(), content.end()), etag);
                }
                return takes_;
            },
            [this](const std::string&, const std::string& uri, const json& news) {
                told_.emplace_back("", uri, news);
            },
            [](const std::string& caller, const std::string& wanted) -> std::optional<std::string> {
                return wanted.empty() || wanted == caller ? std::optional(caller) : std::nullopt;
            });
    }
    static nef::GroupMessages::Time at(int second) {
        return nef::GroupMessages::Time(std::chrono::seconds(1'800'000'000 + second));
    }
    static json message() { // from second 0 to 600
        return {
            {"extGroupId", "meters@power.example"},
            {"payload", "b2ZmIHBlYWs="}, // "off peak"
            {"mbsServArea",
             {{"taiList",
               json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}})}}},
            {"startTime", "2027-01-15T08:00:00Z"},
            {"endTime", "2027-01-15T08:10:00Z"},
            {"notifUri", "https://power/news"}};
    }
    // What the MBSF tells of the broadcast, at the address it was given.
    void happens(const std::string& event) {
        for (const auto& [url, one] : stored_) {
            if (url.contains("/status-subscriptions/")) {
                const auto hook = one.at("notifUri").get<std::string>();
                EXPECT_EQ(messages_
                              ->notified(hook.substr(hook.rfind('/') + 1),
                                         {{"mbsIngSessionId", one.at("mbsIngSessionId")},
                                          {"eventNotifs", json::array({{{"statusEvent", event}}})}})
                              .status,
                          204);
            }
        }
    }
    json session() const {
        for (const auto& [url, one] : stored_) {
            if (url.contains("/sessions/")) {
                return one;
            }
        }
        return nullptr;
    }

    Memory records_;
    std::vector<std::tuple<std::string, std::string, std::string>> sent_;
    bool takes_ = true;
    std::optional<nef::GroupMessages> messages_;
};

TEST_F(GroupMessage, IsSentWhenAStationHasTheBroadcast) {
    const auto made = messages_->create("power", kPath, message(), at(-100));
    ASSERT_EQ(made.status, 201) << made.body;
    const auto id = id_of(made);
    EXPECT_EQ(made.headers.find("location")->second, "https://nef" + std::string(kPath) + "/" + id);
    EXPECT_TRUE(json::parse(made.body).contains("mbsUserServAnmt"));
    EXPECT_FALSE(json::parse(made.body).contains("delStatus"));
    const auto planned = session();
    EXPECT_EQ(planned.at("actPeriods"),
              json::array(
                  {{{"startTime", "2027-01-15T08:00:00Z"}, {"stopTime", "2027-01-15T08:10:00Z"}}}));
    const auto& part = planned.at("mbsDisSessInfos").at("message");
    EXPECT_EQ(part.at("tgtServAreas"), message().at("mbsServArea"));
    EXPECT_EQ(part.at("mbsServInfo").at("afAppId"), "power");

    messages_->step(at(1));
    EXPECT_TRUE(sent_.empty()) << "nobody would hear it";
    takes_ = false;
    happens("SESSION_STARTED");
    messages_->step(at(2));
    EXPECT_TRUE(told_.empty());
    takes_ = true;
    messages_->step(at(3));
    EXPECT_TRUE(sent_.empty()) << "not too often";
    begin(60s); // a restart
    messages_->step(at(7));
    ASSERT_EQ(sent_.size(), 1U);
    EXPECT_EQ(std::get<0>(sent_[0]), "https://mbstf/key/message");
    EXPECT_EQ(std::get<1>(sent_[0]), "off peak");
    ASSERT_EQ(told_.size(), 1U);
    EXPECT_EQ(told_[0], std::make_tuple("", "https://power/news", json{{"delStatus", true}}));
    messages_->step(at(66));
    EXPECT_EQ(sent_.size(), 1U);
    messages_->step(at(67));
    EXPECT_EQ(sent_.size(), 2U) << "for those that slept";
    EXPECT_EQ(sent_[0], sent_[1]) << "a device sees that it has it";
    EXPECT_EQ(told_.size(), 1U);

    happens("USER_DATA_ING_SESS_TERMINATED");
    messages_->step(at(600));
    EXPECT_EQ(sent_.size(), 2U);
    EXPECT_TRUE(stored_.empty()) << "nothing is left at the MBSF";
    EXPECT_EQ(json::parse(messages_->get("power", id).body).at("delStatus"), true);
    EXPECT_EQ(messages_->change("power", id, {{"payload", "bmV3"}}, at(601)).status, 400);
    messages_->step(at(600 + 86400));
    EXPECT_EQ(messages_->get("power", id).status, 404);
}

TEST_F(GroupMessage, FailsWhenNoStationTookIt) {
    ASSERT_EQ(messages_->create("power", kPath, message(), at(-100)).status, 201);
    messages_->step(at(599));
    EXPECT_TRUE(told_.empty());
    messages_->step(at(600));
    messages_->step(at(601));
    ASSERT_EQ(told_.size(), 1U);
    EXPECT_EQ(std::get<2>(told_[0]), (json{{"delStatus", false}}));
}

TEST_F(GroupMessage, AnotherTextOrAreaIsSentAtOnce) {
    begin(0s);
    const auto id = id_of(messages_->create("power", kPath, message(), at(-100)));
    happens("SESSION_STARTED");
    messages_->step(at(1));
    messages_->step(at(500));
    EXPECT_EQ(sent_.size(), 1U) << "once";
    const auto changed = messages_->change("power", id, {{"payload", "bmV3"}}, at(501));
    EXPECT_EQ(changed.status, 200);
    EXPECT_FALSE(json::parse(changed.body).contains("delStatus"));
    messages_->step(at(501));
    ASSERT_EQ(sent_.size(), 2U);
    EXPECT_EQ(std::get<1>(sent_[1]), "new");
    EXPECT_NE(std::get<2>(sent_[0]), std::get<2>(sent_[1]));
    EXPECT_EQ(told_.size(), 2U);

    const json cells{
        {"ncgiList",
         json::array({{{"tai", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}},
                       {"cellList",
                        json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                      {"nrCellId", "000000001"}}})}}})}};
    EXPECT_EQ(messages_->change("power", id, {{"mbsServArea", cells}}, at(502)).status, 200);
    EXPECT_EQ(session().at("mbsDisSessInfos").at("message").at("tgtServAreas"), cells);
    messages_->step(at(502));
    EXPECT_EQ(sent_.size(), 3U);
    EXPECT_EQ(messages_->change("power", id, {{"notifUri", "https://power/b"}}, at(503)).status,
              200);
    messages_->step(at(503));
    EXPECT_EQ(sent_.size(), 3U);
    EXPECT_EQ(messages_->change("power", id, {{"endTime", "2027-01-15T07:59:59Z"}}, at(503)).status,
              400);
}

TEST_F(GroupMessage, IsOnlyOfItsCompanyWhichPays) {
    auto wanted = message();
    wanted["afId"] = "water";
    EXPECT_EQ(messages_->create("power", kPath, wanted, at(0)).status, 403);
    messages_->step(at(0));
    EXPECT_TRUE(stored_.empty()) << "nothing stays of a refused one";
    wanted["afId"] = "power";
    const auto made = messages_->create("power", kPath, wanted, at(0));
    ASSERT_EQ(made.status, 201) << made.body;
    const auto id = id_of(made);
    EXPECT_EQ(messages_->get("water", id).status, 404);
    EXPECT_EQ(messages_->change("water", id, {{"payload", "bmV3"}}, at(0)).status, 404);
    EXPECT_EQ(messages_->remove("water", id).status, 404);
    EXPECT_EQ(messages_->list("water").body, "[]");
    EXPECT_EQ(json::parse(messages_->list("power").body).size(), 1U);
    ASSERT_EQ(messages_->create("power", kPath, message(), at(0)).status, 201);
    EXPECT_EQ(messages_->create("power", kPath, message(), at(0)).status, 403) << "two at most";

    silent_ = true;
    EXPECT_EQ(messages_->remove("power", id).status, 500) << "it would still be sent";
    silent_ = false;
    EXPECT_EQ(messages_->remove("power", id).status, 204);
    EXPECT_EQ(messages_->remove("power", id).status, 404);
    EXPECT_EQ(stored_.size(), 3U) << "those of the other message";
    messages_->step(at(700));
    EXPECT_EQ(told_.size(), 1U) << "the company took the first one back";
}

TEST_F(GroupMessage, WrongOnesAreRefused) {
    const auto status = [&](const char* name, const json& value) {
        auto wanted = message();
        wanted[name] = value;
        return messages_->create("power", kPath, wanted, at(0)).status;
    };
    EXPECT_EQ(status("payload", "***"), 400);
    EXPECT_EQ(status("payload", ""), 400);
    EXPECT_EQ(status("payload", "MDEyMzQ1Njc4OTAxMjM0NTY3ODkw"), 413) << "21 octets";
    EXPECT_EQ(status("endTime", "2027-01-15T07:00:00Z"), 400);
    EXPECT_EQ(status("mbsServArea", {{"civicAddressList", json::array({json::object()})}}), 403);
    EXPECT_TRUE(stored_.empty());
    EXPECT_TRUE(records_.kept.empty());
}

} // namespace
