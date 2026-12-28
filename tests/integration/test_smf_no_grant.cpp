// ADR-0826, ADR-0830, ADR-0891: no data without quota, and a session whose quota the CHF does not
// renew keeps asking for it. Real nrf, smf and pcf processes; the UPF and the CHF are scripted in
// this process.
//
// TS 32.255 V19.7.0 5.2.1.8: without a grant the SMF's default termination action applies, here to
// drop the packets. TS 29.244 V19.6.0 5.2.2.3.1: the UPF reports again only against thresholds the
// SMF provides.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "chf_requests.hpp"
#include "scripted_upf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
namespace http2 = sbi_core::http2;

constexpr std::uint32_t kSessionUrr = 1;   // the SMF's URR for the default rating group
constexpr std::uint64_t kStep = 1'000'000; // config/smf.json no_grant_report_octets

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class ServerThread {
public:
    explicit ServerThread(boost::asio::io_context& ioc)
        : ioc_(ioc), thread_([&ioc] { ioc.run(); }) {}
    ~ServerThread() {
        ioc_.stop();
        thread_.join();
    }
    ServerThread(const ServerThread&) = delete;
    ServerThread& operator=(const ServerThread&) = delete;

private:
    boost::asio::io_context& ioc_;
    std::thread thread_;
};

// Answers Create and every Update with what the test set.
class ScriptedChf {
public:
    explicit ScriptedChf(const json& create) : server_(ioc_, "127.0.0.1", 7784, test_tls()) {
        const std::string api = "/nchf-convergedcharging/v3/chargingdata";
        server_.add_route("POST", api, [this, create](const http2::Request& req) {
            {
                const std::scoped_lock lock(mutex_);
                if (out_of_order_) {
                    http2::Response r;
                    r.status = 503;
                    return r;
                }
                creates_.push_back(json::parse(req.body));
                keys_.push_back(req.headers.find("3gpp-sbi-request-info")->second);
                if (lose_answers_) {
                    http2::Response r;
                    r.status = 504;
                    return r;
                }
            }
            auto r = answer(req, create);
            r.status = 201;
            r.headers.emplace("location", "https://127.0.0.1:7784/chargingdata/chg-1");
            return r;
        });
        server_.add_route("POST", api + "/{ref}/update", [this](const http2::Request& req) {
            const std::scoped_lock lock(mutex_);
            updates_.push_back(json::parse(req.body));
            if (out_of_order_) {
                http2::Response r;
                r.status = 503;
                return r;
            }
            return answer(req, next_);
        });
        server_.add_route("POST", api + "/{ref}/release", [this](const http2::Request& req) {
            const std::scoped_lock lock(mutex_);
            releases_.push_back(json::parse(req.body));
            keys_.push_back(req.headers.find("3gpp-sbi-request-info")->second);
            http2::Response r;
            r.status = lose_answers_ ? 504 : 204;
            return r;
        });
        server_.start();
        thread_.emplace(ioc_);
    }
    void next(json unit_information) {
        const std::scoped_lock lock(mutex_);
        next_ = std::move(unit_information);
    }
    void out_of_order(bool yes) {
        const std::scoped_lock lock(mutex_);
        out_of_order_ = yes;
    }
    // It works on each Create and Release, and the SMF does not hear of it.
    void lose_answers(bool yes) {
        const std::scoped_lock lock(mutex_);
        lose_answers_ = yes;
    }
    // The idempotency keys of the Creates and Releases, in order.
    std::vector<std::string> keys() {
        const std::scoped_lock lock(mutex_);
        return keys_;
    }
    std::vector<json> creates() {
        const std::scoped_lock lock(mutex_);
        return creates_;
    }
    std::vector<json> updates() {
        const std::scoped_lock lock(mutex_);
        return updates_;
    }
    std::vector<json> releases() {
        const std::scoped_lock lock(mutex_);
        return releases_;
    }

private:
    static http2::Response answer(const http2::Request& req, const json& information) {
        const auto body = json::parse(req.body);
        json units = json::array();
        for (const auto& usage : body.value("multipleUnitUsage", json::array())) {
            auto unit = information;
            unit["ratingGroup"] = usage.at("ratingGroup");
            units.push_back(unit);
        }
        return http2::Response::json(
            200,
            json{{"invocationTimeStamp", body.at("invocationTimeStamp")},
                 {"invocationSequenceNumber", body.at("invocationSequenceNumber")},
                 {"multipleUnitInformation", units}}
                .dump());
    }
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::mutex mutex_;
    json next_ = json::object();
    bool out_of_order_ = false;
    bool lose_answers_ = false;
    std::vector<std::string> keys_;
    std::vector<json> creates_;
    std::vector<json> updates_;
    std::vector<json> releases_;
    std::optional<ServerThread> thread_;
};

