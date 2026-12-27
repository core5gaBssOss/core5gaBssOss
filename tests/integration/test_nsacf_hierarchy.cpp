// ADR-0914: real NSACFs that share one slice's maximum (N99, TS 23.502 4.2.11.2a and 4.2.11.4a) and
// the NSACFs of two networks (N97, TS 23.502 4.2.11.5), with a real NRF. The test is the AMF and
// the SMF. Slice sst 2 of config/nsacf.json has room for 10 UEs and 20 PDU sessions.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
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

constexpr const char* kUes = "/nnsacf-nsac/v1/slices/ues";
constexpr const char* kPdus = "/nnsacf-nsac/v1/slices/pdus";

std::string base(int port) {
    return "https://127.0.0.1:" + std::to_string(port);
}

json plmn(const char* mnc) {
    return {{"mcc", "999"}, {"mnc", mnc}};
}

class NsacfHierarchyEndToEnd : public ::testing::Test {
protected:
    void SetUp() override {
        nrf_ = std::make_unique<nf_test::SpawnedProcess>(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::attach_test_tokens(client_);
    }

    std::unique_ptr<nf_test::SpawnedProcess> start(int port, const json& change) {
        std::ifstream in(NSACF_CONFIG_TEMPLATE);
        auto config = json::parse(in);
        config["port"] = port;
        config["metrics_bind_address"] = "127.0.0.1:" + std::to_string(port + 1000);
        config.merge_patch(change);
        const auto file = std::filesystem::path(::testing::TempDir()) /
                          ("nsacf-" + std::to_string(port) + ".json");
        std::ofstream(file) << config.dump(2);
        ::setenv("NSACF_CONFIG_FILE", file.c_str(), 1);
        auto out = std::make_unique<nf_test::SpawnedProcess>(NSACF_PATH);
        ::unsetenv("NSACF_CONFIG_FILE");
        nf_test::wait_tcp_listening(static_cast<unsigned short>(port));
        return out;
    }

    int post(const std::string& url, const json& body, json* answer = nullptr) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client_.send(req);
        if (answer != nullptr) {
            *answer = resp.has_value() ? json::parse(resp->body, nullptr, false) : json();
        }
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    }

    static json request(int number, bool ue, json operation = json::object()) {
        operation["updateFlag"] = operation.value("updateFlag", "INCREASE");
        operation["snssai"] = {{"sst", 2}};
        json info{{"supi", "imsi-9997000009140" + std::to_string(10 + number)},
                  {"anType", "3GPP_ACCESS"},
                  {"acuOperationList", json::array({operation})}};
        if (!ue) {
            info["pduSessionId"] = 5;
        }
        json out{{ue ? "ueACRequestInfo" : "pduACRequestInfo", json::array({info})}};
        if (ue) {
            out["nfId"] = "00000000-0000-4000-8000-0000000000aa";
        }
        return out;
    }

    // How many of [from, to) are admitted. Whoever is not gets the reason of the specification.
    int admitted(int port, bool ue, int from, int to, const json& operation = json::object()) {
        int count = 0;
        for (int i = from; i < to; ++i) {
            json answer;
            const int status =
                post(base(port) + (ue ? kUes : kPdus), request(i, ue, operation), &answer);
            if (status == 204) {
                ++count;
                continue;
            }
            EXPECT_EQ(status, 200) << answer;
            const auto failures = answer.value("acuFailureList", json::object());
            EXPECT_EQ(failures.size(), 1U) << answer;
            for (const auto& [supi, items] : failures.items()) {
                EXPECT_EQ(items.at(0).at("reason"),
                          ue ? "EXCEED_MAX_UE_NUM" : "EXCEED_MAX_PDU_NUM");
            }
        }
        return count;
    }

    static json primary() {
        return {{"nsac_service_area", "centre"},
                {"primary",
                 {{"service_areas", {"east", "west"}},
                  {"ues_per_request", 4},
                  {"pdus_per_request", 5},
                  {"reserved_percent", 0},
                  {"rebalance_seconds", 5}}}};
    }
    static json local(const char* area) {
        return {{"nsac_service_area", area}, {"primary_nsacf_base_url", base(17797)}};
    }

