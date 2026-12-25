// ADR-0898: network slice status for an AF (TS 29.522 4.4.2, N82) through the real nrf, nef and
// nsacf. The test is the AF, and the AMF that takes phones into the slice. Slice sst 2 of
// config/nsacf.json has room for 10 phones.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kSubscriptions =
    "https://127.0.0.1:7790/3gpp-monitoring-event/v1/af-0898/subscriptions";

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class NefSliceStatus : public ::testing::Test {
protected:
    NefSliceStatus() : af_(ioc_, "127.0.0.1", 0, test_tls()) {
        af_.add_route("POST", "/notify", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            notified_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        af_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~NefSliceStatus() override {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }

    void SetUp() override {
        std::ifstream in(NEF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["af_services"] = {{"game", {{"sst", 2}}}};
        std::ofstream(config_) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nsacf_.emplace(NSACF_PATH);
        ::setenv("NEF_CONFIG_FILE", config_.c_str(), 1);
        nef_.emplace(NEF_PATH);
        ::unsetenv("NEF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7790);
        nf_test::wait_tcp_listening(7797);
        nf_test::attach_test_tokens(client_);
        // The NSACF is known to the NRF once the NEF gets an answer from it.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return post(one_time("NUMERICAL")).status == 200; }, 20s));
    }

    struct Answer {
        int status = 0;
        json body;
        std::string location;
    };
    Answer
    send(const std::string& method, const std::string& url, const json& body, const char* type) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        Answer out;
        if (resp.has_value()) {
            out.status = resp->status;
            out.body = json::parse(resp->body, nullptr, false);
            if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
                out.location = it->second;
            }
        }
        return out;
    }
    Answer post(const json& body) { return send("POST", kSubscriptions, body, "application/json"); }
    Answer get(const std::string& url) { return send("GET", url, {}, ""); }

    json subscription(const std::string& type = "NUM_OF_REGD_UES") const {
        return {{"notificationDestination",
                 "https://127.0.0.1:" + std::to_string(af_.local_port()) + "/notify"},
                {"monitoringType", type},
                {"snssai", {{"sst", 2}}}};
    }
    json one_time(const std::string& format, const std::string& type = "NUM_OF_REGD_UES") const {
        auto out = subscription(type);
        out["maximumNumberOfReports"] = 1;
        out["immediateRep"] = true;
        out["nsRepFormat"] = format;
        return out;
    }
    // Phone `n` registers with the slice.
    void admit(int n) {
        const json body{
            {"ueACRequestInfo",
             json::array(
                 {{{"supi", "imsi-99970000089800" + std::to_string(n)},
                   {"anType", "3GPP_ACCESS"},
                   {"acuOperationList",
                    json::array({{{"updateFlag", "INCREASE"}, {"snssai", {{"sst", 2}}}}})}}})},
            {"nfId", "00000000-0000-4000-8000-000000000898"}};
        const auto answer = send(
            "POST", "https://127.0.0.1:7797/nnsacf-nsac/v1/slices/ues", body, "application/json");
        ASSERT_TRUE(answer.status == 204 || answer.status == 200) << answer.status;
    }
    std::vector<json> notified() {
        const std::lock_guard lock(mutex_);
        return notified_;
    }
    bool gets_notified(std::size_t times) {
        return nf_test::wait_until_ready([&] { return notified().size() >= times; }, 5s);
    }

    std::mutex mutex_;
    std::vector<json> notified_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server af_;
    std::thread thread_;
    http2::Client client_{test_tls()};
    const std::string config_ = (std::filesystem::temp_directory_path() /
                                 ("nef-slice-" + std::to_string(::getpid()) + ".json"))
                                    .string();
    std::optional<nf_test::SpawnedProcess> nrf_, nsacf_, nef_;
};

// TS 29.522 4.4.2 step 4 A) b) and NOTE 3.
TEST_F(NefSliceStatus, OneReportComesInTheAnswerAndNothingIsKept) {
    admit(1);
    admit(2);
    const auto number = post(one_time("NUMERICAL"));
    EXPECT_EQ(number.status, 200);
    EXPECT_EQ(number.body.at("monitoringType"), "NUM_OF_REGD_UES");
    EXPECT_EQ(number.body.at("nSStatusInfo").at("reachedNumUes").at("numericValNumUes"), 2);
    EXPECT_FALSE(number.body.at("nSStatusInfo").at("reachedNumUes").contains("percValueNumUes"));
    const auto percentage =
        post(one_time("PERCENTAGE")).body.at("nSStatusInfo").at("reachedNumUes");
    EXPECT_EQ(percentage.at("percValueNumUes"), 20);
    EXPECT_FALSE(percentage.contains("numericValNumUes"));
    EXPECT_EQ(post(one_time("NUMERICAL", "NUM_OF_ESTD_PDU_SESSIONS"))
                  .body.at("nSStatusInfo")
                  .at("reachedNumPduSess")
                  .at("numericValNumPduSess"),
              0);
    EXPECT_EQ(get(kSubscriptions).body, json::array());
}

// Threshold reports, a slice named by the AF's service, and the end by the AF.
TEST_F(NefSliceStatus, TheAfIsToldWhenTheSliceReachesTheThresholdUntilItEndsThat) {
    auto wanted = subscription();
    wanted.erase("snssai");
    wanted["afServiceId"] = "game";
    wanted["tgtNsThreshold"] = {{"numericValNumUes", 2}};
    const auto created = post(wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    admit(1);
    admit(2);
    ASSERT_TRUE(gets_notified(1));
    const auto report = notified().at(0).at("monitoringEventReports").at(0);
    EXPECT_EQ(notified().at(0).at("subscription"), created.location);
    EXPECT_EQ(report.at("afServiceId"), "game");
    EXPECT_EQ(report.at("nSStatusInfo").at("reachedNumUes").at("numericValNumUes"), 2);

    // TS 29.522 4.4.2: PATCH changes it at the NSACF too.
    EXPECT_EQ(
        send("PATCH",
             created.location,
             json::array(
                 {{{"op", "replace"}, {"path", "/tgtNsThreshold/numericValNumUes"}, {"value", 4}}}),
             "application/json-patch+json")
            .status,
        200);
    admit(3); // the NSACF has reported before it answers
    EXPECT_EQ(notified().size(), 1U);
    admit(4);
    ASSERT_TRUE(gets_notified(2));

    EXPECT_EQ(send("DELETE", created.location, {}, "").status, 204);
    admit(5);
    EXPECT_EQ(notified().size(), 2U);
}

TEST_F(NefSliceStatus, PeriodicReportsEndWithTheLastOne) {
    auto wanted = subscription();
    wanted["repPeriod"] = 1;
    wanted["maximumNumberOfReports"] = 2;
    wanted["nsRepFormat"] = "NUMERICAL";
    const auto created = post(wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_EQ(get(created.location).status, 200);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return notified().size() >= 2; }, 10s));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return get(created.location).status == 404; }, 5s));
}