using Limits = std::pair<std::uint64_t, std::uint64_t>;

// Threshold and quota of the Create or Update URR in a message.
std::optional<Limits> urr_limits(const std::vector<std::uint8_t>& message, pfcp_core::IeType type) {
    const auto find = [](const auto& ies, pfcp_core::IeType type) {
        return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
    };
    const auto ies = pfcp_core::decode_ies(message);
    const auto* urr = ies ? find(*ies, type) : nullptr;
    const auto inner = urr != nullptr ? pfcp_core::decode_ies(urr->value) : std::nullopt;
    if (!inner) {
        return std::nullopt;
    }
    const auto* threshold = find(*inner, pfcp_core::IeType::VolumeThreshold);
    const auto* quota = find(*inner, pfcp_core::IeType::VolumeQuota);
    if (threshold == nullptr || quota == nullptr) {
        return std::nullopt;
    }
    return std::pair{pfcp_core::decode_volume_total(threshold->value).value_or(0),
                     pfcp_core::decode_volume_total(quota->value).value_or(0)};
}

// The Gate Status of a Create or Update QER in a message.
std::optional<pfcp_core::GateStatus>
qer_gate(const std::vector<std::uint8_t>& message, pfcp_core::IeType type, std::uint32_t qer_id) {
    const auto ies = pfcp_core::decode_ies(message);
    if (!ies) {
        return std::nullopt;
    }
    for (const auto& ie : *ies) {
        if (ie.type != static_cast<std::uint16_t>(type)) {
            continue;
        }
        const auto inner = pfcp_core::decode_ies(ie.value);
        if (!inner) {
            continue;
        }
        const auto* id =
            pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::QerId));
        const auto* gate =
            pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus));
        if (id != nullptr && gate != nullptr && pfcp_core::decode_qer_id(id->value) == qer_id) {
            return pfcp_core::decode_gate_status(gate->value);
        }
    }
    return std::nullopt;
}

std::string smf_token() {
    http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nsmf-pdusession&targetNfType=SMF";
    const auto resp = nf_test::send_token_request(req);
    return resp && resp->status == 200
               ? json::parse(resp->body).at("access_token").get<std::string>()
               : "";
}