    http2::Client client_{http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                           .key_path = CERTS_DIR "/hello-nf/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt",
                                           .verify = {}}};
    std::unique_ptr<nf_test::SpawnedProcess> nrf_;
};

TEST_F(NsacfHierarchyEndToEnd, TwoAreasShareTheSlicesMaximumAlsoAcrossARestartOfThePrimary) {
    auto centre = start(17797, primary());
    const auto east = start(17798, local("east"));
    const auto west = start(17799, local("west"));
    // Until the primary has a token and knows which NSACFs there are, nobody is admitted.
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return admitted(17798, true, 0, 1) == 1; }, 30s));
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return admitted(17799, false, 0, 1) == 1; }, 30s));

    // 4 + 4 UEs to the east, the last 2 to the west.
    EXPECT_EQ(admitted(17798, true, 1, 6), 5);
    EXPECT_EQ(admitted(17799, true, 20, 30), 2);
    EXPECT_EQ(admitted(17799, false, 1, 10) + admitted(17798, false, 20, 50), 19);

    // The primary starts again and does not know what it gave. It asks before it gives more.
    centre.reset();
    centre = start(17797, primary());
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return admitted(17799, true, 40, 41) == 1; }, 40s));
    EXPECT_EQ(admitted(17799, true, 41, 60) + admitted(17798, true, 60, 70), 1)
        << "6 in the east and 3 in the west before";

    // One leaves: its place is free in its own area.
    EXPECT_EQ(admitted(17799, true, 40, 41, {{"updateFlag", "DECREASE"}}), 1);
    EXPECT_EQ(admitted(17799, true, 70, 71), 1);
}

TEST_F(NsacfHierarchyEndToEnd, AVisitedNetworkAdmitsRoamersUpToWhatTheirHomeNetworkGives) {
    const auto home = start(
        17797,
        {{"home_plmns", json::array({plmn("71")})},
         {"primary", {{"ues_per_request", 2}, {"pdus_per_request", 2}, {"reserved_percent", 0}}},
         {"roaming_partners",
          json::array({{{"plmn", plmn("70")},
                        {"slices",
                         json::array({{{"sst", 2},
                                       {"first_ues", 3},
                                       {"max_ues", 5},
                                       {"first_pdus", 1},
                                       {"max_pdus", 3}}})}}})}});
    const auto visited =
        start(17798,
              {{"roaming_partners",
                json::array({{{"plmn", plmn("71")}, {"nsacf_base_url", base(17797)}}})}});
    const json roamer{
        {"plmnId", plmn("71")}, {"servingPlmnId", plmn("70")}, {"nsacMode", "VPLMN_ADMISSION"}};
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return admitted(17798, true, 0, 1, roamer) == 1; }, 30s));
    EXPECT_EQ(admitted(17798, true, 1, 10, roamer), 2) << "first_ues is 3";
    EXPECT_EQ(admitted(17798, false, 0, 10, roamer), 1);

    auto assisted = roamer;
    assisted["nsacMode"] = "VPLMN_WITH_HPLMN_ASSISTANCE";
    EXPECT_EQ(admitted(17798, true, 10, 20, assisted), 2) << "max_ues is 5";
    EXPECT_EQ(admitted(17798, false, 10, 20, assisted), 2);

    json quota;
    EXPECT_EQ(post(base(17797) + "/nnsacf-nsac/v1/slices/roaming-quotas/query",
                   {{"snssai", {{"sst", 2}}}, {"plmnId", plmn("70")}, {"quotaType", "BOTH"}},
                   &quota),
              200);
    EXPECT_EQ(quota.value("maxUesNumber", 0), 5) << quota;
    EXPECT_EQ(quota.value("maxPdusNumber", 0), 3) << quota;
    EXPECT_EQ(post(base(17797) + "/nnsacf-nsac/v1/slices/roaming-quotas/query",
                   {{"snssai", {{"sst", 2}}}, {"plmnId", plmn("72")}, {"quotaType", "BOTH"}}),
              404)
        << "no agreement";
}

} // namespace
