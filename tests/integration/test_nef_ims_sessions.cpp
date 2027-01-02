// ADR-1105: companies and calls at the NEF (TS 29.522 4.4.46) with a scripted HSS, NRF and IMS
// application servers. No processes.

#include <map>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp"
#include "ims_sessions.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;

constexpr const char* kAlice = "sip:alice@ims.example.org";
constexpr const char* kBob = "sip:bob@ims.example.org";

struct Kept : nf_config::StateMap {
    void put(const std::string& id, const std::string& value) override { all[id] = value; }
    void remove(const std::string& id) override { all.erase(id); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {all.begin(), all.end()};
    }
    std::map<std::string, std::string> all;
};

class NefImsSessions : public ::testing::Test {
protected:
    Kept kept;
    std::vector<std::tuple<std::string, std::string, json>> sent; // to an IMS AS
    std::vector<std::tuple<std::string, std::string, json>> told; // afId, notifUri, news
    int results = 0;                                              // what is charged
    int status = 200;                                             // of an IMS AS
    std::string knows = "as-alice";                               // the IMS AS that has the calls

    static ClientResponse answer(int status, const json& body = {}) {
        return {.status = status,
                .headers = {},
                .body = body.is_null() ? "" : body.dump(),
                .tls_exports = {}};
    }
    nef::ImsSessions make() {
        return {
            kept,
            {.self_base = "https://nef.test",
             .nrf_base = "https://nrf.test",
             .hss_base = "https://hss.test",
             .most = 10,
             .most_of_one = 2},
            [this](const std::string& method,
                   const std::string& url,
                   const std::string& body) -> std::optional<ClientResponse> {
                if (url.starts_with("https://hss.test/nhss-ims-uecm/v1/impu-sip")) {
                    const bool alice = url.contains("alice");
                    if (!alice && !url.contains("bob")) {
                        return answer(404);
                    }
                    return answer(200,
                                  {{"imsAsRegistrationList",
                                    {{{"imsasInstanceId", alice ? "as-alice" : "as-bob"}}}}});
                }
                if (url.starts_with("https://nrf.test/")) {
                    const auto name =
                        url.substr(url.find("target-nf-instance-id=") + 22); // the last one
                    return answer(200,
                                  {{"nfInstances",
                                    {{{"nfInstanceId", name},
                                      {"nfServices",
                                       {{{"serviceName", "nimsas-ism"},
                                         {"scheme", "https"},
                                         {"fqdn", name + ".test"}}}}}}}});
                }
                const auto what = body.empty() ? json() : json::parse(body);
                sent.emplace_back(method, url, what);
                if (method == "POST") {
                    auto made = what;
                    made["sessionId"] = "s-9";
                    made["mediaInfoSet"][0]["mediaCorrectionId"] = "given";
                    return answer(201, made);
                }
                if (!url.contains(knows)) {
                    return answer(404, {{"cause", "SESSION_NOT_FOUND"}});
                }
                return status < 300 ? answer(method == "DELETE" ? 204 : status, what)
                                    : answer(status, {{"cause", "MODIFICATION_NOT_ALLOWED"}});
            },
            [this](const std::string& af, const std::string& url, const json& news, bool result) {
                told.emplace_back(af, url, news);
                results += result ? 1 : 0;
            },
            [](const std::string& caller, const std::string& af) {
                return caller == "thief" ? std::nullopt : std::optional(af);
            }};
    }
    static json wanted(const json& media) {
        return {{"afId", "shop"},
                {"imsSessionInfo",
                 {{"sessionInfo", {{"callingId", kAlice}, {"calledId", kBob}}},
                  {"mediaInfoSet", media},
                  {"notifUri", "https://shop.test/n"},
                  {"notifCorrelationId", "mine"}}}};
    }
    static json draw() {
        return json::array(
            {{{"mediaType", "DC"},
              {"mediaCorrectionId", "m1"},
              {"dcMediaParas", json::array({{{"dcType", "ADC"}, {"adcType", "P2A"}}})}}});
    }
    static json news(const char* event, const json& media = {}) {
        json out{{"sessionId", "s-1"}, {"eventType", event}, {"notifCorrelationId", "x"}};
        if (!media.is_null()) {
            out["mediaInfoSet"] = media;
        }
        return out;
    }
};

