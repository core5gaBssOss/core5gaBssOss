// ADR-0920: IMS events for an AF at the NEF (TS 29.522 4.4.47) with a scripted HSS and scripted IMS
// application servers. No processes.

#include "sbi_core/datetime.hpp"

#include "ims_events.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;

constexpr const char* kAlice = "sip:alice@ims.example.org";
constexpr const char* kBob = "sip:bob@ims.example.org";

class Servers : public sbi_core::ImsAs {
public:
    std::optional<std::vector<Found>> find(const std::string&) override { return found; }
    std::optional<Answer> subscribe(const std::string& root, const json& body) override {
        asked.emplace_back(root, body);
        return Answer{.status = 201,
                      .body = {{"imsEventsSubscription", body}},
                      .location = root + "/subscriptions/1"};
    }
    void unsubscribe(const std::string& location) override { ended.push_back(location); }
    void add(const std::string& name, std::set<std::string> events) {
        found->push_back({.instance = name, .root = "https://" + name, .events = events});
    }
    std::optional<std::vector<Found>> found = std::vector<Found>{};
    std::vector<std::pair<std::string, json>> asked;
    std::vector<std::string> ended;
};

class NefImsEvents : public ::testing::Test {
protected:
    Servers servers;
    nef::AfDocumentStore store{{.max_entries = 10, .max_per_consumer = 10}};
    std::vector<std::tuple<std::string, std::string, json>> at_hss;
    std::vector<std::pair<std::string, json>> told; // notifUri, ImsEENotif
    std::set<std::string> unknown;                  // the HSS does not have these users
    nef::ImsEvents events{
        "https://hss.test",
        "https://nef.test",
        store,
        servers,
        [this](const std::string& method,
               const std::string& url,
               const std::string& body) -> std::optional<ClientResponse> {
            const auto sent = body.empty() ? json() : json::parse(body);
            at_hss.emplace_back(method, url, sent);
            if (method == "DELETE") {
                return ClientResponse{.status = 204, .headers = {}, .body = {}, .tls_exports = {}};
            }
            for (const auto& user : unknown) {
                if (url.find(user.substr(4, user.find('@') - 4)) != std::string::npos) {
                    return ClientResponse{.status = 404,
                                          .headers = {},
                                          .body = R"({"cause":"USER_NOT_FOUND"})",
                                          .tls_exports = {}};
                }
            }
            return ClientResponse{.status = 201,
                                  .headers = {{"location", url + "/1"}},
                                  .body = json{{"imsEeSubscription", sent}}.dump(),
                                  .tls_exports = {}};
        },
        [this](const std::string&, const std::string& url, const json& body) {
            told.emplace_back(url, body);
        }};

    static json wanted(json who, const char* type) {
        who["eventReqs"] = json::array(
            {{{"imsEventType", type}, {"imsEventConfig", {{"imsEvent", "ADC_ESTABLISHMENT"}}}}});
        who["imsReptReq"] = json::object();
        who["notifUri"] = "https://af.test/n";
        who["notifCorrelationId"] = "af-corr";
        return who;
    }
    static json of_users(const std::vector<std::string>& users) {
        return wanted({{"tgtUeIds", users}}, "SUBSCRIBER_SPECIFIC");
    }
    static json of_all() { return wanted({{"anyUeInd", true}}, "NON_SUBSCRIBER_SPECIFIC"); }
    std::string create(const json& body) {
        const auto r = events.create("af-1", "af", body);
        EXPECT_EQ(r.status, 201) << r.body;
        const auto at = r.headers.find("location");
        return at == r.headers.end() ? "" : at->second.substr(at->second.rfind('/') + 1);
    }
};

TEST_F(NefImsEvents, EachUserIsASubscriptionAtTheHss) {
    const auto id = create(of_users({kAlice, kBob}));
    ASSERT_EQ(at_hss.size(), 2U);
    const auto& [method, url, body] = at_hss[0];
    EXPECT_EQ(method, "POST");
    EXPECT_TRUE(url.starts_with("https://hss.test/nhss-ims-ee/v1/impu-sip")) << url;
    EXPECT_EQ(body["notifId"], id);
    EXPECT_EQ(body["notificationURI"],
              "https://nef.test/nnef-callback/v1/ims-event-notify/af-1/" + id);
    EXPECT_EQ(body["subscrImsEvents"]["1"]["imsEvent"], "ADC_ESTABLISHMENT");
    EXPECT_EQ(events.remove("af-1", id).status, 204);
    EXPECT_EQ(at_hss.size(), 4U) << "both are taken back";
    EXPECT_EQ(events.remove("af-1", id).status, 404);
}