http2::ClientRequest
create_session(const std::string& token, const std::string& dnn, std::uint8_t psi = 5) {
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json{{"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                          {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                          {"anType", "3GPP_ACCESS"},
                          {"ratType", "NR"},
                          {"smContextStatusUri", "https://example.com/sm-status"},
                          {"supi", "imsi-999700000000826"},
                          {"pduSessionId", psi},
                          {"dnn", dnn},
                          {"sNssai", {{"sst", 1}}},
                          {"n1SmMsg", {{"contentId", "n1SmMsg"}}}}
                         .dump();
    sbi_core::multipart::Part n1_part;
    n1_part.content_type = "application/vnd.3gpp.5gnas";
    n1_part.content_id = "n1SmMsg";
    const std::vector<std::uint8_t> establishment_request{0x2E, psi, 0x01, 0xC1};
    n1_part.body.assign(establishment_request.begin(), establishment_request.end());
    const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
    http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
    req.headers.emplace("content-type", encoded.content_type_header);
    req.headers.emplace("authorization", "Bearer " + token);
    req.body = encoded.body;
    return req;
}

// The scripted peers and the real NFs; start() sets up one PDU session.
class Lab {
public:
    explicit Lab(const json& create) : chf(create), amf_(amf_ioc_, "127.0.0.1", 7778, test_tls()) {
        amf_.add_route("POST",
                       "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                       [this](const http2::Request& req) {
                           {
                               const std::scoped_lock lock(amf_mutex_);
                               to_phone_.push_back(req);
                           }
                           return http2::Response::json(
                               200, json{{"cause", "N1_N2_TRANSFER_INITIATED"}}.dump());
                       });
        amf_.start();
        amf_thread_.emplace(amf_ioc_);
    }

    // start() without the session.
    void start_nfs() {
        ::setenv("SMF_QUOTA_THRESHOLD_PERCENT", "90", 1); // the figures below
        nrf_.emplace(NRF_PATH);
        std::this_thread::sleep_for(200ms);
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f1", "AMF");
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000082f6", "CHF");
        smf_.emplace(SMF_PATH);
        pcf_.emplace(PCF_PATH);
        http2::Client client(test_tls());
        for (const std::string url :
             {"https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/nonexistent/retrieve",
              "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent"}) {
            http2::ClientRequest probe;
            probe.method = "GET";
            probe.url = url;
            ASSERT_TRUE(nf_test::wait_until_ready([&] { return client.send(probe).has_value(); },
                                                  std::chrono::seconds(10)))
                << url;
        }
    }

    std::optional<http2::ClientResponse> ask_for_session(const std::string& dnn = "internet",
                                                         std::uint8_t psi = 5) {
        http2::Client client(test_tls());
        const auto resp = client.send(create_session(smf_token(), dnn, psi));
        return resp.has_value() ? std::optional(*resp) : std::nullopt;
    }

    void start(const std::string& dnn = "internet") {
        ASSERT_NO_FATAL_FAILURE(start_nfs());
        const auto token = smf_token();
        ASSERT_FALSE(token.empty());
        http2::Client client(test_tls());
        // Retried until the N4 association is up and the session got its N4 session.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                const auto resp = client.send(create_session(token, dnn));
                return resp && resp->status == 201 && upf.cp_seid().has_value();
            },
            std::chrono::seconds(15)));
    }

    // One usage report; returns the limits of the Update URR it leads to, if one comes.
    std::optional<Limits> report(std::uint64_t total) {
        const auto before = upf.modifications().size();
        upf.send_usage_report(*upf.cp_seid(), kSessionUrr, ur_seqn_++, total);
        std::optional<Limits> limits;
        (void)nf_test::wait_until_ready(
            [&] {
                const auto all = upf.modifications();
                for (auto i = before; i < all.size() && !limits; ++i) {
                    limits = urr_limits(all[i], pfcp_core::IeType::UpdateUrr);
                }
                return limits.has_value();
            },
            std::chrono::seconds(5));
        return limits;
    }

    // The N1N2MessageTransfers the SMF sent.
    std::vector<http2::Request> to_phone() {
        const std::scoped_lock lock(amf_mutex_);
        return to_phone_;
    }

    ScriptedChf chf;
    nf_test::ScriptedUpf upf;

private:
    std::mutex amf_mutex_;
    std::vector<http2::Request> to_phone_;
    boost::asio::io_context amf_ioc_;
    http2::Server amf_;
    std::optional<ServerThread> amf_thread_;
    std::optional<nf_test::SpawnedProcess> nrf_;
    std::optional<nf_test::SpawnedProcess> smf_;
    std::optional<nf_test::SpawnedProcess> pcf_;
    std::uint32_t ur_seqn_ = 0;
};

} // namespace

