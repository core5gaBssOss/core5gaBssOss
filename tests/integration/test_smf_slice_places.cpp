// ADR-0959: a PDU session gives its place in the network slice back to the NSACF when it ends or
// when its set-up fails (TS 23.501 5.15.11.2, Nnsacf_NSAC NumOfPDUsUpdate). SlicePlaces alone, and
// real nrf and smf processes with the NSACF, the PCF and the UPF scripted in this process.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "no_charging.hpp"
#include "scripted_upf.hpp"
#include "slice_places.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
namespace http2 = sbi_core::http2;

const json kPlace{{"supi", "imsi-999700000000959"},
                  {"pduSessionId", 5},
                  {"anType", "3GPP_ACCESS"},
                  {"sNssai", {{"sst", 1}, {"sd", "000001"}}}};

class Requests {
public:
    void add(const json& request) {
        const std::scoped_lock lock(mutex_);
        for (const auto& info : request.at("pduACRequestInfo")) {
            for (const auto& op : info.at("acuOperationList")) {
                flags_.push_back(op.at("updateFlag").get<std::string>());
                last_ = info;
            }
        }
    }
    std::vector<std::string> flags() {
        const std::scoped_lock lock(mutex_);
        return flags_;
    }
    json last() {
        const std::scoped_lock lock(mutex_);
        return last_;
    }

private:
    std::mutex mutex_;
    std::vector<std::string> flags_;
    json last_;
};

class KeptState : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override {
        const std::scoped_lock lock(mutex_);
        entries_[key] = value;
    }
    void remove(const std::string& key) override {
        const std::scoped_lock lock(mutex_);
        entries_.erase(key);
    }
    std::vector<std::pair<std::string, std::string>> load() override {
        const std::scoped_lock lock(mutex_);
        return {entries_.begin(), entries_.end()};
    }

private:
    std::mutex mutex_;
    std::map<std::string, std::string> entries_;
};

using Flags = std::vector<std::string>;

} // namespace

// TS 29.502 5.2.2.7.1: a new session with the ID of an old one that is still here. The old one
// ends after the new one has the place.
TEST(SmfSlicePlaces, APlaceIsGivenBackWithTheLastSessionThatHasIt) {
    Requests requests;
    smf::SlicePlaces places([&](const json& request) {
        requests.add(request);
        return true;
    });
    places.take(kPlace);
    places.take(kPlace);
    places.give_back(kPlace);
    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(requests.flags().empty()) << "the new session still has the place";
    places.give_back(kPlace);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return !requests.flags().empty(); }, 2s));
    places.give_back(kPlace);
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(requests.flags(), Flags{"DECREASE"});
    EXPECT_EQ(requests.last().at("supi"), kPlace.at("supi"));
    EXPECT_EQ(requests.last().at("pduSessionId"), 5);
    EXPECT_EQ(requests.last().at("anType"), "3GPP_ACCESS");
    EXPECT_EQ(requests.last().at("acuOperationList").at(0).at("snssai"), kPlace.at("sNssai"));
}

TEST(SmfSlicePlaces, APlaceThatIsStillToBeGivenBackSurvivesARestart) {
    KeptState state;
    std::atomic<int> asked{0};
    {
        smf::SlicePlaces places(
            [&](const json&) {
                ++asked;
                return false;
            },
            &state);
        places.take(kPlace);
        places.give_back(kPlace);
        ASSERT_TRUE(nf_test::wait_until_ready([&] { return asked > 0; }, 2s));
    }
    EXPECT_EQ(state.load().size(), 1U);
    Requests requests;
    smf::SlicePlaces places(
        [&](const json& request) {
            requests.add(request);
            return true;
        },
        &state);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return requests.flags() == Flags{"DECREASE"} && state.load().empty(); }, 2s));
}

// The NSACF must not get the request that gives the old session's place back after the one that
// asks for the new session's.
TEST(SmfSlicePlaces, ANewSessionWaitsForTheRequestThatIsOnItsWay) {
    std::atomic<bool> sending{false};
    std::atomic<bool> answered{false};
    smf::SlicePlaces places([&](const json&) {
        sending = true;
        std::this_thread::sleep_for(300ms);
        answered = true;
        return true;
    });
    places.take(kPlace);
    places.give_back(kPlace);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return sending.load(); }, 2s));
    places.take(kPlace);
    EXPECT_TRUE(answered);
}