// AG.2.1.1 steps 1 to 5: the session is the one of two phones, known from an IMS event.
TEST_F(NefImsSessions, AChangeGoesToTheServerThatHasTheCall) {
    auto sessions = make();
    EXPECT_EQ(sessions.replace("thief", "s-1", wanted(draw())).status, 403);
    const auto done = sessions.replace("shop-1", "s-1", wanted(draw()));
    ASSERT_EQ(done.status, 200) << done.body;
    ASSERT_EQ(sent.size(), 2U) << "first of the called user, then of the calling one";
    EXPECT_EQ(std::get<1>(sent[0]), "https://as-bob.test:443/nimsas-ism/v1/ims-sessions/s-1");
    const auto& [method, url, body] = sent[1];
    EXPECT_EQ(method, "PUT");
    EXPECT_EQ(url, "https://as-alice.test:443/nimsas-ism/v1/ims-sessions/s-1");
    const auto hook = body.at("notifUri").get<std::string>();
    ASSERT_TRUE(hook.starts_with("https://nef.test/nnef-callback/v1/ims-session-notify/"));
    const auto key = hook.substr(hook.rfind('/') + 1);

    EXPECT_EQ(sessions.get("shop-1", "s-1").status, 200);
    EXPECT_EQ(sessions.get("shop-2", "s-1").status, 404) << "not theirs";
    EXPECT_EQ(sessions.list("shop-2").body, "[]");

    auto there = draw();
    there[0]["dcMediaParas"][0]["mdc2EndpointInfo"] = {{"mdc2Protocol", "UDP"}};
    EXPECT_EQ(sessions.notified(key, news("MEDIA_CHANGE_SUCCESS", there)).status, 204);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(std::get<0>(told[0]), "shop");
    EXPECT_EQ(std::get<1>(told[0]), "https://shop.test/n");
    EXPECT_EQ(std::get<2>(told[0]).at("notifCorrelationId"), "mine");
    EXPECT_EQ(std::get<2>(told[0]).at("mediaInfoSet"), there);
    EXPECT_EQ(results, 1);

    // It takes the last one away. ImsSessionInfo cannot say that, so it is a PATCH.
    sent.clear();
    auto after_restart = make();
    const auto less = after_restart.patch(
        "shop-1", "s-1", {{{"op", "remove"}, {"path", "/imsSessionInfo/mediaInfoSet/0"}}});
    EXPECT_EQ(less.status, 200) << less.body;
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(std::get<0>(sent[0]), "PATCH");
    EXPECT_EQ(std::get<2>(sent[0]),
              json::array(
                  {{{"op", "test"}, {"path", "/mediaInfoSet/0/mediaCorrectionId"}, {"value", "m1"}},
                   {{"op", "remove"}, {"path", "/mediaInfoSet/0"}}}));
    EXPECT_EQ(after_restart.notified(key, news("MEDIA_CHANGE_SUCCESS")).status, 204);
    EXPECT_EQ(after_restart.notified(key, news("SESSION_TERMINATION")).status, 204);
    EXPECT_EQ(results, 1) << "an application that goes is no result";
    EXPECT_EQ(after_restart.get("shop-1", "s-1").status, 404);
    EXPECT_EQ(after_restart.notified(key, news("SESSION_TERMINATION")).status, 404);
    EXPECT_TRUE(kept.all.empty());
}

TEST_F(NefImsSessions, WhatFailsIsNotShownAndARefusalIsPassedOn) {
    auto sessions = make();
    status = 403;
    const auto no = sessions.replace("shop-1", "s-1", wanted(draw()));
    EXPECT_EQ(no.status, 403);
    EXPECT_EQ(json::parse(no.body).at("cause"), "MODIFICATION_NOT_ALLOWED");
    EXPECT_TRUE(kept.all.empty());
    knows = "nobody";
    EXPECT_EQ(json::parse(sessions.replace("shop-1", "s-1", wanted(draw())).body).at("cause"),
              "SESSION_NOT_FOUND");
    knows = "as-bob";
    status = 200;
    ASSERT_EQ(sessions.replace("shop-1", "s-1", wanted(draw())).status, 200);
    sessions.notified(kept.all.begin()->first, news("MEDIA_CHANGE_FAILURE"));
    EXPECT_EQ(json::parse(sessions.get("shop-1", "s-1").body)["imsSessionInfo"]["mediaInfoSet"],
              json::array());
    auto silent = wanted(draw());
    silent["imsSessionInfo"].erase("notifCorrelationId");
    EXPECT_EQ(sessions.create("shop-1", silent).status, 400);
}

// AG.2.2 and AG.2.3.
TEST_F(NefImsSessions, ACompanyStartsASessionAndEndsIt) {
    auto sessions = make();
    knows = "as-bob";
    auto nobody = wanted(draw());
    nobody["imsSessionInfo"]["sessionInfo"] = {{"callingId", "sip:x@y.org"},
                                               {"calledId", "sip:z@y.org"}};
    EXPECT_EQ(sessions.create("shop-1", nobody).status, 404);
    const auto made = sessions.create("shop-1", wanted(draw()));
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(made.headers.find("location")->second,
              "https://nef.test/3gpp-ims-sm/v1/ims-sessions/s-9");
    EXPECT_EQ(json::parse(made.body)["imsSessionInfo"]["mediaInfoSet"][0]["mediaCorrectionId"],
              "given");
    EXPECT_NO_THROW(std::get<2>(sent.back()).get<sbi_gen::ImsSessionInfo>());
    EXPECT_EQ(sessions.create("shop-1", wanted(draw())).status, 201);
    EXPECT_EQ(sessions.create("shop-1", wanted(draw())).status, 403) << "two at most";
    EXPECT_EQ(sessions.remove("shop-2", "s-9").status, 404);
    EXPECT_EQ(sessions.remove("shop-1", "s-9").status, 204);
    EXPECT_EQ(std::get<0>(sent.back()), "DELETE");
}

} // namespace