// ADR-0891: while no CHF answers, the UPF's quota stays as it is, and the report is sent again: the
// same request, because the CHF may have it. The first answer brings the new quota.
TEST(SmfNoGrant, WithoutAnAnswerThereIsNoNewQuotaUntilTheChfIsBack) {
    ::setenv("SMF_CHARGING_RETRY_SECONDS", "1", 1);
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    ::unsetenv("SMF_CHARGING_RETRY_SECONDS");
    EXPECT_EQ(urr_limits(lab.upf.establishment(), pfcp_core::IeType::CreateUrr),
              (Limits{9'000, 10'000}));

    lab.chf.next({{"resultCode", "SUCCESS"}, {"grantedUnit", {{"totalVolume", 10'000}}}});
    lab.chf.out_of_order(true);
    EXPECT_FALSE(lab.report(9'000).has_value());
    // The rest of the grant is used up in the meantime.
    EXPECT_FALSE(lab.report(10'000).has_value());
    lab.chf.out_of_order(false);

    std::optional<Limits> last;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            for (const auto& message : lab.upf.modifications()) {
                if (const auto found = urr_limits(message, pfcp_core::IeType::UpdateUrr)) {
                    EXPECT_LE(found->second, 20'000U);
                    last = found;
                }
            }
            return last == Limits{19'000, 20'000};
        },
        std::chrono::seconds(15)));

    std::map<std::int64_t, std::uint64_t> used; // by invocation
    for (const auto& update : lab.chf.updates()) {
        const auto octets = update.at("multipleUnitUsage")
                                .at(0)
                                .at("usedUnitContainer")
                                .at(0)
                                .at("totalVolume")
                                .get<std::uint64_t>();
        const auto number = update.at("invocationSequenceNumber").get<std::int64_t>();
        const bool repeated = used.contains(number);
        EXPECT_EQ(update.value("retransmissionIndicator", false), repeated);
        EXPECT_EQ(used.try_emplace(number, octets).first->second, octets);
    }
    EXPECT_EQ(used, (std::map<std::int64_t, std::uint64_t>{{2, 9'000}, {3, 10'000}}));
}

// ADR-0963: the CHF opened a session whose answer the SMF never got. The UE was refused, so the SMF
// asks again and closes it; or it would hold the customer's money for ever.
TEST(SmfLostChargingAnswer, TheSessionOfARefusedSetUpIsClosed) {
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    lab.chf.lose_answers(true);
    const auto creates = lab.chf.creates().size();
    const auto earlier = lab.chf.keys().size();
    const auto refused = lab.ask_for_session("ims", 6);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->status, 403);
    lab.chf.lose_answers(false);

    const auto of_ims = [](const json& request) {
        return request.at("pDUSessionChargingInformation")
                   .at("pduSessionInformation")
                   .at("dnnId") == "ims";
    };
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto all = lab.chf.releases();
            return !all.empty() && of_ims(all.back());
        },
        std::chrono::seconds(20)));
    const auto release = lab.chf.releases().back();
    EXPECT_EQ(release.at("invocationSequenceNumber"), 2);
    EXPECT_EQ(release.at("subscriberIdentifier"), "imsi-999700000000826");
    EXPECT_FALSE(release.contains("multipleUnitUsage"));
    const auto all = lab.chf.creates();
    ASSERT_GE(all.size(), creates + 2);
    EXPECT_FALSE(all.at(creates).contains("retransmissionIndicator"));
    EXPECT_EQ(all.back().at("retransmissionIndicator"), true);
    const auto keys = lab.chf.keys();
    EXPECT_NE(keys.back(), keys.at(keys.size() - 2)) << "the Release is another request";
    ASSERT_EQ(keys.size(), earlier + all.size() - creates + 1);
    EXPECT_EQ(std::count(keys.begin() + static_cast<std::ptrdiff_t>(earlier),
                         keys.end(),
                         keys.at(earlier)),
              static_cast<std::ptrdiff_t>(all.size() - creates))
        << "without the same key the CHF opens one more session";
    std::this_thread::sleep_for(3s);
    EXPECT_EQ(lab.chf.keys().size(), keys.size()) << "answered, so not sent again";
}

TEST(SmfLostChargingAnswer, AReleaseIsSentUntilTheChfHasIt) {
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    const auto made = lab.ask_for_session();
    ASSERT_TRUE(made.has_value());
    ASSERT_EQ(made->status, 201);
    const auto& location = made->headers.find("location")->second;
    const auto earlier = lab.chf.releases().size();
    lab.chf.lose_answers(true);
    http2::ClientRequest release;
    release.method = "POST";
    release.url =
        "https://127.0.0.1:7779" + location.substr(location.find("/nsmf-pdusession")) + "/release";
    release.headers.emplace("content-type", "application/json");
    release.headers.emplace("authorization", "Bearer " + smf_token());
    release.body = "{}";
    http2::Client client(test_tls());
    const auto released = client.send(release);
    ASSERT_TRUE(released.has_value());
    EXPECT_EQ(released->status, 204) << "the phone does not wait for the CHF";
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return lab.chf.releases().size() >= earlier + 2; },
                                          std::chrono::seconds(20)));
    lab.chf.lose_answers(false);
    const auto sent = lab.chf.releases().size();
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return lab.chf.releases().size() > sent; },
                                          std::chrono::seconds(20)));
    const auto all = lab.chf.releases();
    auto first = all.at(earlier);
    first["retransmissionIndicator"] = true;
    EXPECT_EQ(all.back(), first);
    const auto keys = lab.chf.keys();
    EXPECT_EQ(keys.back(), keys.at(keys.size() - 2));
}