TEST_F(NefImsEvents, AUserTheHssRefusesIsToldToTheAf) {
    unknown = {kBob};
    create(of_users({kAlice, kBob}));
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].first, "https://af.test/n");
    EXPECT_EQ(told[0].second["tgtUeId"], kBob);
    EXPECT_EQ(told[0].second["imsFailureCause"], "USER_NOT_FOUND");
    EXPECT_EQ(told[0].second["notifCorrelationId"], "af-corr");

    const auto refused = events.create("af-1", "af", of_users({kBob}));
    EXPECT_EQ(refused.status, 404) << "nobody is left";
    EXPECT_EQ(json::parse(refused.body)["cause"], "USER_NOT_FOUND");
    EXPECT_EQ(store.list("af-1").size(), 1U);
}

TEST_F(NefImsEvents, AServerThatComesLaterGetsTheSubscriptionForAnyUser) {
    servers.add("as-1", {"ADC_ESTABLISHMENT", "BDC_RELEASE"});
    servers.add("blind", {"BDC_RELEASE"});
    create(of_all());
    ASSERT_EQ(servers.asked.size(), 1U) << "only the one that detects the event";
    EXPECT_EQ(servers.asked[0].second["anyUeInd"], true);
    events.refresh();
    EXPECT_EQ(servers.asked.size(), 1U);
    servers.found->clear();
    servers.add("as-2", {"ADC_ESTABLISHMENT"});
    events.refresh();
    ASSERT_EQ(servers.asked.size(), 2U);
    EXPECT_EQ(servers.asked[1].first, "https://as-2");
}

TEST_F(NefImsEvents, AnUpdateToTheSameServerDoesNotEndWhatItUpdated) {
    servers.add("as-1", {"ADC_ESTABLISHMENT"});
    const auto id = create(of_all());
    const auto r = events.patch("af-1", id, {{"notifUri", "https://af.test/other"}});
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(servers.ended.empty()) << "the same resource at the IMS AS";
    events.notified("af-1",
                    id,
                    {{"notificationCorrelationId", id},
                     {"eventNotifications",
                      json::array({{{"event", "ADC_ESTABLISHMENT"},
                                    {"subscriberId", kAlice},
                                    {"timestamp", "2027-01-01T00:00:00Z"},
                                    {"sessionId", "s1"}},
                                   {{"event", "ADC_ESTABLISHMENT"},
                                    {"subscriberId", kBob},
                                    {"timestamp", "2027-01-01T00:00:01Z"},
                                    {"sessionId", "s2"}}})}});
    ASSERT_EQ(told.size(), 2U) << "one user and session in each";
    EXPECT_EQ(told[0].first, "https://af.test/other");
    EXPECT_EQ(told[0].second["tgtUeId"], kAlice);
    EXPECT_EQ(told[0].second["sessionId"], "s1");
    EXPECT_EQ(told[0].second["reports"][0]["imsEvent"], "ADC_ESTABLISHMENT");
}

TEST_F(NefImsEvents, AnExpiredSubscriptionEnds) {
    auto body = of_users({kAlice});
    body["imsReptReq"]["expiry"] =
        sbi_core::format_rfc3339(std::chrono::system_clock::now() - std::chrono::seconds(1));
    const auto id = create(body);
    events.refresh();
    EXPECT_FALSE(store.get("af-1", id));
    EXPECT_EQ(std::get<0>(at_hss.back()), "DELETE");
}

TEST_F(NefImsEvents, RequestsThatContradictThemselvesAreRefused) {
    auto both = of_users({kAlice});
    both["anyUeInd"] = true;
    EXPECT_EQ(events.create("af-1", "af", both).status, 400);
    EXPECT_EQ(events.create("af-1", "af", wanted(json::object(), "SUBSCRIBER_SPECIFIC")).status,
              400);
    EXPECT_EQ(
        events.create("af-1", "af", wanted({{"anyUeInd", true}}, "SUBSCRIBER_SPECIFIC")).status,
        400);
    servers.found.reset();
    EXPECT_EQ(events.create("af-1", "af", of_all()).status, 500) << "the NRF does not answer";
    EXPECT_TRUE(store.list("af-1").empty());
    EXPECT_EQ(events.notified("af-1", "none", json::object()).status, 404);
}

} // namespace