TEST_F(NefSliceStatus, WhatCannotBeServedIsRefusedAndNotKept) {
    const auto refused = [&](const json& changes) {
        auto wanted = subscription();
        wanted["repPeriod"] = 5;
        wanted.merge_patch(changes);
        const auto answer = post(wanted);
        EXPECT_EQ(answer.status, 400) << changes;
        return answer.body.value("cause", "");
    };
    EXPECT_EQ(refused({{"snssai", nullptr}}), "MANDATORY_IE_MISSING");
    EXPECT_EQ(refused({{"repPeriod", nullptr}}), "MANDATORY_IE_MISSING");
    EXPECT_EQ(refused({{"snssai", nullptr}, {"afServiceId", "unknown"}}), "OPTIONAL_IE_INCORRECT");
    EXPECT_EQ(refused({{"tgtNsThreshold", {{"numericValNumPduSess", 5}}}}),
              "OPTIONAL_IE_INCORRECT");

    ::kill(nsacf_->pid(), SIGKILL);
    nsacf_->wait_for_exit();
    auto wanted = subscription();
    wanted["repPeriod"] = 5;
    EXPECT_EQ(post(wanted).status, 502);
    EXPECT_EQ(post(one_time("NUMERICAL")).status, 502);
    EXPECT_EQ(get(kSubscriptions).body, json::array());
}

} // namespace