namespace {

class SavedRequests final : public nf_config::StateMap {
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

} // namespace

TEST(SmfChfRequests, ARestartedSmfGoesOn) {
    using smf::ChfRequests;
    SavedRequests saved;
    const ChfRequests::Request create{
        .network = "",
        .path = "",
        .body = {{"invocationSequenceNumber", 1}, {"multipleUnitUsage", json::array()}}};
    {
        ChfRequests before([](const auto&, const auto&) { return std::nullopt; }, &saved);
        before.begin("answered", create);
        before.answered("answered");
        before.begin("under way", create); // the SMF dies while it waits for the answer
    }
    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> sent;
    ChfRequests after(
        [&](const std::string& key, const ChfRequests::Request& request) {
            const std::scoped_lock lock(mutex);
            sent.emplace_back(key, request.path);
            return std::optional(request.path.empty()
                                     ? ChfRequests::Answer{.status = 201, .ref = "chg-9"}
                                     : ChfRequests::Answer{.status = 204, .ref = {}});
        },
        &saved);
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return after.open() == 0; }, std::chrono::seconds(5)));
    const std::scoped_lock lock(mutex);
    EXPECT_EQ(sent,
              (std::vector<std::pair<std::string, std::string>>{
                  {"under way", ""}, {"under way-release", "/chg-9/release"}}));
    EXPECT_TRUE(saved.load().empty());
}

TEST(SmfChfRequests, OneThatAlwaysFailsHoldsUpNoOther) {
    using smf::ChfRequests;
    for (const bool answers : {true, false}) {
        ChfRequests requests(
            [&](const std::string& key, const auto&) -> std::optional<ChfRequests::Answer> {
                if (key == "a") {
                    return answers ? std::optional(ChfRequests::Answer{.status = 500, .ref = {}})
                                   : std::nullopt;
                }
                return ChfRequests::Answer{.status = 204, .ref = {}};
            },
            nullptr,
            {.first = 20ms, .longest = 40ms, .give_up = 24h});
        for (const std::string key : {"a", "b", "c"}) {
            requests.begin(key, {.network = "", .path = "/chg-1/release", .body = json::object()});
            requests.not_answered(key);
        }
        EXPECT_TRUE(nf_test::wait_until_ready([&] { return requests.open() == 1; },
                                              std::chrono::seconds(5)))
            << answers;
    }
}

TEST(SmfChfRequests, WhatIsAnAnswer) {
    using smf::ChfRequests;
    for (const int status : {201, 204, 400, 403, 404}) {
        EXPECT_TRUE(ChfRequests::decided(status)) << status;
    }
    for (const int status : {0, 401, 408, 429, 500, 503, 504}) {
        EXPECT_FALSE(ChfRequests::decided(status)) << status;
    }
}

// ADR-0891: a session that cannot be charged would have no quota, so there is none.
TEST(SmfNoGrant, WithoutAChfThereIsNoSession) {
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    const auto sessions = lab.upf.establishments();
    lab.chf.out_of_order(true);
    const auto refused = lab.ask_for_session();
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->status, 403);
    const auto parts =
        sbi_core::multipart::parse(refused->headers.find("content-type")->second, refused->body);
    ASSERT_TRUE(parts.has_value());
    ASSERT_EQ(parts->size(), 2U);
    // PDU SESSION ESTABLISHMENT REJECT (0xC3), session 5, 5GSM cause #38 "network failure".
    EXPECT_EQ(parts->at(1).body, std::string("\x2E\x05\x01\xC3\x26", 5));
    EXPECT_EQ(lab.upf.establishments(), sessions);
    lab.chf.out_of_order(false);
    EXPECT_EQ(lab.ask_for_session()->status, 201);
}

// ADR-0830: the packets of a refused service are dropped (TS 32.255 5.2.1.8).
class SmfNoQuotaDrop : public ::testing::Test {
protected:
    void SetUp() override { ::setenv("SMF_NO_QUOTA_RETRY_SECONDS", "1", 1); }
    void TearDown() override { ::unsetenv("SMF_NO_QUOTA_RETRY_SECONDS"); }
    // Waits for a Session Modification after the first `from` that sets the session QER's gates.
    static std::optional<bool> next_gate_closed(Lab& lab, std::size_t from) {
        std::optional<bool> closed;
        (void)nf_test::wait_until_ready(
            [&] {
                const auto all = lab.upf.modifications();
                for (auto i = from; i < all.size() && !closed; ++i) {
                    if (const auto gate = qer_gate(all[i], pfcp_core::IeType::UpdateQer, 1)) {
                        EXPECT_EQ(gate->ul_closed, gate->dl_closed);
                        closed = gate->ul_closed;
                    }
                }
                return closed.has_value();
            },
            std::chrono::seconds(6));
        return closed;
    }
    static std::optional<Limits> last_limits(Lab& lab) {
        std::optional<Limits> limits;
        for (const auto& message : lab.upf.modifications()) {
            if (const auto found = urr_limits(message, pfcp_core::IeType::UpdateUrr)) {
                limits = found;
            }
        }
        return limits;
    }
};

