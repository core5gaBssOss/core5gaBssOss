// ADR-0981: what the NEF makes of the answers of several AIOTFs, TS 29.522 4.4.49.

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../../nfs/nef/src/ambient_iot.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json area(const char* code) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"aiotAreaCode", code}};
}
const json kSetting{
    {"aiotfs",
     {{{"base_url", "one"}, {"areas", {area("000001"), area("000002")}}},
      {{"base_url", "two"}, {"areas", {area("000003")}}}}},
    {"external_areas", {{"all", {area("000001"), area("000003")}}, {"gate", {area("000002")}}}},
    {"max_operations", 2},
    {"max_duration_seconds", 1}};

class NefAmbientIot : public ::testing::Test {
protected:
    static sbi_core::http2::ClientResponse answer(int status, const json& body) {
        sbi_core::http2::ClientResponse out;
        out.status = status;
        out.body = body.dump();
        return out;
    }
    static json wanted(const char* external) {
        return {{"afId", "af"},
                {"notifUri", "https://af/n"},
                {"extTargetArea", {{"extAreaIds", {external}}}}};
    }
    std::vector<json> told(std::size_t count) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, std::chrono::seconds(5), [&] { return told_.size() >= count; });
        return told_;
    }
    static std::pair<int, std::string> outcome(const sbi_core::http2::Response& resp) {
        return {resp.status, json::parse(resp.body, nullptr, false).value("cause", "")};
    }

    std::map<std::string, json> asked_; // by URL
    std::map<std::string, sbi_core::http2::ClientResponse> answers_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<json> told_;
    nef::AmbientIot iot_{
        nef::parse_ambient_iot(kSetting).value(),
        "https://nef/cb",
        [this](const std::string& url,
               const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
            asked_[url] = body;
            const auto it = answers_.find(url);
            return it != answers_.end() ? it->second : answer(200, {{"transId", "x"}});
        },
        [this](const std::string&, const std::string&, const json& what) {
            const std::lock_guard lock(mutex_);
            told_.push_back(what);
            changed_.notify_all();
        }};
};

TEST_F(NefAmbientIot, TwoAiotfsAreOneOperation) {
    auto body = wanted("all");
    body["suppFeat"] = "1";
    const auto resp = iot_.request("request-inv", body);
    ASSERT_EQ(resp.status, 200) << resp.body;
    const auto id = json::parse(resp.body).at("afTransId").get<std::string>();
    const auto& one = asked_.at("one/naiotf-aiot/v1/request-inv");
    EXPECT_EQ(one,
              (json{{"afId", "af"},
                    {"notifUri", "https://nef/cb/" + id + "/0"},
                    {"targetArea", {{"areaIds", {area("000001")}}}}}));
    EXPECT_EQ(asked_.at("two/naiotf-aiot/v1/request-inv").at("targetArea").at("areaIds"),
              json::array({area("000003")}));

    const json device{{"deviceId", "AA=="}};
    EXPECT_EQ(iot_.notified(id, "0", {{"transId", "x"}, {"devicesRepData", {device}}}).status, 204);
    EXPECT_EQ(iot_.notified(id, "0", {{"transId", "x"}, {"lastRepInd", true}}).status, 204);
    EXPECT_EQ(iot_.notified(id, "0", {{"transId", "x"}, {"lastRepInd", true}}).status, 404);
    EXPECT_EQ(
        iot_.notified(id,
                      "1",
                      {{"transId", "y"}, {"lastRepInd", true}, {"failCause", "NO_SUCC_INV_RESP"}})
            .status,
        204);
    EXPECT_EQ(told(2),
              (std::vector<json>{{{"afTransId", id}, {"devicesRepData", {device}}},
                                 {{"afTransId", id}, {"lastRepInd", true}}}))
        << "one has found something, so the operation has not failed";
    EXPECT_EQ(iot_.notified(id, "1", {{"transId", "y"}, {"lastRepInd", true}}).status, 404);
}

TEST_F(NefAmbientIot, ARefusalIsRelayed) {
    const std::string one = "one/naiotf-aiot/v1/request-cmd";
    const auto relayed = [&](int status, const char* cause) {
        answers_[one] = answer(status, {{"cause", cause}});
        return outcome(iot_.request("request-cmd", wanted("gate")));
    };
    using Outcome = std::pair<int, std::string>;
    EXPECT_EQ(relayed(403, "APP_DATA_TOO_LONG"), Outcome(403, "APP_DATA_TOO_LONG"));
    EXPECT_EQ(relayed(403, "AIOT_TARGETS_ERROR"), Outcome(403, "AF_NOT_AUTHORIZED"));
    EXPECT_EQ(relayed(403, "REQUEST_REJECTED"), Outcome(500, "UNSPECIFIED_FAILURE"))
        << "that is between the NEF and the AIOTF";
    EXPECT_EQ(relayed(400, "MANDATORY_IE_MISSING"), Outcome(400, "MANDATORY_IE_MISSING"));
    EXPECT_EQ(relayed(500, "UNSPECIFIED_FAILURE"), Outcome(500, "UNSPECIFIED_FAILURE"));
    auto circle = wanted("gate");
    circle["extTargetArea"] = {{"geographicAreas", json::array({json::object()})}};
    EXPECT_EQ(outcome(iot_.request("request-inv", circle)), Outcome(500, "UNSPECIFIED_FAILURE"));

    // One of two that refuses does not end it, and nobody waits for it.
    answers_["one/naiotf-aiot/v1/request-inv"] = answer(500, {});
    const auto resp = iot_.request("request-inv", wanted("all"));
    ASSERT_EQ(resp.status, 200);
    const auto id = json::parse(resp.body).at("afTransId").get<std::string>();
    iot_.notified(id, "1", {{"lastRepInd", true}, {"failCause", "AUTH_FAILURE"}});
    EXPECT_EQ(told(1),
              (std::vector<json>{
                  {{"afTransId", id}, {"lastRepInd", true}, {"failCause", "AUTH_FAILURE"}}}));
}

TEST_F(NefAmbientIot, OperationsAreBoundedAndEnd) {
    EXPECT_EQ(iot_.request("request-inv", wanted("gate")).status, 200);
    EXPECT_EQ(iot_.request("request-inv", wanted("gate")).status, 200);
    EXPECT_EQ(iot_.request("request-inv", wanted("gate")).status, 503);
    iot_.expire();
    EXPECT_EQ(iot_.request("request-inv", wanted("gate")).status, 503) << "not yet";
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    iot_.expire();
    EXPECT_EQ(told(2).size(), 2U);
    EXPECT_EQ(told(2)[0].at("failCause"), "NO_SUCC_INV_RESP");
    EXPECT_EQ(iot_.request("request-inv", wanted("gate")).status, 200);

    for (const json& change : {json{{"max_operations", 0}},
                               json{{"aiotfs", {{{"base_url", "x"}}}}},
                               json{{"external_areas", {{"x", json::array()}}}},
                               json{{"unknown", 1}}}) {
        auto wrong = kSetting;
        wrong.update(change);
        EXPECT_FALSE(nef::parse_ambient_iot(wrong).has_value()) << wrong;
    }
}

} // namespace