TEST(SmfSlicePlaces, ASessionThatEndsAndASetUpThatFailsGiveTheirPlaceBack) {
    const http2::TlsConfig tls{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                               .key_path = CERTS_DIR "/hello-nf/key.pem",
                               .ca_path = CERTS_DIR "/ca/ca.crt",
                               .verify = {}};
    boost::asio::io_context ioc;
    Requests requests;
    std::atomic<int> refusals{1}; // so many DECREASE requests are answered with 503
    http2::Server nsacf(ioc, "127.0.0.1", 19959, tls);
    nsacf.add_route("POST", "/nnsacf-nsac/v1/slices/pdus", [&](const http2::Request& req) {
        const auto body = json::parse(req.body);
        requests.add(body);
        http2::Response resp;
        resp.status = body.dump().contains("DECREASE") && refusals-- > 0 ? 503 : 204;
        return resp;
    });
    nsacf.start();
    std::atomic<bool> policy{true};
    http2::Server pcf(ioc, "127.0.0.1", 7783, tls);
    const std::string policies = "/npcf-smpolicycontrol/v1/sm-policies";
    pcf.add_route("POST", policies, [&](const http2::Request&) {
        if (!policy) {
            return http2::Response::json(403, R"({"status":403,"cause":"USER_UNKNOWN"})");
        }
        const auto config = json::parse(std::ifstream(CONFIG_DIR "/pcf.json"));
        auto resp = http2::Response::json(
            201, config.at("dnn_policy_decisions").at(0).at("smPolicyDecision").dump());
        resp.headers.emplace("location", "https://127.0.0.1:7783" + policies + "/p1");
        return resp;
    });
    pcf.add_route("POST", policies + "/{id}/delete", [](const http2::Request&) {
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
    pcf.start();
    std::jthread server_thread([&] { ioc.run(); });
    const struct Stop {
        boost::asio::io_context& ioc;
        ~Stop() { ioc.stop(); }
    } stop{ioc};

    nf_test::ScriptedUpf upf;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f9", "AMF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000062f9", "PCF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000061f9", "NSACF");
    ::setenv("SMF_NSACF_BASE_URL", "https://127.0.0.1:19959", 1);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ::unsetenv("SMF_NSACF_BASE_URL");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));

    http2::Client client(tls);
    nf_test::attach_test_tokens(client);
    const auto post = [&](const std::string& path, const std::string& type, std::string body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts" + path;
        req.headers.emplace("content-type", type);
        req.body = std::move(body);
        return client.send(req);
    };
    const auto create = [&] {
        sbi_core::multipart::Part data;
        data.content_type = "application/json";
        data.body = json{{"servingNfId", "00000000-0000-4000-8000-0000000064f9"},
                         {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                         {"anType", "3GPP_ACCESS"},
                         {"smContextStatusUri", "https://example.com/sm-status"},
                         {"supi", kPlace.at("supi")},
                         {"pduSessionId", 5},
                         {"dnn", "ims"},
                         {"sNssai", {{"sst", 1}}},
                         {"n1SmMsg", {{"contentId", "n1SmMsg"}}}}
                        .dump();
        sbi_core::multipart::Part n1;
        n1.content_type = "application/vnd.3gpp.5gnas";
        n1.content_id = "n1SmMsg";
        n1.body = {0x2E, 0x05, 0x01, static_cast<char>(0xC1)};
        const auto encoded = sbi_core::multipart::encode({data, n1});
        return post("", encoded.content_type_header, encoded.body);
    };

    std::string ref;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = create();
            if (!resp.has_value() || resp->status != 201) {
                return false;
            }
            const auto& location = resp->headers.find("location")->second;
            ref = location.substr(location.rfind('/') + 1);
            return true;
        },
        20s));
    // What earlier tries left is given back by the time the session is there.
    ASSERT_FALSE(requests.flags().empty());
    EXPECT_EQ(requests.flags().back(), "INCREASE");
    const auto before = requests.flags().size();

    refusals = 1;
    const auto released = post("/" + ref + "/release", "application/json", "{}");
    ASSERT_TRUE(released.has_value());
    EXPECT_EQ(released->status, 204);
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return requests.flags().size() == before + 2; }, 9s))
        << "asked again after the 503";
    auto flags = requests.flags();
    EXPECT_EQ(Flags(flags.begin() + static_cast<std::ptrdiff_t>(before), flags.end()),
              (Flags{"DECREASE", "DECREASE"}));
    EXPECT_EQ(requests.last().at("supi"), kPlace.at("supi"));
    EXPECT_EQ(requests.last().at("pduSessionId"), 5);

    policy = false;
    const auto refused = create();
    ASSERT_TRUE(refused.has_value());
    EXPECT_NE(refused->status, 201);
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return requests.flags().size() == before + 4; }, 5s));
    flags = requests.flags();
    EXPECT_EQ(Flags(flags.end() - 2, flags.end()), (Flags{"INCREASE", "DECREASE"}));

    // ADR-0962, TS 29.502 5.2.2.2.1: the UE sets the same PDU session up anew, and nobody released
    // the old one.
    policy = true;
    const auto ref_of = [](const auto& resp) {
        const auto& location = resp->headers.find("location")->second;
        return location.substr(location.rfind('/') + 1);
    };
    const auto first = create();
    ASSERT_TRUE(first.has_value() && first->status == 201);
    const auto second = create();
    ASSERT_TRUE(second.has_value() && second->status == 201);
    const auto old_one = post("/" + ref_of(first) + "/release", "application/json", "{}");
    ASSERT_TRUE(old_one.has_value());
    EXPECT_EQ(old_one->status, 404) << "the old session is still there";
    const auto new_one = post("/" + ref_of(second) + "/release", "application/json", "{}");
    ASSERT_TRUE(new_one.has_value());
    EXPECT_EQ(new_one->status, 204);
}