TEST_F(SmfNoQuotaDrop, ASubscriberWithoutBalanceIsBlockedUntilTheChfGrantsAgain) {
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    const auto created = qer_gate(lab.upf.establishment(), pfcp_core::IeType::CreateQer, 1);
    ASSERT_TRUE(created.has_value());
    EXPECT_FALSE(created->ul_closed);

    lab.chf.next({{"resultCode", "QUOTA_LIMIT_REACHED"}});
    auto from = lab.upf.modifications().size();
    lab.upf.send_usage_report(*lab.upf.cp_seid(), kSessionUrr, 100, 9'000);
    EXPECT_EQ(next_gate_closed(lab, from), true);
    EXPECT_FALSE(last_limits(lab).has_value()) << "ADR-0891: no quota that the CHF did not grant";

    // No packets, so no reports: the SMF asks by itself, and reports no usage.
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return lab.chf.updates().size() >= 2; },
                                          std::chrono::seconds(5)));
    const json ask = lab.chf.updates().back().at("multipleUnitUsage").at(0);
    EXPECT_TRUE(ask.contains("requestedUnit"));
    EXPECT_FALSE(ask.contains("usedUnitContainer"));

    // The subscriber topped up.
    lab.chf.next({{"grantedUnit", {{"totalVolume", 10'000}}}});
    const auto opened = [&] {
        const auto all = lab.upf.modifications();
        for (const auto& message : all) {
            const auto gate = qer_gate(message, pfcp_core::IeType::UpdateQer, 1);
            if (gate && !gate->ul_closed) {
                return true;
            }
        }
        return false;
    };
    ASSERT_TRUE(nf_test::wait_until_ready(opened, std::chrono::seconds(6)));
    EXPECT_EQ(last_limits(lab), (Limits{18'000, 19'000}));
    const auto asked = lab.chf.updates().size();
    std::this_thread::sleep_for(2500ms);
    EXPECT_EQ(lab.chf.updates().size(), asked) << "still asking after the grant";
}

TEST_F(SmfNoQuotaDrop, ASessionRefusedQuotaAtCreateStartsBlocked) {
    Lab lab({{"resultCode", "QUOTA_LIMIT_REACHED"}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    const auto created = qer_gate(lab.upf.establishment(), pfcp_core::IeType::CreateQer, 1);
    ASSERT_TRUE(created.has_value());
    EXPECT_TRUE(created->ul_closed);
    EXPECT_TRUE(created->dl_closed);

    lab.chf.next({{"grantedUnit", {{"totalVolume", 10'000}}}});
    const auto is_open = [&] {
        for (const auto& message : lab.upf.modifications()) {
            const auto gate = qer_gate(message, pfcp_core::IeType::UpdateQer, 1);
            if (gate && !gate->ul_closed && !gate->dl_closed) {
                return true;
            }
        }
        return false;
    };
    EXPECT_TRUE(nf_test::wait_until_ready(is_open, std::chrono::seconds(6)));
}

// The service is authorized without units (TS 32.291 resultCode): not a refusal. It is measured and
// has no quota to run into.
TEST_F(SmfNoQuotaDrop, AServiceAuthorizedWithoutUnitsIsNotBlocked) {
    Lab lab({{"resultCode", "QUOTA_MANAGEMENT_NOT_APPLICABLE"}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    const auto created = qer_gate(lab.upf.establishment(), pfcp_core::IeType::CreateQer, 1);
    ASSERT_TRUE(created.has_value());
    EXPECT_FALSE(created->ul_closed);
    constexpr std::uint64_t kNoLimit = std::uint64_t{1} << 62;
    const auto limits = urr_limits(lab.upf.establishment(), pfcp_core::IeType::CreateUrr);
    ASSERT_TRUE(limits.has_value());
    EXPECT_EQ(limits->first, kStep);
    EXPECT_GT(limits->second, kNoLimit);

    lab.chf.next({{"resultCode", "QUOTA_MANAGEMENT_NOT_APPLICABLE"}});
    const auto next = lab.report(kStep);
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(next->first, 2 * kStep);
    EXPECT_GT(next->second, kNoLimit);

    lab.chf.next({{"resultCode", "SUCCESS"}, {"grantedUnit", {{"totalVolume", 10'000}}}});
    EXPECT_EQ(lab.report(2 * kStep), (Limits{2 * kStep + 9'000, 2 * kStep + 10'000}));
}

// ADR-0851: what a roaming-, RAT- or UPF-scoped price needs, on the first request and the later
// ones.
TEST(SmfNoGrant, TheChfIsToldTheNetworksTheRadioAndTheUpf) {
    Lab lab({{"grantedUnit", {{"totalVolume", 1'000'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    lab.chf.next({{"resultCode", "SUCCESS"}, {"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_TRUE(lab.report(900'000).has_value());
    ASSERT_FALSE(lab.chf.creates().empty());
    ASSERT_FALSE(lab.chf.updates().empty());
    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    for (const auto& request : {lab.chf.creates().back(), lab.chf.updates().back()}) {
        const auto& pdu = request.at("pDUSessionChargingInformation").at("pduSessionInformation");
        EXPECT_EQ(pdu.at("servingCNPlmnId"), plmn);
        EXPECT_EQ(pdu.at("hPlmnId"), plmn);
        EXPECT_EQ(pdu.at("ratType"), "NR");
        EXPECT_EQ(request.at("multipleUnitUsage").at(0).at("uPFID"),
                  "00000000-0000-4000-8000-0000000066f0");
    }
}

// ADR-0745: an online SDF flow (the IMS voice rule) without units stays closed, whether the CHF
// sends no grant or a zero one. ADR-0891: and so does the default flow.
class SmfNoGrantVoice : public ::testing::TestWithParam<const char*> {};

TEST_P(SmfNoGrantVoice, AVoiceFlowWithoutAGrantAtCreateKeepsItsGateClosed) {
    Lab lab(json::parse(GetParam()));
    ASSERT_NO_FATAL_FAILURE(lab.start("ims"));
    const auto gate = qer_gate(lab.upf.establishment(), pfcp_core::IeType::CreateQer, 10);
    ASSERT_TRUE(gate.has_value()) << "no QER for the voice flow";
    EXPECT_TRUE(gate->ul_closed);
    EXPECT_TRUE(gate->dl_closed);
    EXPECT_EQ(urr_limits(lab.upf.establishment(), pfcp_core::IeType::CreateUrr), (Limits{0, 0}));
    const auto session = qer_gate(lab.upf.establishment(), pfcp_core::IeType::CreateQer, 1);
    ASSERT_TRUE(session.has_value());
    EXPECT_TRUE(session->ul_closed && session->dl_closed);
}

INSTANTIATE_TEST_SUITE_P(Answers,
                         SmfNoGrantVoice,
                         ::testing::Values("{}", R"({"grantedUnit": {"totalVolume": 0}})"));

// ADR-0872: a UPF that is gone (true: silent, false: started again). Its sessions are released with
// "reactivation requested", and charged with the last figure it reported.
class SmfLostUpf : public ::testing::TestWithParam<bool> {
protected:
    void SetUp() override { ::setenv("SMF_UPF_HEARTBEAT_SECONDS", "1", 1); }
    void TearDown() override { ::unsetenv("SMF_UPF_HEARTBEAT_SECONDS"); }
};

TEST_P(SmfLostUpf, ItsSessionsAreChargedAndSetUpAgainByThePhone) {
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_NO_FATAL_FAILURE(lab.start());
    // The tries before the UPF was there were released when the next one came (ADR-0962).
    const auto earlier = lab.chf.releases().size();
    lab.chf.next({{"grantedUnit", {{"totalVolume", 10'000}}}});
    ASSERT_TRUE(lab.report(9'000).has_value());
    ASSERT_TRUE(lab.report(18'000).has_value());
    ASSERT_EQ(lab.chf.releases().size(), earlier);
    const auto before = lab.to_phone().size();

    if (GetParam()) {
        lab.upf.fall_silent();
    } else {
        lab.upf.start_again();
    }
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return lab.to_phone().size() > before; },
                                          std::chrono::seconds(20)));
    ASSERT_EQ(lab.chf.releases().size(), earlier + 1);
    const auto released = lab.chf.releases().back();
    EXPECT_EQ(
        released.at("multipleUnitUsage").at(0).at("usedUnitContainer").at(0).at("totalVolume"),
        18'000);
    EXPECT_EQ(lab.upf.deletions(), 0u) << "that UPF has no such session";

    const auto transfer = lab.to_phone().at(before);
    const auto parts =
        sbi_core::multipart::parse(transfer.headers.find("content-type")->second, transfer.body);
    ASSERT_TRUE(parts.has_value());
    // TS 23.502 4.3.4.2 step 3b: the user plane was active, so the gNB is told as well.
    ASSERT_EQ(parts->size(), 3u);
    EXPECT_EQ(json::parse(parts->at(0).body)
                  .at("n2InfoContainer")
                  .at("smInfo")
                  .at("n2InfoContent")
                  .at("ngapIeType"),
              "PDU_RES_REL_CMD");
    EXPECT_EQ(parts->at(2).body, std::string("\x10")) << "cause: nas, normal release";
    EXPECT_FALSE(json::parse(parts->at(0).body).contains("skipInd"))
        << "TS 24.501 6.3.3.2: not with cause #39";
    // PDU SESSION RELEASE COMMAND (0xD3), session 5, 5GSM cause #39.
    EXPECT_EQ(parts->at(1).body, std::string("\x2E\x05\x00\xD3\x27", 5));
}

INSTANTIATE_TEST_SUITE_P(Ways, SmfLostUpf, ::testing::Bool());

TEST(SmfNoUpf, ASessionWithoutOneIsRefusedWithACause) {
    ::setenv("SMF_REQUIRE_UPF", "true", 1);
    ::setenv("SMF_UPF_HEARTBEAT_SECONDS", "1", 1);
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    lab.start();
    ::unsetenv("SMF_REQUIRE_UPF");
    ::unsetenv("SMF_UPF_HEARTBEAT_SECONDS");
    ASSERT_FALSE(HasFatalFailure());
    const auto before = lab.to_phone().size();
    lab.upf.fall_silent();
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return lab.to_phone().size() > before; },
                                          std::chrono::seconds(20)));
    http2::Client client(test_tls());
    const auto creates = lab.chf.creates().size();
    const auto resp = client.send(create_session(smf_token(), "internet"));
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->status, 403);
    const auto parts =
        sbi_core::multipart::parse(resp->headers.find("content-type")->second, resp->body);
    ASSERT_TRUE(parts.has_value());
    // PDU SESSION ESTABLISHMENT REJECT (0xC3), 5GSM cause #26.
    EXPECT_EQ(parts->at(1).body, std::string("\x2E\x05\x01\xC3\x1A", 5));
    EXPECT_EQ(lab.chf.creates().size(), creates) << "nothing was opened at the CHF";
}

// ADR-0939: a DNN with too many new sessions. The phone is told how long to wait.
TEST(SmfCongested, ASessionAboveTheLimitIsRefusedWithABackOffTime) {
    std::ifstream in(CONFIG_DIR "/smf.json");
    auto config = json::parse(in);
    config["congestion_control"] =
        json::array({{{"dnn", "ims"},
                      {"sessions_per_minute", 0},
                      {"back_off_seconds", {{"from", 90}, {"to", 90}}}}});
    const auto file = std::filesystem::temp_directory_path() /
                      ("smf-congested-" + std::to_string(::getpid()) + ".json");
    std::ofstream(file) << config.dump();
    ::setenv("SMF_CONFIG_FILE", file.c_str(), 1);
    Lab lab({{"grantedUnit", {{"totalVolume", 10'000}}}});
    lab.start(); // "internet" has no limit
    ::unsetenv("SMF_CONFIG_FILE");
    std::filesystem::remove(file);
    ASSERT_FALSE(HasFatalFailure());
    const auto creates = lab.chf.creates().size();
    const auto resp = lab.ask_for_session("ims");
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->status, 503);
    const auto parts =
        sbi_core::multipart::parse(resp->headers.find("content-type")->second, resp->body);
    ASSERT_TRUE(parts.has_value());
    EXPECT_EQ(json::parse(parts->at(0).body).at("error").at("cause"), "DNN_CONGESTION");
    // 5GSM cause #26 and the back-off timer: 3 times 30 seconds.
    EXPECT_EQ(parts->at(1).body, std::string("\x2E\x05\x01\xC3\x1A\x37\x01\x83", 8));
    EXPECT_EQ(lab.chf.creates().size(), creates) << "nothing was opened at the CHF";
}
