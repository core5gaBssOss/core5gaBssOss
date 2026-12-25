// ADR-0859: the SMF's own N4 address and port are settings, against the real SMF binary. The SMF
// gets 127.0.0.2:8805 and the scripted UPF has 127.0.0.1:8805, so each has its own address and both
// use the PFCP port, as on two hosts. TS 29.244: the Node ID of the Association Setup and the CP
// F-SEID of the Session Establishment name the SMF, and the UPF sends its own request (Session
// Report, 7.5.8) there. NRF, SMF and PCF are the real binaries. The UPF uses this project's PFCP
// library, so this is no test against another vendor's.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>

#include "no_charging.hpp"
#include "pfcp_core/common_ies.hpp"
#include "scripted_upf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr std::array<std::uint8_t, 4> kSmfN4{127, 0, 0, 2};

struct SmfN4Env {
    SmfN4Env() {
        ::setenv("SMF_PFCP_BIND_ADDRESS", "127.0.0.2", 1);
        ::setenv("SMF_PFCP_BIND_PORT", "8805", 1);
        ::setenv("SMF_PFCP_ADVERTISED_IPV4", "127.0.0.2", 1);
    }
    ~SmfN4Env() { clear(); }
    static void clear() {
        ::unsetenv("SMF_PFCP_BIND_ADDRESS");
        ::unsetenv("SMF_PFCP_BIND_PORT");
        ::unsetenv("SMF_PFCP_ADVERTISED_IPV4");
    }
};

sbi_core::http2::TlsConfig test_tls() {
    return sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    };
}

std::string fetch_smf_token() {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nsmf-pdusession&targetNfType=SMF";
    auto resp = nf_test::send_token_request(req);
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

template <typename Pred> bool eventually(Pred pred, std::chrono::milliseconds limit = 5000ms) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return pred();
}

} // namespace

TEST(SmfN4Identity, AssociationSessionReportAndDeletionUseTheConfiguredAddress) {
    nf_test::ScriptedUpf upf(
        boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.2"), 8805));
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    std::this_thread::sleep_for(200ms);
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
    const SmfN4Env env;
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);

    ASSERT_TRUE(eventually([&] { return upf.association_node_id().has_value(); }, 15000ms))
        << "no PFCP association";
    EXPECT_EQ(upf.association_node_id(), kSmfN4);

    sbi_core::http2::Client client(test_tls());
    ASSERT_TRUE(eventually(
        [&] {
            sbi_core::http2::ClientRequest probe;
            probe.method = "GET";
            probe.url = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent";
            return client.send(probe).has_value();
        },
        10000ms))
        << "pcf never became reachable";
    const std::string token = fetch_smf_token();
    ASSERT_FALSE(token.empty());
    const std::string api = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";

    std::string ref;
    for (int attempt = 0; attempt < 60 && ref.empty(); ++attempt) {
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body =
            json{
                {"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                {"servingNetwork", json{{"mcc", "999"}, {"mnc", "70"}}},
                {"anType", "3GPP_ACCESS"},
                {"smContextStatusUri", "https://example.com/sm-status"},
                {"supi", "imsi-999700000000859"},
                {"pduSessionId", 5},
                {"dnn", "internet"},
                {"sNssai", json{{"sst", 1}}},
                {"n1SmMsg", json{{"contentId", "n1SmMsg"}}},
            }
                .dump();
        sbi_core::multipart::Part n1_part;
        n1_part.content_type = "application/vnd.3gpp.5gnas";
        n1_part.content_id = "n1SmMsg";
        n1_part.body = std::string("\x2E\x05\x01\xC1", 4);
        const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
        sbi_core::http2::ClientRequest create;
        create.method = "POST";
        create.url = api;
        create.headers.emplace("content-type", encoded.content_type_header);
        create.headers.emplace("authorization", "Bearer " + token);
        create.body = encoded.body;
        const auto resp = client.send(create);
        if (resp.has_value() && resp->status == 201 && upf.cp_f_seid().has_value()) {
            const auto loc = resp->headers.find("location");
            if (loc != resp->headers.end()) {
                ref = loc->second.substr(loc->second.rfind('/') + 1);
            }
        }
        if (ref.empty()) {
            std::this_thread::sleep_for(250ms);
        }
    }
    ASSERT_FALSE(ref.empty()) << "no PDU session got an N4 session";
    const auto f_seid = upf.cp_f_seid();
    ASSERT_TRUE(f_seid.has_value());
    EXPECT_EQ(f_seid->ipv4, kSmfN4);

    // The UPF's own request, to the CP F-SEID's address and the PFCP port.
    upf.send_downlink_data_report(f_seid->seid);
    ASSERT_TRUE(eventually([&] { return upf.report_responses() >= 1; }))
        << "the SMF did not answer the Session Report Request at its own address";
    EXPECT_EQ(upf.last_report_response_cause(), pfcp_core::Cause::RequestAccepted);

    sbi_core::http2::ClientRequest release;
    release.method = "POST";
    release.url = api + "/" + ref + "/release";
    release.headers.emplace("content-type", "application/json");
    release.headers.emplace("authorization", "Bearer " + token);
    release.body = "{}";
    const auto released = client.send(release);
    ASSERT_TRUE(released.has_value());
    EXPECT_EQ(released->status, 204) << released->body;
    EXPECT_TRUE(eventually([&] { return upf.deletions() == 1; })) << "no Session Deletion Request";
}

// An address no UPF can use stops the SMF at start, instead of sessions failing later.
TEST(SmfN4Identity, AnUnusableAddressStopsTheSmf) {
    for (const char* bad : {"0.0.0.0", "smf.example", "10.0.0"}) {
        const SmfN4Env env;
        ::setenv("SMF_PFCP_ADVERTISED_IPV4", bad, 1);
        nf_test::SpawnedProcess smf(SMF_PATH);
        ASSERT_GT(smf.pid(), 0);
        siginfo_t info{};
        ASSERT_TRUE(eventually([&] {
            return waitid(
                       P_PID, static_cast<id_t>(smf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) ==
                       0 &&
                   info.si_pid == smf.pid();
        })) << "the SMF runs with pfcp_advertised_ipv4 "
            << bad;
        const int status = smf.wait_for_exit();
        EXPECT_FALSE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << bad;
    }
}
