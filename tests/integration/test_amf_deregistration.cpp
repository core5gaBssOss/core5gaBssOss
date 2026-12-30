// ADR-0393: the first end-to-end exercise of the AMF's UE-originating Deregistration procedure
// (TS 23.502 §4.2.2.3.2) over real NGAP/SCTP + NAS, closing the LI programme's ADR-0378
// prerequisite 3 (Deregistration/IdentifierDeassociation had codecs but no conformant trigger --
// see ADR-0440's own "still blocked" section).
//
// Two scenarios, mirroring TS 33.128 6.2.2.2.3's own two distinct UE-initiated trigger bullets:
//  - A normal deregistration after a real PDU session exists: this AMF must send DEREGISTRATION
//    ACCEPT, release the SM context with SMF, terminate the AM Policy Association with PCF, and
//    send a real AMF-INITIATED NGAP UEContextReleaseCommand (Cause=nas/deregister) -- the
//    direction handle_ue_context_release_request's own header comment used to say this lab had no
//    trigger for.
//  - A "switch off" deregistration: TS 24.501 §5.5.2.2.2 forbids DEREGISTRATION ACCEPT for this
//    case, so the first (and only) message this driver should see back is the NGAP release
//    itself.
//
// What is genuinely being checked, beyond framing. DeregistrationRequest is MAC'd with the UE's
// own KNASint at the exact uplink COUNT auth_state.next_uplink_count actually holds after a real
// PDU session establishment (3, not a guessed constant -- see UeAuthState::next_uplink_count's own
// comment for why this matters), and DEREGISTRATION ACCEPT is deciphered and MAC-verified here
// against those same keys -- a wrong key or count fails silently, exactly like every earlier stage
// in this suite. The peer-NF calls (SMF ReleaseSMContext, PCF DeleteIndividualAMPolicyAssociation)
// are exercised for real over real mTLS HTTP/2, but their own correctness is covered by their own
// dedicated test files; this test's job is proving the AMF orchestrates them and completes the
// real NAS+NGAP procedure, not re-verifying their HTTP mechanics.
//
// Real, disclosed scope. This test drives the realistic, common path (register -> establish a PDU
// session -> deregister); the other reachable path into Phase::Done (a ServiceRequest reconnect
// immediately followed by a Deregistration) is not covered here -- see UeAuthState::guti's own
// comment for the one real, disclosed difference that path has (no gUTI in the resulting LI
// xIRIs). LI itself is not exercised end to end here either: this AMF process runs with LI
// disabled (config/amf.json's default), so LiPoi's own report_deregistration/
// report_identifier_deassociation hooks are compile-verified only, same disclosed limit ADR-0440
// already recorded for its own NGAP-side hooks.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aka_crypto/kdf.hpp"
#include "ngap_test_gnb.hpp"
#include "no_charging.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_test_provisioning.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;

// Same lab constants test_amf_ngap_handover.cpp already establishes and drives this exact NF
// fleet with -- duplicated rather than shared, matching this suite's own per-TU convention.
constexpr const char* kAmfNgapAddress = "127.0.0.5";
constexpr std::uint16_t kAmfNgapPort = 38412;
constexpr std::uint32_t kGnbId = 0x000033; // clear of the handover test's 0x11/0x22
constexpr const char* kDnn = "internet";
constexpr std::uint8_t kSst = 1;
constexpr std::uint32_t kSd = 0x000001;
constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";

constexpr const char* kAusfProbe =
    "https://127.0.0.1:7782/nausf-auth/v1/ue-authentications/nonexistent/eap-session";
constexpr const char* kUdmProbe = "https://127.0.0.1:7780/nudm-ueau/v1/nonexistent/nonexistent";
constexpr const char* kUdrProbe =
    "https://127.0.0.1:7781/nudr-dr/v1/subscription-data/nonexistent/nonexistent";
constexpr const char* kPcfProbe = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/none";
constexpr const char* kSmfProbe =
    "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/nonexistent/retrieve";

struct Lab {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess ausf{AUSF_PATH};
    nf_test::SpawnedProcess pcf{PCF_PATH};
    nf_test::SpawnedProcess smf{SMF_PATH};
    nf_test::SpawnedProcess amf{AMF_PATH};
};

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

// Same load-bearing reason test_amf_ngap_handover.cpp's own copy documents: AMF's NGAP listener is
// up long before AUSF/UDM/UDR/PCF/SMF are, and none of AMF's own calls to them retry. ADR-0617:
// 10 s per peer on a plain build, scaled for sanitizer builds (nf_test::wait_until_ready).
void wait_for_sbi_peers(const std::vector<const char*>& urls,
                        std::chrono::milliseconds base_timeout = std::chrono::seconds(10)) {
    auto client = make_client();
    for (const char* url : urls) {
        const bool reachable = nf_test::wait_until_ready(
            [&] {
                sbi_core::http2::ClientRequest req;
                req.method = "GET";
                req.url = url;
                return client.send(req).has_value();
            },
            base_timeout,
            std::chrono::milliseconds(50));
        ASSERT_TRUE(reachable) << "NF never became reachable: " << url;
    }
    ASSERT_TRUE(nf_test::wait_ue_can_register())
        << "the AMF or the UDM never registered at the NRF";
}

struct RegisteredUe {
    bool expects_reject = false;
    bool sms_requested = false;
    std::uint64_t amf_ue_id = 0;
    nf_test::NasKeys keys;
    // ADR-0393: this UE's own real assigned 5G-GUTI value bytes (extracted from the deciphered
    // RegistrationAccept), so build_deregistration_request can carry a real identity instead of a
    // fabricated one -- see ue_nas_driver.hpp's own comment on why AMF doesn't need to interpret
    // it but a real UE (and this driver, mirroring one) still sends one.
    std::vector<std::uint8_t> guti_value;
    // ADR-0665: the InitialContextSetupRequest that carried the RegistrationAccept.
    bool accept_in_initial_context_setup = false;
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    // ADR-0754: the deciphered RegistrationAccept, to check its TAI list.
    std::vector<std::uint8_t> accept_plain;
    // ADR-0960: a registration request that names the UE by its 5G-GUTI, instead of the one with
    // its SUCI. The AMF then asks for the SUCI.
    std::vector<std::uint8_t> unnamed_request;
    // In: this UE is registered on the connection with this RAN-UE-NGAP-ID, which must be released.
    std::optional<std::uint32_t> replaces_ran_ue_id{};
};

// Identical to test_amf_ngap_handover.cpp's own register_ue, plus capturing the real 5G-GUTI this
// test needs that one didn't. Duplicated rather than factored into a shared header, matching this
// suite's own per-TU convention (see that file's own remarks on why).
void register_ue(NgapTestGnb& gnb,
                 std::uint32_t ran_ue_id,
                 RegisteredUe& out,
                 const std::vector<std::uint8_t>& ue_security_capability = {0xE0, 0xE0},
                 std::uint8_t expected_algorithms = 0x22) {
    const auto registration = nf_test::build_registration_request(
        nf_test::kTestSupi, out.sms_requested, ue_security_capability);
    ASSERT_FALSE(registration.empty());
    gnb.send_raw(gnb.build_initial_ue_message(
        ran_ue_id, out.unnamed_request.empty() ? registration : out.unnamed_request));

    auto challenge_pdu = gnb.receive_raw();
    ASSERT_FALSE(challenge_pdu.empty()) << "AMF sent nothing after the RegistrationRequest";
    if (!out.unnamed_request.empty()) {
        NgapTestGnb::DownlinkNas identity;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(challenge_pdu, identity));
        ASSERT_EQ(identity.nas_pdu, (std::vector<std::uint8_t>{0x7e, 0x00, 0x5b, 0x01}))
            << "expected an IDENTITY REQUEST for the SUCI";
        ASSERT_GT(registration.size(), 6U);
        const auto end = registration.begin() + 6 + (registration[4] << 8 | registration[5]);
        std::vector<std::uint8_t> response{0x7e, 0x00, 0x5c};
        response.insert(response.end(), registration.begin() + 4, end);
        gnb.send_raw(gnb.build_uplink_nas_transport(identity.amf_ue_id, ran_ue_id, response));
        challenge_pdu = gnb.receive_raw();
        ASSERT_FALSE(challenge_pdu.empty()) << "AMF sent nothing after the IDENTITY RESPONSE";
    }
    NgapTestGnb::DownlinkNas challenge_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(challenge_pdu, challenge_nas));
    const auto challenge = nf_test::parse_authentication_request(challenge_nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());

    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value()) << "AUTN did not authenticate the network";

    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id, ran_ue_id, nf_test::build_authentication_response(*res_star)));

    const auto smc_pdu = gnb.receive_raw();
    ASSERT_FALSE(smc_pdu.empty());
    NgapTestGnb::DownlinkNas smc_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(smc_pdu, smc_nas));
    ASSERT_GE(smc_nas.nas_pdu.size(), 10u);
    ASSERT_EQ(smc_nas.nas_pdu[9], 0x5D) << "expected a SecurityModeCommand";

    out.amf_ue_id = challenge_nas.amf_ue_id;
    // ADR-0864: the UE uses the algorithms the command selects (TS 24.501 9.11.3.34: ciphering in
    // the high half octet, integrity in the low one).
    ASSERT_GE(smc_nas.nas_pdu.size(), 11u);
    ASSERT_EQ(smc_nas.nas_pdu[10], expected_algorithms);
    out.keys = nf_test::derive_nas_keys(*challenge,
                                        nf_test::kTestSupi,
                                        kServingNetworkName,
                                        smc_nas.nas_pdu[10] >> 4,
                                        smc_nas.nas_pdu[10] & 0x0F);
    ASSERT_TRUE(
        nf_test::security_mode_command_is_valid(out.keys, smc_nas.nas_pdu, ue_security_capability));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id,
        ran_ue_id,
        nf_test::build_security_mode_complete(out.keys, /*uplink_count=*/0)));

    if (out.replaces_ran_ue_id.has_value()) {
        EXPECT_EQ(NgapTestGnb::release_command_ran_ue_id(gnb.receive_raw()),
                  *out.replaces_ran_ue_id);
    }
    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty())
        << "AMF answered nothing after SecurityModeComplete -- MAC verification failed";
    NgapTestGnb::DownlinkNas accept_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, accept_nas));
    out.accept_in_initial_context_setup = accept_nas.from_initial_context_setup;
    if (accept_nas.from_initial_context_setup) {
        ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(accept_pdu, out.ics));
    }

    const auto accept_plain =
        nf_test::open_secured_downlink(out.keys, /*downlink_count=*/1, accept_nas.nas_pdu);
    ASSERT_TRUE(accept_plain.has_value())
        << "RegistrationAccept's MAC did not verify against the UE's own KNASint";
    ASSERT_GE(accept_plain->size(), 3u);
    out.accept_plain = *accept_plain;
    if (out.expects_reject) {
        ASSERT_EQ((*accept_plain)[2], 0x44) << "not a RegistrationReject";
        return;
    }
    ASSERT_EQ((*accept_plain)[2], 0x42) << "deciphered downlink was not a RegistrationAccept";

    const auto guti_value = nf_test::extract_guti_from_registration_accept(*accept_plain);
    ASSERT_TRUE(guti_value.has_value())
        << "RegistrationAccept carried no 5G-GUTI IE (ADR-0075 says this AMF always sends one)";
    out.guti_value = *guti_value;
}

// Identical to test_amf_ngap_handover.cpp's own establish_pdu_session -- see that file for the
// full commentary on why each assertion here is real rather than a framing check.
void establish_pdu_session(NgapTestGnb& gnb,
                           const RegisteredUe& ue,
                           std::uint32_t ran_ue_id,
                           std::uint8_t pdu_session_id,
                           std::uint8_t pti) {
    gnb.send_raw(
        gnb.build_uplink_nas_transport(ue.amf_ue_id,
                                       ran_ue_id,
                                       nf_test::build_registration_complete(ue.keys,
                                                                            /*uplink_count=*/1)));

    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        ran_ue_id,
        nf_test::build_pdu_session_establishment_request(ue.keys,
                                                         /*uplink_count=*/2,
                                                         pdu_session_id,
                                                         pti,
                                                         kDnn,
                                                         kSst,
                                                         kSd)));

    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty())
        << "nothing came back after the PDU Session Establishment Request";
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, dl));

    const auto plain = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/2, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value());

    const auto n1_sm = nf_test::extract_dl_nas_payload_container(*plain);
    ASSERT_TRUE(n1_sm.has_value());
    ASSERT_GE(n1_sm->size(), 4u);
    EXPECT_EQ((*n1_sm)[0], 0x2E);
    EXPECT_EQ((*n1_sm)[1], pdu_session_id);
    EXPECT_EQ((*n1_sm)[2], pti);
    EXPECT_EQ((*n1_sm)[3], 0xC2) << "expected a PDU Session Establishment Accept";
    // ADR-0525: the PDU address (TS 24.501 9.11.4.10) follows the mandatory IEs (header 4, SSC
    // mode/type 1, QoS rules 2+6, Session-AMBR 1+6 = octet 20): IPv4 from config/smf.json's
    // "internet" pool, 10.45.0.0/16.
    ASSERT_GE(n1_sm->size(), 27u) << "no PDU address in the Accept";
    EXPECT_EQ((*n1_sm)[20], 0x29);
    EXPECT_EQ((*n1_sm)[21], 0x05);
    EXPECT_EQ((*n1_sm)[22], 0x01) << "PDU session type IPv4";
    EXPECT_EQ((*n1_sm)[23], 10);
    EXPECT_EQ((*n1_sm)[24], 45);
}

// ADR-0523: same Prometheus scrape as test_n28_sy_end_to_end.cpp's copy (value line anchored at
// the start of a line, unlabeled counter). -1 when unreachable or absent.
long scrape_metric_value(int port, const std::string& metric_name) {
    const int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        return -1;
    }
    timeval tv{2, 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(sock);
        return -1;
    }
    const std::string req = "GET /metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    if (send(sock, req.data(), req.size(), 0) < 0) {
        close(sock);
        return -1;
    }
    std::string body;
    char buf[4096];
    ssize_t n = 0;
    while ((n = recv(sock, buf, sizeof(buf), 0)) > 0) {
        body.append(buf, static_cast<std::size_t>(n));
    }
    close(sock);
    // Unlabeled ("name value") or labeled ("name{...} value") value line; a counter never added to
    // is not emitted at all, which is a real zero.
    std::size_t value_start = 0;
    if (const auto at = body.find("\n" + metric_name + " "); at != std::string::npos) {
        value_start = at + metric_name.size() + 2;
    } else if (const auto lb = body.find("\n" + metric_name + "{"); lb != std::string::npos) {
        const auto brace = body.find('}', lb);
        if (brace == std::string::npos) {
            return -1;
        }
        value_start = brace + 2;
    } else {
        return 0;
    }
    try {
        return std::stol(body.substr(value_start, body.find('\n', value_start) - value_start));
    } catch (const std::exception&) {
        return -1;
    }
}

constexpr int kSmfMetricsPort = 9466;

// The 5GSM message the UE received in a DL NAS TRANSPORT at `downlink_count`.
std::vector<std::uint8_t>
receive_n1_sm(NgapTestGnb& gnb, const RegisteredUe& ue, std::uint32_t downlink_count) {
    const auto pdu = gnb.receive_raw();
    if (pdu.empty()) {
        return {};
    }
    NgapTestGnb::DownlinkNas dl;
    if (!NgapTestGnb::extract_downlink_nas(pdu, dl)) {
        return {};
    }
    const auto plain = nf_test::open_secured_downlink(ue.keys, downlink_count, dl.nas_pdu);
    if (!plain.has_value()) {
        return {};
    }
    return nf_test::extract_dl_nas_payload_container(*plain).value_or(std::vector<std::uint8_t>{});
}

// ADR-0877: an SMF that keeps the answer for some sessions until it is told to go on. It names SM
// contexts "ref-<pduSessionId>".
class SlowSmf {
public:
    explicit SlowSmf(std::set<int> slow)
        : held_(std::move(slow)), server_(ioc_,
                                          "127.0.0.1",
                                          0,
                                          {.cert_path = CERTS_DIR "/smf/cert.pem",
                                           .key_path = CERTS_DIR "/smf/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt",
                                           .verify = {}}) {
        using sbi_core::http2::Request;
        using sbi_core::http2::Response;
        const std::string contexts = "/nsmf-pdusession/v1/sm-contexts";
        server_.add_route("POST", contexts, [this](const Request& req) {
            const auto parts =
                sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
            const auto body = nlohmann::json::parse(parts->at(0).body);
            const int psi = body.at("pduSessionId");
            std::unique_lock lock(mutex_);
            note("rat " + body.value("ratType", ""));
            note("create " + std::to_string(psi));
            changed_.wait(lock, [&] { return !held_.contains(psi); });
            note("created " + std::to_string(psi));
            auto resp = Response::json(201, "{}");
            resp.headers.emplace(
                "location", base() + "/nsmf-pdusession/v1/sm-contexts/ref-" + std::to_string(psi));
            return resp;
        });
        for (const char* what : {"modify", "release"}) {
            server_.add_route(
                "POST", contexts + "/{ref}/" + what, [this, what](const Request& req) {
                    const std::lock_guard lock(mutex_);
                    note(std::string(what) + " " + req.path_params.at("ref"));
                    return Response{.status = 204, .headers = {}, .body = {}};
                });
        }
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~SlowSmf() {
        go_on();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    SlowSmf(const SlowSmf&) = delete;
    SlowSmf& operator=(const SlowSmf&) = delete;
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }

    void go_on() {
        const std::lock_guard lock(mutex_);
        held_.clear();
        changed_.notify_all();
    }
    bool saw(const std::string& what, std::chrono::milliseconds within = std::chrono::seconds(5)) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock,
                                 within * static_cast<int>(nf_test::kSanitizerReadinessScale),
                                 [&] { return std::ranges::find(seen_, what) != seen_.end(); });
    }
    std::vector<std::string> seen() {
        const std::lock_guard lock(mutex_);
        return seen_;
    }

private:
    void note(std::string what) {
        seen_.push_back(std::move(what));
        changed_.notify_all();
    }
    std::mutex mutex_;
    std::condition_variable changed_;
    std::set<int> held_;
    std::vector<std::string> seen_;
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::vector<std::thread> threads_;
};

// The core without a real SMF: the AMF asks `smf`.
struct LabWithSlowSmf {
    explicit LabWithSlowSmf(std::set<int> slow) : smf(std::move(slow)) {
        ::setenv("AMF_SMF_BASE_URL", smf.base().c_str(), 1);
        amf.emplace(AMF_PATH);
        ::unsetenv("AMF_SMF_BASE_URL");
        // Tokens for an SMF are given out when one is registered.
        auto client = make_client();
        const bool registered = nf_test::wait_until_ready(
            [&] {
                sbi_core::http2::ClientRequest req;
                req.method = "PUT";
                req.url = "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/"
                          "0877aaaa-0000-4000-8000-000000000001";
                req.headers.emplace("content-type", "application/json");
                req.body = R"({"nfInstanceId":"0877aaaa-0000-4000-8000-000000000001",)"
                           R"("nfType":"SMF","nfStatus":"REGISTERED",)"
                           R"("ipv4Addresses":["127.0.0.1"]})";
                const auto resp = client.send(req);
                return resp.has_value() && resp->status < 300;
            },
            std::chrono::seconds(10),
            std::chrono::milliseconds(50));
        EXPECT_TRUE(registered) << "the scripted SMF is not registered";
    }
    SlowSmf smf;
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess ausf{AUSF_PATH};
    nf_test::SpawnedProcess pcf{PCF_PATH};
    std::optional<nf_test::SpawnedProcess> amf;
};

} // namespace

// The realistic, common path: register, establish a PDU session, then deregister normally
// (switchOff=false). Spans the same NF fleet the widest handover test does, plus a real
// Deregistration on top -- NRF, UDR, UDM, AUSF, AMF, PCF and SMF.
// ADR-0665: TS 23.502 V19.9.0 4.2.2.2.2 step 21, TS 38.413 V19.4.0 8.3.1. The RegistrationAccept
// reaches the gNB inside an INITIAL CONTEXT SETUP REQUEST whose Security Key is the KgNB the UE
// derives on its own (TS 33.501 V19.7.0 A.9, uplink NAS COUNT 0 of the Security Mode Complete,
// 6.8.1.2.2), and whose UE Security Capabilities are the UE's NAS ones in the NGAP bit layout
// (9.3.1.86). The AMF accepts the gNB's RESPONSE and the UE goes on to set up a PDU session.
TEST(AmfInitialContextSetup, RegistrationAcceptComesInInitialContextSetupWithTheUesKgnb) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_TRUE(ue.accept_in_initial_context_setup)
        << "the RegistrationAccept came in a DownlinkNASTransport, not an "
           "InitialContextSetupRequest";

    EXPECT_EQ(ue.ics.amf_ue_id, ue.amf_ue_id);
    EXPECT_EQ(ue.ics.ran_ue_id, kRanUeId);
    const auto kgnb = aka_crypto::derive_kgnb(ue.keys.kamf, 0, aka_crypto::kAccessType3gpp);
    EXPECT_EQ(ue.ics.security_key, std::vector<std::uint8_t>(kgnb.begin(), kgnb.end()));
    // The driver's NAS UE security capability is 0xE0/0xE0: EA0+EA1+EA2, IA0+IA1+IA2. NGAP has no
    // bit for algorithm 0, so NEA1+NEA2 is 0xC0 (a byte-for-byte copy would claim NEA3).
    EXPECT_EQ(ue.ics.nr_encryption, (std::vector<std::uint8_t>{0xC0, 0x00}));
    EXPECT_EQ(ue.ics.nr_integrity, (std::vector<std::uint8_t>{0xC0, 0x00}));
    EXPECT_EQ(ue.ics.eutra_encryption, (std::vector<std::uint8_t>{0x00, 0x00}));
    EXPECT_EQ(ue.ics.eutra_integrity, (std::vector<std::uint8_t>{0x00, 0x00}));
    // GUAMI: PLMN 999/70 and config/amf.json's AMF region 0, set 0, pointer 0.
    EXPECT_EQ(ue.ics.plmn, (std::vector<std::uint8_t>{0x99, 0xF9, 0x07}));
    EXPECT_EQ(ue.ics.amf_region_id, (std::vector<std::uint8_t>{0x00}));
    EXPECT_EQ(ue.ics.amf_set_id, (std::vector<std::uint8_t>{0x00, 0x00}));
    EXPECT_EQ(ue.ics.amf_pointer, (std::vector<std::uint8_t>{0x00}));
    EXPECT_EQ(ue.ics.sst, kSst);
    // No PDU Session Resource Setup List, hence no UE-AMBR (9.2.2.1 C-ifPDUsessionResourceSetup).
    EXPECT_FALSE(ue.ics.has_pdu_session_list);
    EXPECT_FALSE(ue.ics.has_ue_ambr);

    gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(ue.amf_ue_id, kRanUeId));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, 5, 1));
}

// ADR-0666: two UEs registering at the same time on one gNB association. The AMF dispatches each
// uplink by its RAN-UE-NGAP-ID; with one state per association (before), the second
// InitialUEMessage replaced the first UE's state, so the first UE's AuthenticationResponse was
// checked against the second UE's AUSF context and the first UE never got a SecurityModeCommand.
TEST(AmfMultiUe, TwoUesRegisterInterleavedOnOneAssociation) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    constexpr std::array<std::uint32_t, 2> kRanUeIds{11, 12};
    std::array<std::uint64_t, 2> amf_ue_ids{};
    std::array<nf_test::AuthChallenge, 2> challenges{};
    // Both RegistrationRequests first, each answered with its own AuthenticationRequest.
    for (std::size_t i = 0; i < 2; ++i) {
        gnb.send_raw(gnb.build_initial_ue_message(
            kRanUeIds[i], nf_test::build_registration_request(nf_test::kTestSupi)));
        const auto pdu = gnb.receive_raw();
        ASSERT_FALSE(pdu.empty()) << "no AuthenticationRequest for UE " << i;
        NgapTestGnb::DownlinkNas nas;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, nas));
        const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
        ASSERT_TRUE(challenge.has_value());
        amf_ue_ids[i] = nas.amf_ue_id;
        challenges[i] = *challenge;
    }
    ASSERT_NE(amf_ue_ids[0], amf_ue_ids[1]);

    // Then the AuthenticationResponses, the first UE's first.
    std::array<nf_test::NasKeys, 2> keys{};
    for (std::size_t i = 0; i < 2; ++i) {
        const auto res_star = nf_test::compute_res_star(challenges[i], kServingNetworkName);
        ASSERT_TRUE(res_star.has_value());
        gnb.send_raw(gnb.build_uplink_nas_transport(
            amf_ue_ids[i], kRanUeIds[i], nf_test::build_authentication_response(*res_star)));
        const auto smc_pdu = gnb.receive_raw();
        ASSERT_FALSE(smc_pdu.empty()) << "no SecurityModeCommand for UE " << i;
        NgapTestGnb::DownlinkNas smc;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(smc_pdu, smc));
        EXPECT_EQ(smc.amf_ue_id, amf_ue_ids[i]);
        ASSERT_GE(smc.nas_pdu.size(), 10u);
        ASSERT_EQ(smc.nas_pdu[9], 0x5D) << "expected a SecurityModeCommand for UE " << i;
        keys[i] = nf_test::derive_nas_keys(challenges[i], nf_test::kTestSupi, kServingNetworkName);
    }

    // Each SecurityModeComplete gets that UE's own RegistrationAccept, in its own Initial Context
    // Setup Request carrying its own IDs and KgNB.
    for (std::size_t i = 0; i < 2; ++i) {
        gnb.send_raw(gnb.build_uplink_nas_transport(
            amf_ue_ids[i],
            kRanUeIds[i],
            nf_test::build_security_mode_complete(keys[i], /*uplink_count=*/0)));
        const auto accept_pdu = gnb.receive_raw();
        ASSERT_FALSE(accept_pdu.empty()) << "no RegistrationAccept for UE " << i;
        NgapTestGnb::InitialContextSetupRequestInfo ics;
        ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(accept_pdu, ics));
        EXPECT_EQ(ics.amf_ue_id, amf_ue_ids[i]);
        EXPECT_EQ(ics.ran_ue_id, kRanUeIds[i]);
        const auto kgnb = aka_crypto::derive_kgnb(keys[i].kamf, 0, aka_crypto::kAccessType3gpp);
        EXPECT_EQ(ics.security_key, std::vector<std::uint8_t>(kgnb.begin(), kgnb.end()));
        const auto plain =
            nf_test::open_secured_downlink(keys[i], /*downlink_count=*/1, ics.nas_pdu);
        ASSERT_TRUE(plain.has_value()) << "UE " << i << "'s RegistrationAccept MAC did not verify";
        ASSERT_GE(plain->size(), 3u);
        EXPECT_EQ((*plain)[2], 0x42);
    }
}

// ADR-0666: a gNB that drops its association while the AMF is answering one of its UEs. The AMF's
// AuthenticationRequest then goes to a closed association and sctp_sendmsg fails (EPIPE); before
// the fix that exception left the association thread and terminated the whole AMF (seen twice on
// mastermind-007 when a UERANSIM gNB segfaulted). Now only that association ends: a second gNB can
// still set up and register a UE.
TEST(AmfMultiUe, AGnbDroppingMidProcedureDoesNotStopTheAmf) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    {
        NgapTestGnb dying;
        ASSERT_TRUE(dying.connect(kAmfNgapAddress, kAmfNgapPort));
        ASSERT_TRUE(dying.ng_setup(kGnbId));
        // The AMF calls the AUSF before it answers, so the association is gone by the time it
        // sends the AuthenticationRequest.
        dying.send_raw(dying.build_initial_ue_message(
            21, nf_test::build_registration_request(nf_test::kTestSupi)));
    } // ~NgapTestGnb closes the association
    // A pid stays valid for an unreaped child, so the AMF being alive is checked by its answer.
    std::this_thread::sleep_for(std::chrono::seconds(2));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort)) << "the AMF no longer accepts N2";
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 22, ue));
    EXPECT_TRUE(ue.accept_in_initial_context_setup);
}

// ADR-0666, v0.3.0 rebase: the PDU Session Resource Modify Response (ADR-0745 phase 2) came to
// main after #125 was written, so #125's per-UE key had no case for it. The dispatch then
// dereferenced a null UE state for it, which ends the AMF process. It must be keyed by its
// RAN-UE-NGAP-ID like the other UE-associated messages. Bytes: the pycrate reference response of
// test_amf_pdu_session_resource_modify.cpp, with this test's AMF-UE-NGAP-ID and RAN-UE-NGAP-ID
// (each one octet, so both fit the same 2-octet APER field).
TEST(AmfMultiUe, AModifyResponseForTheSecondUeOnAnAssociationIsRoutedToThatUe) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe first;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 31, first));
    RegisteredUe second;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 32, second));
    ASSERT_LT(second.amf_ue_id, 256U) << "the patched reference bytes carry a one-octet id";

    // 201a 0023 0000 04 | 000a 40 02 00 <amf> | 0055 40 02 00 <ran> | modified 5, failed 6
    std::vector<std::uint8_t> modify_response = {0x20,
                                                 0x1a,
                                                 0x00,
                                                 0x23,
                                                 0x00,
                                                 0x00,
                                                 0x04,
                                                 0x00,
                                                 0x0a,
                                                 0x40,
                                                 0x02,
                                                 0x00,
                                                 static_cast<std::uint8_t>(second.amf_ue_id),
                                                 0x00,
                                                 0x55,
                                                 0x40,
                                                 0x02,
                                                 0x00,
                                                 32,
                                                 0x00,
                                                 0x41,
                                                 0x40,
                                                 0x06,
                                                 0x00,
                                                 0x00,
                                                 0x05,
                                                 0x02,
                                                 0x00,
                                                 0x22,
                                                 0x00,
                                                 0x36,
                                                 0x40,
                                                 0x06,
                                                 0x00,
                                                 0x00,
                                                 0x06,
                                                 0x02,
                                                 0x00,
                                                 0x33};
    gnb.send_raw(modify_response);
    // A pid stays valid for an unreaped child, so the AMF being alive is checked by its answer.
    std::this_thread::sleep_for(std::chrono::seconds(1));

    // The same association still serves a new UE, and a new gNB can still set up.
    RegisteredUe third;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 33, third))
        << "the AMF stopped after the Modify Response";
    EXPECT_TRUE(third.accept_in_initial_context_setup);
    NgapTestGnb other;
    ASSERT_TRUE(other.connect(kAmfNgapAddress, kAmfNgapPort)) << "the AMF no longer accepts N2";
    ASSERT_TRUE(other.ng_setup(kGnbId + 1));
}

TEST(AmfDeregistration, NormalDeregistrationTearsDownSessionAndUeContext) {
    Lab lab;
    ASSERT_GT(lab.nrf.pid(), 0);
    ASSERT_GT(lab.udr.pid(), 0);
    ASSERT_GT(lab.udm.pid(), 0);
    ASSERT_GT(lab.ausf.pid(), 0);
    ASSERT_GT(lab.pcf.pid(), 0);
    ASSERT_GT(lab.smf.pid(), 0);
    ASSERT_GT(lab.amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kRanUeId, /*pdu_session_id=*/5, /*pti=*/1));

    // uplink_count=3: SecurityModeComplete=0, RegistrationComplete=1, the PDU Session
    // Establishment Request=2 -- auth_state.next_uplink_count is exactly this value once a real
    // PDU session exists (UeAuthState::next_uplink_count's own comment).
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_deregistration_request(ue.keys,
                                              /*uplink_count=*/3,
                                              ue.guti_value,
                                              /*switch_off=*/false)));

    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty())
        << "AMF sent nothing after the DeregistrationRequest -- it rejected the MAC/count, or "
           "the procedure stalled";
    NgapTestGnb::DownlinkNas accept_dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, accept_dl))
        << "expected a DownlinkNASTransport carrying DeregistrationAccept";
    const auto accept_plain =
        nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/3, accept_dl.nas_pdu);
    ASSERT_TRUE(accept_plain.has_value())
        << "DeregistrationAccept's MAC did not verify against the UE's own KNASint";
    ASSERT_GE(accept_plain->size(), 3u);
    EXPECT_EQ((*accept_plain)[2], 0x46) << "expected a DeregistrationAccept";

    const auto release_pdu = gnb.receive_raw();
    ASSERT_FALSE(release_pdu.empty())
        << "AMF never sent the AMF-INITIATED UEContextReleaseCommand this procedure owes";
    const auto summary = NgapTestGnb::summarize(release_pdu);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Initiating);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcUeContextRelease);
    long nas_cause = -1;
    ASSERT_TRUE(NgapTestGnb::parse_ue_context_release_command_nas_cause(release_pdu, nas_cause));
    constexpr long kCauseNasDeregister =
        2; // CauseNas_deregister, verified against generated/CauseNas.h
    EXPECT_EQ(nas_cause, kCauseNasDeregister)
        << "expected Cause=nas/deregister, the real AMF-INITIATED case ADR-0393 adds -- "
           "nas/normal-release is the pre-existing RAN-initiated case";

    // Confirm the release, exactly as a real gNB would -- exercises
    // handle_ue_context_release_complete's own ADR-0393 cleanup path end to end (not just
    // compile-verified).
    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, kRanUeId));
}

// TS 24.501 §5.5.2.2.2: the network shall NOT send DEREGISTRATION ACCEPT when switchOff is set --
// the first (and only) message this driver should see back is the NGAP release itself.
//
// Real, disclosed scope boundary shared with the normal-deregistration test above: this AMF only
// reaches its Deregistration handler from Phase::Done, and this build's own single-fixed-order
// scope (ADR-0031) means Done is only reached after a real PDU session exists (or a ServiceRequest
// reconnect, not covered by either test here). A switchOff deregistration straight after
// registration, with no PDU session ever established, is real UE behaviour (e.g. airplane mode)
// this build cannot exercise yet -- not silently worked around, just not this test's path. So this
// test establishes a PDU session first, exactly like the normal case, and only the final
// DeregistrationRequest's switchOff bit differs.
TEST(AmfDeregistration, SwitchOffDeregistrationSendsNoAccept) {
    Lab lab;
    ASSERT_GT(lab.nrf.pid(), 0);
    ASSERT_GT(lab.udr.pid(), 0);
    ASSERT_GT(lab.udm.pid(), 0);
    ASSERT_GT(lab.ausf.pid(), 0);
    ASSERT_GT(lab.pcf.pid(), 0);
    ASSERT_GT(lab.smf.pid(), 0);
    ASSERT_GT(lab.amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    constexpr std::uint32_t kRanUeId = 2;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kRanUeId, /*pdu_session_id=*/5, /*pti=*/1));

    gnb.send_raw(
        gnb.build_uplink_nas_transport(ue.amf_ue_id,
                                       kRanUeId,
                                       nf_test::build_deregistration_request(ue.keys,
                                                                             /*uplink_count=*/3,
                                                                             ue.guti_value,
                                                                             /*switch_off=*/true)));

    const auto release_pdu = gnb.receive_raw();
    ASSERT_FALSE(release_pdu.empty())
        << "AMF sent nothing after the switchOff DeregistrationRequest";
    // The FIRST thing back must be the NGAP release, not a DownlinkNASTransport carrying an
    // Accept -- extract_downlink_nas would still return true on a DownlinkNASTransport, so
    // checking summarize()'s outcome here is what actually proves no Accept was sent.
    const auto summary = NgapTestGnb::summarize(release_pdu);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Initiating);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcUeContextRelease);
    long nas_cause = -1;
    ASSERT_TRUE(NgapTestGnb::parse_ue_context_release_command_nas_cause(release_pdu, nas_cause));
    constexpr long kCauseNasDeregister = 2; // CauseNas_deregister
    EXPECT_EQ(nas_cause, kCauseNasDeregister);

    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, kRanUeId));
}

// ADR-0523, TS 23.502 4.3.4.2 trigger 1a: the UE's PDU SESSION RELEASE REQUEST reaches the SMF
// through the AMF (UpdateSMContext, TS 24.501 5.4.5.2.2), the PDU SESSION RELEASE COMMAND comes
// back with the UE's PTI and 5GSM cause #36 (TS 24.501 6.3.3.2), and the UE's RELEASE COMPLETE
// ends it: the SMF notifies the AMF (step 11), which then has no SM context left to release at
// deregistration.
TEST(PduSessionRelease, UeRequestedReleaseCompletesThroughAmfAndSmf) {
    Lab lab;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    constexpr std::uint8_t kPsi = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, kPsi, /*pti=*/1));

    constexpr std::uint8_t kReleasePti = 2;
    const std::vector<std::uint8_t> release_request{0x2E, kPsi, kReleasePti, 0xD1};
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_ul_nas_transport_sm(ue.keys, /*uplink_count=*/3, kPsi, release_request)));

    const auto command = receive_n1_sm(gnb, ue, /*downlink_count=*/3);
    ASSERT_EQ(command.size(), 5U) << "no PDU SESSION RELEASE COMMAND reached the UE";
    EXPECT_EQ(command[0], 0x2E);
    EXPECT_EQ(command[1], kPsi);
    EXPECT_EQ(command[2], kReleasePti) << "TS 24.501 6.3.3.2: the PTI of the RELEASE REQUEST";
    EXPECT_EQ(command[3], 0xD3) << "expected PDU SESSION RELEASE COMMAND";
    EXPECT_EQ(command[4], 36) << "5GSM cause #36 regular deactivation";

    const std::vector<std::uint8_t> release_complete{0x2E, kPsi, kReleasePti, 0xD4};
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_ul_nas_transport_sm(ue.keys, /*uplink_count=*/4, kPsi, release_complete)));

    long completed = -1;
    for (int i = 0; i < 50 && completed != 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        completed = scrape_metric_value(kSmfMetricsPort, "smf_pdu_session_release_completed_total");
    }
    EXPECT_EQ(completed, 1);
    EXPECT_EQ(scrape_metric_value(kSmfMetricsPort, "smf_pdu_session_release_command_total"), 1);

    // Step 11 reached the AMF: deregistering now releases no SM context (the AMF dropped it).
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_deregistration_request(ue.keys,
                                              /*uplink_count=*/5,
                                              ue.guti_value,
                                              /*switch_off=*/false)));
    ASSERT_FALSE(gnb.receive_raw().empty()) << "no DeregistrationAccept";
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total"), 0)
        << "the AMF still held the released session and asked the SMF to release it again";
}

// ADR-0749, TS 23.502 V19.9.0 4.3.2.2.1 (UE-requested PDU Session Establishment, UE in
// RM-REGISTERED) for a SECOND session, as a UE with a data and an IMS session does: TS 24.501
// V19.8.0 5.4.5.2.3 a) 1) iii) -- Request type "initial request" and no routing context for the
// PDU session ID, so the AMF selects the SMF and forwards it. Then TS 24.501 4.4.3.1: the UE's next
// message skips one uplink COUNT (a message the AMF never processed) and must still verify.
TEST(PduSessionEstablishment, ASecondSessionWhileRegisteredIsEstablished) {
    Lab lab;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    constexpr std::uint8_t kFirstPsi = 5;
    constexpr std::uint8_t kSecondPsi = 6;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, kFirstPsi, /*pti=*/1));

    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_pdu_session_establishment_request(
            ue.keys, /*uplink_count=*/3, kSecondPsi, /*pti=*/2, kDnn, kSst, kSd)));
    const auto accept = receive_n1_sm(gnb, ue, /*downlink_count=*/3);
    ASSERT_GE(accept.size(), 27U) << "no PDU Session Establishment Accept for the second session";
    EXPECT_EQ(accept[0], 0x2E);
    EXPECT_EQ(accept[1], kSecondPsi);
    EXPECT_EQ(accept[2], 2) << "the PTI of the second request";
    EXPECT_EQ(accept[3], 0xC2) << "expected a PDU Session Establishment Accept";
    EXPECT_EQ(accept[23], 10);
    EXPECT_EQ(accept[24], 45) << "an address from the internet pool";

    // Uplink COUNT 4 is never sent: the release request carries sequence number 5.
    constexpr std::uint8_t kReleasePti = 3;
    const std::vector<std::uint8_t> release_request{0x2E, kSecondPsi, kReleasePti, 0xD1};
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_ul_nas_transport_sm(
            ue.keys, /*uplink_count=*/5, kSecondPsi, release_request)));
    const auto command = receive_n1_sm(gnb, ue, /*downlink_count=*/4);
    ASSERT_EQ(command.size(), 5U)
        << "the AMF did not verify an uplink message whose COUNT is ahead of its own";
    EXPECT_EQ(command[1], kSecondPsi);
    EXPECT_EQ(command[3], 0xD3) << "expected PDU SESSION RELEASE COMMAND";
}

// ADR-0872, TS 24.501 5.4.5.2.5 item 12: an "initial request" for a session the AMF still has, as a
// phone sends when the answer was lost. The old one is released at the gNB and the SMF first.
TEST(PduSessionEstablishment, ARepeatedRequestReplacesTheSession) {
    Lab lab;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    constexpr std::uint8_t kPsi = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, kPsi, /*pti=*/1));

    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_pdu_session_establishment_request(
            ue.keys, /*uplink_count=*/3, kPsi, /*pti=*/2, kDnn, kSst, kSd)));
    const auto release = gnb.receive_raw();
    ASSERT_GT(release.size(), 2U);
    EXPECT_EQ(release[0], 0x00) << "an initiating message";
    EXPECT_EQ(release[1], 28) << "id-PDUSessionResourceRelease";
    const auto accept = receive_n1_sm(gnb, ue, /*downlink_count=*/3);
    ASSERT_GE(accept.size(), 5U);
    EXPECT_EQ(accept[1], kPsi);
    EXPECT_EQ(accept[2], 2) << "the PTI of the repeated request";
    EXPECT_EQ(accept[3], 0xC2) << "expected a PDU Session Establishment Accept";
    EXPECT_EQ(scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total"), 1);
}

// ADR-0523, trigger 1b: a PCF termination request (TS 29.512 4.2.3.3; the test plays the PCF, whose
// own code never sends one) makes the SMF send a PDU SESSION RELEASE COMMAND with PTI 0 through
// N1N2MessageTransfer; the UE's RELEASE COMPLETE completes the release.
TEST(PduSessionRelease, PcfRequestedReleaseReachesTheUeAndCompletes) {
    const std::string amf_log = std::string(::testing::TempDir()) + "pdu_release_amf.log";
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess ausf{AUSF_PATH};
    nf_test::SpawnedProcess pcf{PCF_PATH};
    nf_test::SpawnedProcess smf{SMF_PATH};
    nf_test::SpawnedProcess amf{AMF_PATH, amf_log.c_str()};
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    constexpr std::uint8_t kPsi = 6;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, kPsi, /*pti=*/1));

    // The SM context ref the AMF logged when the SMF created it.
    // The AMF logs it after its CreateSMContext call returns, which can be just after the UE
    // already has the Accept -- so wait for the line rather than read the file once.
    std::string ref;
    static const std::regex kRef(R"(smContextRef=([0-9a-zA-Z-]+))");
    for (int i = 0; i < 30 && ref.empty(); ++i) {
        std::ifstream in(amf_log);
        const std::string log((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
        std::smatch m;
        if (std::regex_search(log, m, kRef)) {
            ref = m[1].str();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    ASSERT_FALSE(ref.empty()) << "no smContextRef in the AMF log";

    auto client = make_client();
    sbi_core::http2::ClientRequest term;
    term.method = "POST";
    term.url =
        "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/" + ref + "/pcf-notify/terminate";
    term.headers.emplace("content-type", "application/json");
    term.body = nlohmann::json{{"resourceUri",
                                "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/x"},
                               {"cause", "UNSPECIFIED"}}
                    .dump();
    const auto resp = client.send(term);
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->status, 204) << resp->body;

    const auto command = receive_n1_sm(gnb, ue, /*downlink_count=*/3);
    ASSERT_EQ(command.size(), 5U) << "no PDU SESSION RELEASE COMMAND reached the UE";
    EXPECT_EQ(command[1], kPsi);
    EXPECT_EQ(command[2], 0) << "TS 24.501 6.3.3.2: no procedure transaction identity assigned";
    EXPECT_EQ(command[3], 0xD3);
    EXPECT_EQ(command[4], 36);

    const std::vector<std::uint8_t> release_complete{0x2E, kPsi, 0, 0xD4};
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kRanUeId,
        nf_test::build_ul_nas_transport_sm(ue.keys, /*uplink_count=*/3, kPsi, release_complete)));
    long completed = -1;
    for (int i = 0; i < 50 && completed != 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        completed = scrape_metric_value(kSmfMetricsPort, "smf_pdu_session_release_completed_total");
    }
    EXPECT_EQ(completed, 1);
}

// ADR-0754: TS 23.502 V19.9.0 4.2.2.2.2, the same-AMF mobility registration update, as a UE sends
// it after a radio link failure (TS 24.501 V19.8.0 5.5.1.3.2 f)): on a new RRC connection, an
// InitialUEMessage whose REGISTRATION REQUEST is identified by the 5G-GUTI, integrity protected,
// with the Uplink data status and PDU session status in a ciphered NAS message container (4.4.6).
// Step 1 is verified with the stored context, step 8 is skipped, steps 9c/21 come back as an
// INITIAL CONTEXT SETUP REQUEST carrying the Accept (new 5G-GUTI, TAI list, PDU session status,
// reactivation result) and KgNB from this message's uplink NAS COUNT, and step 22's REGISTRATION
// COMPLETE leaves the UE registered under the new 5G-GUTI -- a deregistration with it succeeds.
// The old UE context is never released, so the AMF must continue from the downlink COUNT the old
// association reached (the PDU Session Establishment Accept used 2).
void mobility_registration_update_is_accepted(
    const std::vector<std::uint8_t>& ue_security_capability, std::uint8_t expected_algorithms) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(
        register_ue(gnb, kRanUeId, ue, ue_security_capability, expected_algorithms));
    // The initial Accept now carries the TAI list (the test gNB's TAI: PLMN 999/70, TAC 1) after
    // the 19 octets up to the end of the 5G-GUTI, so trigger a) no longer fires on every RRC
    // connection.
    const std::vector<std::uint8_t> kTaiListIe{
        0x54, 0x07, 0x00, 0x99, 0xF9, 0x07, 0x00, 0x00, 0x01};
    ASSERT_GE(ue.accept_plain.size(), 19u + kTaiListIe.size());
    EXPECT_EQ(
        std::vector<std::uint8_t>(ue.accept_plain.begin() + 19, ue.accept_plain.begin() + 19 + 9),
        kTaiListIe);
    gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(ue.amf_ue_id, kRanUeId));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, kRanUeId, /*pdu_session_id=*/5, 1));

    // Radio link failure: the UE comes back on a new RRC connection (RAN-UE-NGAP-ID 2). Uplink
    // COUNT 3 (SMC 0, Registration Complete 1, PDU Session Establishment Request 2).
    constexpr std::uint32_t kNewRanUeId = 2;
    const std::vector<std::uint8_t> container_ies{0x40, 0x02, 0x20, 0x00, 0x50, 0x02, 0x20, 0x00};
    gnb.send_raw(gnb.build_initial_ue_message(
        kNewRanUeId,
        nf_test::build_registration_update_request(ue.keys,
                                                   /*uplink_count=*/3,
                                                   ue.guti_value,
                                                   /*mobility updating*/ 0b010,
                                                   container_ies)));

    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty()) << "the AMF did not answer the registration update";
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, dl));
    ASSERT_TRUE(dl.from_initial_context_setup)
        << "the Accept did not come in an InitialContextSetupRequest";
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(accept_pdu, ics));
    EXPECT_EQ(ics.ran_ue_id, kNewRanUeId);
    EXPECT_NE(ics.amf_ue_id, ue.amf_ue_id);
    const auto kgnb = aka_crypto::derive_kgnb(ue.keys.kamf, 3, aka_crypto::kAccessType3gpp);
    EXPECT_EQ(ics.security_key, std::vector<std::uint8_t>(kgnb.begin(), kgnb.end()));

    const auto plain = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/3, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value())
        << "the Accept did not verify at downlink COUNT 3 -- a reused COUNT is the ADR-0754 bug";
    ASSERT_GE(plain->size(), 3u);
    EXPECT_EQ((*plain)[2], 0x42) << "expected a RegistrationAccept";
    const auto new_guti = nf_test::extract_guti_from_registration_accept(*plain);
    ASSERT_TRUE(new_guti.has_value());
    EXPECT_NE(*new_guti, ue.guti_value) << "a mobility registration update reallocates the 5G-GUTI";
    // ADR-0755: the AMF asks the SMF to re-activate PDU session 5 (step 17), but this lab has no
    // UPF, so the SMF holds no N3 tunnel and cannot give N2 SM information: no PDU session in the
    // INITIAL CONTEXT SETUP REQUEST, and PSI 5 stays set in the PDU session reactivation result
    // (9.11.3.42: requested but not re-established). The success path, with a UPF, is
    // test_amf_ngap_handover.cpp's AServiceRequestAfterAnAnReleaseReactivatesTheUserPlane.
    EXPECT_FALSE(ics.has_pdu_session_list);
    std::vector<std::uint8_t> expected_tail = kTaiListIe;
    expected_tail.insert(expected_tail.end(), {0x50, 0x02, 0x20, 0x00, 0x26, 0x02, 0x20, 0x00});
    expected_tail.insert(expected_tail.end(), {0x5E, 0x01, 0x06}); // T3512: 6 x 10 minutes
    ASSERT_EQ(plain->size(), 19u + expected_tail.size());
    EXPECT_EQ(std::vector<std::uint8_t>(plain->begin() + 19, plain->end()), expected_tail);
    // ADR-0884, TS 23.501 5.3.3.3.2: the connection the UE lost is released.
    EXPECT_EQ(NgapTestGnb::release_command_ran_ue_id(gnb.receive_raw()), kRanUeId);

    gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(ics.amf_ue_id, kNewRanUeId));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ics.amf_ue_id, kNewRanUeId, nf_test::build_registration_complete(ue.keys, 4)));

    // Registered under the new 5G-GUTI: a deregistration on the new UE context succeeds.
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ics.amf_ue_id,
        kNewRanUeId,
        nf_test::build_deregistration_request(ue.keys, /*uplink_count=*/5, *new_guti)));
    const auto dereg_pdu = gnb.receive_raw();
    ASSERT_FALSE(dereg_pdu.empty()) << "no answer to the deregistration after the update";
    NgapTestGnb::DownlinkNas dereg_dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(dereg_pdu, dereg_dl));
    const auto dereg_plain =
        nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/4, dereg_dl.nas_pdu);
    ASSERT_TRUE(dereg_plain.has_value());
    EXPECT_EQ((*dereg_plain)[2], 0x46) << "expected a DeregistrationAccept";
}

TEST(AmfRegistrationUpdate, AMobilityRegistrationUpdateAfterARadioLinkFailureIsAccepted) {
    mobility_registration_update_is_accepted({0xE0, 0xE0}, 0x22);
}

// ADR-0864: the same whole life of a UE that supports only the SNOW 3G algorithms besides the null
// ones: SECURITY MODE COMMAND, registration, PDU session, and, from the stored security context,
// the registration update with its ciphered container and the deregistration.
TEST(AmfNasAlgorithms, AUeWithOnlyNea1AndNia1RegistersMovesAndDeregisters) {
    mobility_registration_update_is_accepted({0xC0, 0xC0}, 0x11);
}

// Ciphering and integrity are chosen independently (TS 33.501 6.7.1.1).
TEST(AmfNasAlgorithms, CipheringAndIntegrityAreSelectedIndependently) {
    mobility_registration_update_is_accepted({0x40, 0x20}, 0x12);
}

// TS 24.501 V19.8.0 5.5.1.2.8: unacceptable UE security capabilities get a REGISTRATION REJECT. The
// AMF never falls back to the null algorithms, which are not in the operator's lists.
TEST(AmfNasAlgorithms, AUeWithNoAllowedAlgorithmIsRejected) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    const std::vector<std::vector<std::uint8_t>> capabilities{
        {0x80, 0x80},  // only the null algorithms
        {0x10, 0x10},  // only ZUC, which this AMF does not have
        {0xE0, 0x80},  // ciphering fits, integrity does not
        {0x00, 0x00}}; // nothing
    std::uint32_t ran_ue_id = 1;
    for (const auto& capability : capabilities) {
        SCOPED_TRACE(ran_ue_id);
        gnb.send_raw(gnb.build_initial_ue_message(
            ran_ue_id++,
            nf_test::build_registration_request(nf_test::kTestSupi, false, capability)));
        const auto pdu = gnb.receive_raw();
        ASSERT_FALSE(pdu.empty()) << "no answer";
        NgapTestGnb::DownlinkNas dl;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, dl));
        EXPECT_EQ(dl.nas_pdu, (std::vector<std::uint8_t>{0x7e, 0x00, 0x44, 0x6F}));
    }

    RegisteredUe ue; // and the association still serves other UEs
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, ran_ue_id, ue));
}

// ADR-0754, TS 24.501 V19.8.0 5.5.1.3.5: a registration update the AMF cannot tie to a security
// context -- an unknown 5G-GUTI, or a known one whose integrity check fails -- gets an unprotected
// REGISTRATION REJECT with 5GMM cause #9, which TS 24.501 4.4.4.2 e) has the UE accept and which
// makes it register afresh with its SUCI. Before ADR-0754 it got no answer at all.
TEST(AmfRegistrationUpdate, AnUnknownGutiOrAFailedIntegrityCheckIsRejectedWithCause9) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, /*ran_ue_id=*/1, ue));

    const std::vector<std::uint8_t> kReject9{0x7e, 0x00, 0x44, 0x09};
    auto unknown_guti = ue.guti_value;
    unknown_guti.back() ^= 0xFF; // a 5G-TMSI this AMF never assigned
    gnb.send_raw(gnb.build_initial_ue_message(
        2, nf_test::build_registration_update_request(ue.keys, 2, unknown_guti, 0b010)));
    const auto reject_pdu = gnb.receive_raw();
    ASSERT_FALSE(reject_pdu.empty()) << "an unknown 5G-GUTI got no answer";
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(reject_pdu, dl));
    EXPECT_EQ(dl.nas_pdu, kReject9);

    nf_test::NasKeys wrong_keys = ue.keys;
    wrong_keys.knas_int.fill(0x5A); // the UE's own 5G-GUTI, a MAC that does not verify
    gnb.send_raw(gnb.build_initial_ue_message(
        3, nf_test::build_registration_update_request(wrong_keys, 2, ue.guti_value, 0b011)));
    const auto reject2_pdu = gnb.receive_raw();
    ASSERT_FALSE(reject2_pdu.empty()) << "a failed integrity check got no answer";
    NgapTestGnb::DownlinkNas dl2;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(reject2_pdu, dl2));
    EXPECT_EQ(dl2.nas_pdu, kReject9);
}

// ADR-0873: a UE whose SERVICE REQUEST cannot be verified (a 5G-TMSI this AMF does not know, or
// no integrity protection) gets a SERVICE REJECT with cause #9 (TS 24.501 4.4.4.3) and registers
// on the same NAS connection, in an UPLINK NAS TRANSPORT. That request used to be ignored.
TEST(AmfRegistrationUpdate, ARegistrationOnTheConnectionOfARejectedServiceRequestIsServed) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    const std::vector<std::uint8_t> guti{
        0xF2, 0x99, 0xF9, 0x07, 0x01, 0x00, 0x40, 0xFE, 0xDC, 0xBA, 0x98};
    const auto protected_request = nf_test::build_service_request({}, 7, guti, /*data*/ 1);
    ASSERT_GT(protected_request.size(), 7u);
    const std::vector<std::vector<std::uint8_t>> requests{
        protected_request, {protected_request.begin() + 7, protected_request.end()}};
    std::uint32_t ran_ue_id = 1;
    for (const auto& request : requests) {
        SCOPED_TRACE(ran_ue_id);
        gnb.send_raw(gnb.build_initial_ue_message(ran_ue_id, request));
        const auto reject_pdu = gnb.receive_raw();
        ASSERT_FALSE(reject_pdu.empty()) << "no answer to the SERVICE REQUEST";
        NgapTestGnb::DownlinkNas reject;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(reject_pdu, reject));
        EXPECT_EQ(reject.nas_pdu, (std::vector<std::uint8_t>{0x7e, 0x00, 0x4d, 0x09}));

        gnb.send_raw(gnb.build_uplink_nas_transport(
            reject.amf_ue_id, ran_ue_id, nf_test::build_registration_request(nf_test::kTestSupi)));
        const auto answer = gnb.receive_raw();
        ASSERT_FALSE(answer.empty()) << "no answer to the REGISTRATION REQUEST";
        NgapTestGnb::DownlinkNas dl;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(answer, dl));
        EXPECT_EQ(dl.amf_ue_id, reject.amf_ue_id);
        EXPECT_TRUE(nf_test::parse_authentication_request(dl.nas_pdu).has_value());
        ++ran_ue_id;
    }
}

// ADR-0873: an AMF that is killed has not saved the downlink NAS COUNTs of its open connections.
// It must go on above all it used (0 to 2 here), as the UE drops a lower one as a replay; and it
// tells the UE that the PDU session of the old AMF is gone (this AMF keeps no UE contexts).
TEST(AmfRestart, AKilledAmfGoesOnAboveTheDownlinkCountsItUsed) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    RegisteredUe ue;
    {
        NgapTestGnb gnb;
        ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
        ASSERT_TRUE(gnb.ng_setup(kGnbId));
        ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 1, ue));
        gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(ue.amf_ue_id, 1));
        ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, 1, /*pdu_session_id=*/5, 1));
        ASSERT_EQ(::kill(lab.amf.pid(), SIGKILL), 0);
        siginfo_t ended{}; // gone, before the next AMF takes its ports
        ASSERT_EQ(::waitid(P_PID, lab.amf.pid(), &ended, WEXITED | WNOWAIT), 0);
    }
    const nf_test::SpawnedProcess amf{AMF_PATH};
    std::optional<NgapTestGnb> again;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            again.emplace();
            return again->connect(kAmfNgapAddress, kAmfNgapPort);
        },
        std::chrono::seconds(10),
        std::chrono::milliseconds(100)));
    ASSERT_TRUE(again->ng_setup(kGnbId));
    const std::vector<std::uint8_t> container_ies{0x50, 0x02, 0x20, 0x00}; // PDU session 5
    again->send_raw(again->build_initial_ue_message(
        2,
        nf_test::build_registration_update_request(ue.keys,
                                                   /*uplink_count=*/3,
                                                   ue.guti_value,
                                                   /*mobility updating*/ 0b010,
                                                   container_ies)));
    const auto accept_pdu = again->receive_raw();
    ASSERT_FALSE(accept_pdu.empty());
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, dl));
    ASSERT_GT(dl.nas_pdu.size(), 7u);
    const std::uint32_t count = dl.nas_pdu[6]; // the sequence number; the overflow counter is 0
    EXPECT_GT(count, 2u);
    const auto plain = nf_test::open_secured_downlink(ue.keys, count, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ((*plain)[2], 0x42) << "expected a RegistrationAccept";
    const std::vector<std::uint8_t> no_sessions{0x50, 0x02, 0x00, 0x00};
    EXPECT_NE(std::search(plain->begin(), plain->end(), no_sessions.begin(), no_sessions.end()),
              plain->end());
}

// ADR-0827: Valkey restarts (here: it closes every client's connection) and then the gNB goes. The
// AMF saves each UE's downlink NAS COUNT as the association closes. The failed command used to end
// the whole AMF; now the AMF goes on and the COUNT is saved, so the UE's registration update is
// accepted with the next COUNT.
TEST(AmfValkeyRestart, AGnbLeavingAfterValkeyDroppedItsClientsDoesNotEndTheAmf) {
    Lab lab;
    ASSERT_GT(lab.amf.pid(), 0);
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    std::optional<NgapTestGnb> gnb(std::in_place);
    ASSERT_TRUE(gnb->connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb->ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(*gnb, 1, ue));
    gnb->send_raw(NgapTestGnb::build_initial_context_setup_response(ue.amf_ue_id, 1));
    gnb->send_raw(gnb->build_uplink_nas_transport(
        ue.amf_ue_id, 1, nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1)));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    const char* url = std::getenv("AMF_REDIS_URL");
    sw::redis::Redis valkey(url != nullptr ? url : "tcp://127.0.0.1:6379");
    // Skips this test's own connection.
    ASSERT_GT(valkey.command<long long>("CLIENT", "KILL", "TYPE", "normal"), 0);
    gnb.reset();
    std::this_thread::sleep_for(std::chrono::seconds(1));

    NgapTestGnb again;
    ASSERT_TRUE(again.connect(kAmfNgapAddress, kAmfNgapPort)) << "the AMF is gone";
    ASSERT_TRUE(again.ng_setup(kGnbId));
    again.send_raw(again.build_initial_ue_message(
        2,
        nf_test::build_registration_update_request(
            ue.keys, /*uplink_count=*/2, ue.guti_value, /*mobility updating*/ 0b010, {})));
    const auto accept_pdu = again.receive_raw();
    ASSERT_FALSE(accept_pdu.empty());
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, dl));
    const auto plain = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/2, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value()) << "not protected with the next downlink COUNT";
    ASSERT_GE(plain->size(), 3u);
    EXPECT_EQ((*plain)[2], 0x42) << "expected a RegistrationAccept";
}

// ADR-0877: the SMF does not answer for one session. Everything of the other UE goes on, and so
// does the rest of this one; what needs the session waits for it.
TEST(AmfSlowSmf, OneSessionWithoutAnAnswerHoldsUpNothingElse) {
    LabWithSlowSmf lab({5});
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    const auto uplink = [&](const std::vector<std::uint8_t>& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, kRanUeId, nas));
    };
    const auto set_up = [&](long psi) {
        gnb.send_raw(gnb.build_pdu_session_resource_setup_response(
            ue.amf_ue_id,
            kRanUeId,
            psi,
            NgapTestGnb::encode_setup_response_transfer(
                1, std::array<std::uint8_t, 4>{127, 0, 0, 9}, 9)));
    };
    uplink(nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1));
    uplink(nf_test::build_pdu_session_establishment_request(ue.keys, 2, 5, 1, kDnn, kSst, kSd));
    ASSERT_TRUE(lab.smf.saw("create 5"));

    // Its own second session, and the gNB's answers for both: only that for the first one waits.
    uplink(nf_test::build_pdu_session_establishment_request(ue.keys, 3, 6, 2, kDnn, kSst, kSd));
    ASSERT_TRUE(lab.smf.saw("created 6")) << "the second session waits for the first";
    set_up(6);
    EXPECT_TRUE(lab.smf.saw("modify ref-6")) << "its answer waits for the first session";
    set_up(5);

    // Another UE of this gNB is answered meanwhile. The test bench has one SIM, so it stops at the
    // challenge: a complete registration would be the first UE's, and end its sessions (ADR-0884).
    gnb.send_raw(gnb.build_initial_ue_message(
        /*ran_ue_id=*/2, nf_test::build_registration_request(nf_test::kTestSupi)));
    NgapTestGnb::DownlinkNas challenge;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), challenge));
    EXPECT_TRUE(nf_test::parse_authentication_request(challenge.nas_pdu).has_value());

    EXPECT_FALSE(lab.smf.saw("modify ref-5", std::chrono::milliseconds(300)))
        << "sent before the SMF has named the session";
    lab.smf.go_on();
    EXPECT_TRUE(lab.smf.saw("modify ref-5")) << "the gNB's answer for the first session is lost";
}

// ADR-0908: an SMF may need the AMF (N1N2MessageTransfer) before it can answer it.
TEST(AmfSlowSmf, AnAmfThatStopsStillAnswersTheSmfItWaitsFor) {
    LabWithSlowSmf lab({5});
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, /*ran_ue_id=*/1, ue));
    for (const auto& nas :
         {nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1),
          nf_test::build_pdu_session_establishment_request(ue.keys, 2, 5, 1, kDnn, kSst, kSd)}) {
        gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, 1, nas));
    }
    ASSERT_TRUE(lab.smf.saw("create 5"));

    ASSERT_EQ(::kill(lab.amf->pid(), SIGTERM), 0);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    auto client = make_client();
    client.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(2));
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://127.0.0.1:7778/namf-comm/v1/ue-contexts/x";
    const auto resp = client.send(req);
    EXPECT_TRUE(resp.has_value()) << resp.error();
    lab.smf.go_on();
    const auto start = std::chrono::steady_clock::now();
    lab.amf.reset(); // fails when the AMF does not end
    EXPECT_LT(std::chrono::steady_clock::now() - start,
              std::chrono::seconds(3) * static_cast<int>(nf_test::kSanitizerReadinessScale));
}

TEST(AmfSlowSmf, ADeregistrationEndsTheSessionThatIsStillStarting) {
    LabWithSlowSmf lab({5});
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    const auto uplink = [&](const std::vector<std::uint8_t>& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, kRanUeId, nas));
    };
    uplink(nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1));
    uplink(nf_test::build_pdu_session_establishment_request(ue.keys, 2, 5, 1, kDnn, kSst, kSd));
    ASSERT_TRUE(lab.smf.saw("create 5"));
    uplink(nf_test::build_deregistration_request(ue.keys, 3, ue.guti_value, /*switch_off=*/true));
    EXPECT_FALSE(lab.smf.saw("release ref-5", std::chrono::milliseconds(300)));
    lab.smf.go_on();
    EXPECT_TRUE(lab.smf.saw("release ref-5")) << "the SMF keeps a session of nobody";
}

// ADR-0884, TS 24.501 5.5.1.2.8 f).
TEST(AmfSlowSmf, ANewRegistrationEndsTheSessionThatIsStillStarting) {
    LabWithSlowSmf lab({5});
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    constexpr std::uint32_t kRanUeId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kRanUeId, ue));
    const auto uplink = [&](const std::vector<std::uint8_t>& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, kRanUeId, nas));
    };
    uplink(nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1));
    uplink(nf_test::build_pdu_session_establishment_request(ue.keys, 2, 5, 1, kDnn, kSst, kSd));
    ASSERT_TRUE(lab.smf.saw("create 5"));
    // The phone was switched off and on: it registers with its SUCI, on a new connection.
    RegisteredUe again;
    again.replaces_ran_ue_id = kRanUeId;
    std::thread smf_answers([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        lab.smf.go_on();
    });
    register_ue(gnb, /*ran_ue_id=*/2, again);
    smf_answers.join();
    EXPECT_TRUE(lab.smf.saw("release ref-5")) << "the SMF keeps a session of nobody";
}

// ADR-0895, N41: the CHF hears of a registration, its update and the deregistration (TS 32.256
// 5.2.2.2.2 and 5.2.2.2.8). Its first answer is an error: the phone registers all the same, and the
// request comes again with the same idempotency key.
namespace {

class ScriptedChf {
public:
    ScriptedChf() : server_(ioc_, "127.0.0.1", 0, tls()) {
        server_.add_route("POST",
                          "/nchf-convergedcharging/v3/chargingdata",
                          [this](const sbi_core::http2::Request& req) {
                              const std::lock_guard<std::mutex> lock(mutex_);
                              requests_.push_back(req);
                              return sbi_core::http2::Response::json(
                                  requests_.size() == 1 ? 503 : 201, "{}");
                          });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~ScriptedChf() {
        ioc_.stop();
        thread_.join();
    }
    ScriptedChf(const ScriptedChf&) = delete;
    ScriptedChf& operator=(const ScriptedChf&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    std::vector<sbi_core::http2::Request> wait_for(std::size_t count) {
        nf_test::wait_until_ready(
            [&] {
                const std::lock_guard<std::mutex> lock(mutex_);
                return requests_.size() >= count;
            },
            std::chrono::seconds(10));
        const std::lock_guard<std::mutex> lock(mutex_);
        return requests_;
    }

private:
    static sbi_core::http2::TlsConfig tls() {
        return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                .key_path = CERTS_DIR "/hello-nf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {}};
    }
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<sbi_core::http2::Request> requests_;
};

} // namespace

TEST(AmfRegistrationCharging, TheChfHearsOfRegistrationUpdateAndDeregistration) {
    ScriptedChf chf;
    std::ifstream in(std::string(CONFIG_DIR) + "/amf.json");
    auto config = nlohmann::json::parse(in);
    config["registration_charging"]["enabled"] = true;
    config["registration_charging"]["chf_base_url"] = chf.base();
    config["registration_charging"]["retry_interval_ms"] = 200;
    config["registration_charging"]["workers"] = 1; // in order
    const auto path = ::testing::TempDir() + "registration_charging_amf.json";
    std::ofstream(path) << config.dump(2);
    ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
    const Lab lab;
    ::unsetenv("AMF_CONFIG_FILE");
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000895", "CHF");

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, /*ran_ue_id=*/1, ue));
    ASSERT_EQ(chf.wait_for(2).size(), 2U) << "the refused request did not come again";

    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id, 1, nf_test::build_registration_complete(ue.keys, 1)));
    gnb.send_raw(gnb.build_initial_ue_message(
        2,
        nf_test::build_registration_update_request(
            ue.keys, /*uplink_count=*/2, ue.guti_value, /*periodic*/ 0b011)));
    const auto accept_pdu = gnb.receive_raw();
    NgapTestGnb::DownlinkNas accept;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, accept));
    const auto plain =
        nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/2, accept.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    const auto guti = nf_test::extract_guti_from_registration_accept(*plain);
    ASSERT_TRUE(guti.has_value());
    EXPECT_EQ(NgapTestGnb::release_command_ran_ue_id(gnb.receive_raw()), 1U);
    gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(accept.amf_ue_id, 2));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        accept.amf_ue_id, 2, nf_test::build_registration_complete(ue.keys, 3)));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        accept.amf_ue_id, 2, nf_test::build_deregistration_request(ue.keys, 4, *guti)));

    const auto requests = chf.wait_for(4);
    ASSERT_EQ(requests.size(), 4U);
    EXPECT_EQ(requests[0].body, requests[1].body);
    EXPECT_EQ(requests[0].headers.find("3gpp-sbi-request-info")->second,
              requests[1].headers.find("3gpp-sbi-request-info")->second);
    const std::vector<std::string> types{"INITIAL", "INITIAL", "PERIODIC", "DEREGISTRATION"};
    for (std::size_t i = 0; i < requests.size(); ++i) {
        SCOPED_TRACE(i);
        const auto authorization = requests[i].headers.find("authorization");
        ASSERT_NE(authorization, requests[i].headers.end());
        EXPECT_TRUE(authorization->second.starts_with("Bearer "));
        const auto body = nlohmann::json::parse(requests[i].body);
        EXPECT_EQ(body.at("subscriberIdentifier"), nf_test::kTestSupi);
        EXPECT_EQ(body.at("nfConsumerIdentification").at("nodeFunctionality"), "AMF");
        EXPECT_EQ(body.at("oneTimeEvent"), true);
        EXPECT_EQ(body.at("oneTimeEventType"), "PEC");
        const auto& info = body.at("registrationChargingInformation");
        EXPECT_EQ(info.at("registrationMessagetype"), types[i]);
        EXPECT_EQ(info.at("rATType"), "NR");
        EXPECT_TRUE(info.at("userLocationinfo").contains("nrLocation"));
        EXPECT_EQ(info.at("allowedNSSAI").size(), 1U);
        EXPECT_EQ(info.at("ranUeNgapId"), i < 2 ? 1 : 2);
        const auto& gnb_id = info.at("ranNodeId").at("gNbId");
        EXPECT_EQ(std::stoul(gnb_id.at("gNBValue").get<std::string>(), nullptr, 16), kGnbId);
        EXPECT_EQ(info.at("ranNodeId").at("plmnId"),
                  (nlohmann::json{{"mcc", "999"}, {"mnc", "70"}}));
    }
}

// ADR-0896, N8: the AMF registers at the UDM, and the UDM tells it when the UE is not its own any
// more.
namespace {

using nlohmann::json;

const std::string kAmfAtUdm = std::string("https://127.0.0.1:7780/nudm-uecm/v1/") +
                              nf_test::kTestSupi + "/registrations/amf-3gpp-access";

std::optional<sbi_core::http2::ClientResponse>
at_udm(const std::string& method, const std::string& url, const json& body = nullptr) {
    auto client = make_client();
    nf_test::attach_test_tokens(client);
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    auto resp = client.send(req);
    return resp.has_value() ? std::optional(*resp) : std::nullopt;
}

json amf_registration_at_udm() {
    const auto resp = at_udm("GET", kAmfAtUdm);
    return resp.has_value() && resp->status == 200 ? json::parse(resp->body) : json::object();
}

// Runs an AMF with a changed udm_registration setting and, when given, another UDM or NSACF.
struct ChangedAmf {
    explicit ChangedAmf(const json& changes) {
        std::ifstream in(std::string(CONFIG_DIR) + "/amf.json");
        auto config = json::parse(in);
        config.merge_patch(changes);
        const auto path = ::testing::TempDir() + "udm_registration_amf.json";
        std::ofstream(path) << config.dump(2);
        ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
    }
    ~ChangedAmf() { ::unsetenv("AMF_CONFIG_FILE"); }
    ChangedAmf(const ChangedAmf&) = delete;
    ChangedAmf& operator=(const ChangedAmf&) = delete;
};

// A peer that notes what comes and gives one answer.
class ScriptedPeer {
public:
    ScriptedPeer(const std::vector<std::pair<std::string, std::string>>& routes,
                 sbi_core::http2::Response answer)
        : server_(ioc_,
                  "127.0.0.1",
                  0,
                  {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                   .ca_path = CERTS_DIR "/ca/ca.crt",
                   .verify = {}}) {
        for (const auto& [method, path] : routes) {
            server_.add_route(
                method, path, [this, answer, method](const sbi_core::http2::Request& req) {
                    const std::lock_guard lock(mutex_);
                    seen_.push_back(method + " " + req.path + " " + req.body);
                    return answer;
                });
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~ScriptedPeer() {
        ioc_.stop();
        thread_.join();
    }
    ScriptedPeer(const ScriptedPeer&) = delete;
    ScriptedPeer& operator=(const ScriptedPeer&) = delete;
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    bool saw(const std::string& start, const std::string& part) {
        return nf_test::wait_until_ready(
            [&] {
                const std::lock_guard lock(mutex_);
                return std::ranges::any_of(seen_, [&](const auto& one) {
                    return one.starts_with(start) && one.find(part) != std::string::npos;
                });
            },
            std::chrono::seconds(5));
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<std::string> seen_;
};

// The UE and what it hears.
struct RegisteredPhone {
    void register_and_start_session(std::uint32_t ran_ue_id = 1) {
        ran_id = ran_ue_id;
        ASSERT_NO_FATAL_FAILURE(
            wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
        ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
        ASSERT_TRUE(gnb.ng_setup(kGnbId));
        ASSERT_NO_FATAL_FAILURE(register_ue(gnb, ran_id, ue));
        ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb, ue, ran_id, 5, 1));
    }
    // The plain NAS message of the next downlink, empty when it is not one.
    std::vector<std::uint8_t> hears(std::uint32_t downlink_count) {
        const auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        if (pdu.empty() || !NgapTestGnb::extract_downlink_nas(pdu, dl)) {
            return {};
        }
        return nf_test::open_secured_downlink(ue.keys, downlink_count, dl.nas_pdu)
            .value_or(std::vector<std::uint8_t>{});
    }
    // The next message is the release of the connection, for a deregistration.
    void expect_release(bool after_more_nas = false) {
        auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        while (after_more_nas && NgapTestGnb::extract_downlink_nas(pdu, dl)) {
            pdu = gnb.receive_raw();
        }
        ASSERT_FALSE(pdu.empty());
        long cause = -1;
        ASSERT_TRUE(NgapTestGnb::parse_ue_context_release_command_nas_cause(pdu, cause));
        EXPECT_EQ(cause, 2); // CauseNas_deregister
        gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, ran_id));
    }
    // It is not registered any more: its 5G-GUTI is refused with cause #9.
    void expect_unknown() {
        gnb.send_raw(gnb.build_initial_ue_message(
            ran_id + 100,
            nf_test::build_registration_update_request(ue.keys, 9, ue.guti_value, 0b011)));
        const auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, dl));
        EXPECT_EQ(dl.nas_pdu, (std::vector<std::uint8_t>{0x7e, 0x00, 0x44, 0x09}));
    }
    NgapTestGnb gnb;
    RegisteredUe ue;
    std::uint32_t ran_id = 1;
};

bool sessions_released(long before) {
    return nf_test::wait_until_ready(
        [&] {
            return scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total") ==
                   before + 1;
        },
        std::chrono::seconds(5));
}

const std::vector<std::uint8_t> kDeregistrationRequest{0x7e, 0x00, 0x47, 0x01};

} // namespace

TEST(AmfUdmRegistration, TheUdmKnowsTheAmfUntilThePhoneDeregisters) {
    ScriptedPeer nsacf({{"POST", "/nnsacf-nsac/v1/slices/ues"}},
                       {.status = 204, .headers = {}, .body = {}});
    ::setenv("AMF_NSACF_BASE_URL", nsacf.base().c_str(), 1);
    const Lab lab;
    ::unsetenv("AMF_NSACF_BASE_URL");
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000896", "NSACF");
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());

    const auto at = amf_registration_at_udm();
    ASSERT_TRUE(at.contains("amfInstanceId")) << "the UDM knows no AMF of the UE";
    EXPECT_EQ(at.at("guami"),
              (json{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", "000000"}}));
    EXPECT_EQ(at.at("ratType"), "NR");
    EXPECT_EQ(at.at("imsVoPs"), "HOMOGENEOUS_NON_SUPPORT");
    EXPECT_FALSE(at.contains("purgeFlag"));
    EXPECT_TRUE(at.at("deregCallbackUri")
                    .get<std::string>()
                    .starts_with("https://127.0.0.1:7778/namf-callback/v1/deregistration/imsi-"));
    EXPECT_TRUE(nsacf.saw("POST", "INCREASE"));

    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        1,
        nf_test::build_deregistration_request(phone.ue.keys, 3, phone.ue.guti_value)));
    EXPECT_EQ(phone.hears(3).at(2), 0x46);
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());
    EXPECT_TRUE(nf_test::wait_until_ready(
        [] { return amf_registration_at_udm().value("purgeFlag", false); },
        std::chrono::seconds(5)))
        << "not purged at the UDM";
    EXPECT_TRUE(nsacf.saw("POST", "DECREASE")) << "the UE still has its place in the slice";
}

// ADR-0914: the refusals are a map with the SUPI as its key (TS29536_Nnsacf_NSAC.yaml).
TEST(AmfSliceAdmission, APhoneWhoseSliceIsFullIsRejected) {
    const json full{{"acuFailureList",
                     {{nf_test::kTestSupi,
                       json::array({{{"snssai", {{"sst", 1}, {"sd", "000001"}}},
                                     {"reason", "EXCEED_MAX_UE_NUM"}}})}}}};
    ScriptedPeer nsacf(
        {{"POST", "/nnsacf-nsac/v1/slices/ues"}},
        {.status = 200, .headers = {{"content-type", "application/json"}}, .body = full.dump()});
    ::setenv("AMF_NSACF_BASE_URL", nsacf.base().c_str(), 1);
    const Lab lab;
    ::unsetenv("AMF_NSACF_BASE_URL");
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000896", "NSACF");
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_TRUE(phone.gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(phone.gnb.ng_setup(kGnbId));
    phone.ue.expects_reject = true;
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, 1, phone.ue));
    // REGISTRATION REJECT, 5GMM cause #69 "insufficient resources for specific slice".
    EXPECT_EQ(phone.ue.accept_plain, (std::vector<std::uint8_t>{0x7e, 0x00, 0x44, 0x45}));
}

// ADR-0917, N43, TS 23.502 4.16.14.2: the PCF of the session tells the PCF of the UE that there is
// a session, and that one changes the RFSP index at the AMF, which tells the gNB.
TEST(AmfAccessPolicy, TheRadioPriorityFollowsThePhonesSessions) {
    const auto path = ::testing::TempDir() + "n43_pcf.json";
    {
        std::ifstream in(std::string(CONFIG_DIR) + "/pcf.json");
        auto config = json::parse(in);
        config["access_policies"] = {
            {"default_rfsp", 3},
            {"sessions",
             json::array(
                 {{{"dnn", kDnn}, {"snssai", {{"sst", 1}, {"sd", "000001"}}}, {"rfsp", 7}}})}};
        std::ofstream(path) << config.dump(2);
    }
    ::setenv("PCF_CONFIG_FILE", path.c_str(), 1);
    const Lab lab;
    ::unsetenv("PCF_CONFIG_FILE");
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 1, ue));
    EXPECT_EQ(ue.ics.rfsp, std::nullopt) << "the PCF gave none";

    // The change and the session's own messages come in any order.
    std::uint32_t ran_id = 1;
    const auto new_rfsp = [&](int other_messages) {
        std::optional<long> rfsp;
        for (int others = 0; !rfsp.has_value() || others < other_messages;) {
            const auto pdu = gnb.receive_raw();
            if (pdu.empty()) {
                break;
            }
            if (const auto got =
                    NgapTestGnb::rfsp_of_context_modification(pdu, ue.amf_ue_id, ran_id)) {
                rfsp = got;
                gnb.send_raw(
                    NgapTestGnb::build_context_modification_response(ue.amf_ue_id, ran_id));
            } else {
                ++others;
            }
        }
        return rfsp;
    };
    const auto say = [&](const std::vector<std::uint8_t>& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, ran_id, nas));
    };
    say(nf_test::build_registration_complete(ue.keys, 1));
    say(nf_test::build_pdu_session_establishment_request(ue.keys, 2, 5, 1, kDnn, kSst, kSd));
    EXPECT_EQ(new_rfsp(/*other_messages=*/1), 7);

    // An idle phone's gNB has forgotten it; the next connection starts with it.
    gnb.send_raw(NgapTestGnb::build_ue_context_release_request(ue.amf_ue_id, ran_id, 20));
    ASSERT_FALSE(gnb.receive_raw().empty());
    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, ran_id));
    ran_id = 2;
    gnb.send_raw(gnb.build_initial_ue_message(
        ran_id, nf_test::build_service_request(ue.keys, 3, ue.guti_value, /*signalling*/ 0)));
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(gnb.receive_raw(), ics));
    EXPECT_EQ(ics.rfsp, 7);
    ue.amf_ue_id = ics.amf_ue_id;

    // The last session ends.
    say(nf_test::build_ul_nas_transport_sm(ue.keys, 4, 5, {0x2E, 5, 2, 0xD1}));
    ASSERT_FALSE(gnb.receive_raw().empty()) << "no PDU SESSION RELEASE COMMAND";
    say(nf_test::build_ul_nas_transport_sm(ue.keys, 5, 5, {0x2E, 5, 2, 0xD4}));
    EXPECT_EQ(new_rfsp(0), 3);
}

// ADR-0983, TS 23.501 5.41: the gNB says that the phone is a simple device. Whoever charges or
// decides hears it as the RAT type.
TEST(AmfReducedCapability, EveryoneHearsWhatThePhoneIs) {
    sbi_core::http2::Response done;
    done.status = 204;
    ScriptedPeer smsf({{"PUT", "/nsmsf-sms/v2/ue-contexts/{supi}"},
                       {"DELETE", "/nsmsf-sms/v2/ue-contexts/{supi}"}},
                      done);
    ScriptedPeer chf({{"POST", "/nchf-convergedcharging/v3/chargingdata"}},
                     sbi_core::http2::Response::json(201, "{}"));
    const ChangedAmf changed({{"smsf_base_url", smsf.base()},
                              {"registration_charging",
                               {{"enabled", true}, {"chf_base_url", chf.base()}, {"workers", 1}}}});
    LabWithSlowSmf lab({});
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000895", "CHF");
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000983", "SMSF");
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));

    std::uint32_t ran_id = 0;
    const std::vector<std::pair<long, std::string>> phones{
        {333, "NR_REDCAP"}, {427, "NR_EREDCAP"}, {0, "NR"}};
    for (const auto& [indication, rat] : phones) {
        SCOPED_TRACE(rat);
        gnb.reduced_capability_ie = indication;
        RegisteredUe ue;
        ue.sms_requested = true;
        if (ran_id != 0) {
            ue.replaces_ran_ue_id = ran_id;
        }
        ASSERT_NO_FATAL_FAILURE(register_ue(gnb, ++ran_id, ue));
        const auto quoted = "\"" + rat + "\"";
        EXPECT_TRUE(chf.saw("POST", "\"rATType\":" + quoted));
        EXPECT_TRUE(smsf.saw("PUT", "\"ratType\":" + quoted));
        EXPECT_EQ(amf_registration_at_udm().value("ratType", ""), rat);
        for (const auto& nas : {nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1),
                                nf_test::build_pdu_session_establishment_request(
                                    ue.keys, 2, 5, 1, kDnn, kSst, kSd)}) {
            gnb.send_raw(gnb.build_uplink_nas_transport(ue.amf_ue_id, ran_id, nas));
        }
        EXPECT_TRUE(lab.smf.saw("rat " + rat));
    }
}

// ADR-0921, N89, TS 23.502 4.15.9.4: an AF asks the NEF for the network time over the radio, in one
// tracking area. The TSCTSF asks the AMF who is there and the BSF for the PCF of the UE; that PCF
// changes the policy at the AMF, which tells the gNB. The AF hears of it.
TEST(AmfTimeDistribution, AnApplicationTurnsTheTimeOverTheRadioOnAndOff) {
    const Lab lab;
    const nf_test::SpawnedProcess bsf{BSF_PATH};
    const nf_test::SpawnedProcess tsctsf{TSCTSF_PATH};
    const nf_test::SpawnedProcess nef{NEF_PATH};
    for (const int port : {7789, 7825, 7790}) {
        nf_test::wait_tcp_listening(port);
    }
    sbi_core::http2::Response taken;
    taken.status = 204;
    ScriptedPeer af({{"POST", "/time"}}, taken);
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    EXPECT_EQ(phone.ue.ics.time_budget, std::nullopt) << "nobody asked for it";

    const json wanted{
        {"gpsis", {"msisdn-9997000921"}},
        {"asTimeDisParam", {{"asTimeDisEnabled", true}, {"timeSyncErrBdgt", 800}}},
        {"coverageArea",
         {{"trackingAreaList",
           json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}})}}},
        {"astiNotifUri", af.base() + "/time"},
        {"astiNotifId", "time-1"},
        {"suppFeat", "16"}};
    { // the number's SUPI, for the UDM. The UDR takes it for a number it has (ADR-0565).
        const auto onboarded = nf_test::provision_subscriber("imsi-999700000009921", "9997000921");
        ASSERT_TRUE(onboarded.has_value()) << onboarded.error();
        auto client = make_client();
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest req;
        req.method = "PATCH";
        req.url = "https://127.0.0.1:7781/nudr-dr/v2/subscription-data/msisdn-9997000921/"
                  "identity-data";
        req.headers.emplace("content-type", "application/json-patch+json");
        req.body = json::array({{{"op", "add"},
                                 {"path", "/supiList"},
                                 {"value", json::array({nf_test::kTestSupi})}}})
                       .dump();
        const auto resp = client.send(req);
        ASSERT_TRUE(resp.has_value()) << resp.error();
        ASSERT_LT(resp->status, 300) << resp->body;
    }
    const std::string api = "https://127.0.0.1:7790/3gpp-asti/v1/af-time/configurations";
    std::optional<sbi_core::http2::ClientResponse> made;
    // The PCF and the TSCTSF find their peers at the NRF when those have registered.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            made = at_udm("POST", api, wanted);
            return made.has_value() && made->status == 201;
        },
        std::chrono::seconds(20),
        std::chrono::milliseconds(500)))
        << (made ? made->body : "no answer");
    const auto location = made->headers.find("location")->second;

    const auto gnb_hears = [&] {
        const auto pdu = phone.gnb.receive_raw();
        const auto budget =
            NgapTestGnb::time_of_context_modification(pdu, phone.ue.amf_ue_id, phone.ran_id);
        if (budget.has_value()) {
            phone.gnb.send_raw(
                NgapTestGnb::build_context_modification_response(phone.ue.amf_ue_id, phone.ran_id));
        }
        return budget;
    };
    EXPECT_EQ(gnb_hears(), 800);
    EXPECT_TRUE(af.saw("POST /time", "ASTI_ENABLED"));
    EXPECT_TRUE(af.saw("POST /time", "msisdn-9997000921"));
    const auto state = at_udm("POST", api + "/retrieve", json{{"gpsis", {"msisdn-9997000921"}}});
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(json::parse(state->body),
              (json{{"activeUes",
                     json::array({{{"gpsi", "msisdn-9997000921"}, {"timeSyncErrBdgt", 800}}})}}));

    // An idle phone's gNB has forgotten it; the next connection starts with it.
    phone.gnb.send_raw(
        NgapTestGnb::build_ue_context_release_request(phone.ue.amf_ue_id, phone.ran_id, 20));
    ASSERT_FALSE(phone.gnb.receive_raw().empty());
    phone.gnb.send_raw(
        phone.gnb.build_ue_context_release_complete(phone.ue.amf_ue_id, phone.ran_id));
    phone.ran_id = 2;
    phone.gnb.send_raw(phone.gnb.build_initial_ue_message(
        phone.ran_id,
        nf_test::build_service_request(phone.ue.keys, 3, phone.ue.guti_value, /*signalling*/ 0)));
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(phone.gnb.receive_raw(), ics));
    EXPECT_EQ(ics.time_budget, 800);
    phone.ue.amf_ue_id = ics.amf_ue_id;

    // Another area: the phone is not there.
    auto elsewhere = wanted;
    elsewhere["coverageArea"]["trackingAreaList"][0]["tac"] = "0000FE";
    const auto changed = at_udm("PUT", location, elsewhere);
    ASSERT_TRUE(changed.has_value());
    EXPECT_EQ(changed->status, 200) << changed->body;
    EXPECT_EQ(gnb_hears(), 0);
    EXPECT_TRUE(af.saw("POST /time", "ASTI_DISABLED"));

    const auto ended = at_udm("DELETE", location);
    ASSERT_TRUE(ended.has_value());
    EXPECT_EQ(ended->status, 204);
}

TEST(AmfUdmRegistration, AWithdrawnSubscriptionDeregistersThePhone) {
    const ChangedAmf changed({{"udm_registration", {{"t3522_ms", 400}}}});
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    const auto released = scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total");

    const auto ended =
        at_udm("POST", kAmfAtUdm + "/dereg-amf", {{"deregReason", "SUBSCRIPTION_WITHDRAWN"}});
    ASSERT_TRUE(ended.has_value());
    EXPECT_EQ(ended->status, 204);
    EXPECT_EQ(phone.hears(3), kDeregistrationRequest);
    EXPECT_EQ(phone.hears(4), kDeregistrationRequest) << "T3522: not sent again";
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id, 1, nf_test::build_deregistration_accept(phone.ue.keys, 3)));
    // One more may have been on its way when the ACCEPT came.
    ASSERT_NO_FATAL_FAILURE(phone.expect_release(/*after_more_nas=*/true));
    EXPECT_TRUE(sessions_released(released)) << "the SMF keeps the session";
    ASSERT_NO_FATAL_FAILURE(phone.expect_unknown());
}

TEST(AmfUdmRegistration, ARegistrationEndedBeforeItWasCompleteIsNotCompleted) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_TRUE(phone.gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(phone.gnb.ng_setup(kGnbId));
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, 1, phone.ue));
    const auto notice = amf_registration_at_udm().at("deregCallbackUri").get<std::string>();
    at_udm("POST", kAmfAtUdm + "/dereg-amf", {{"deregReason", "SUBSCRIPTION_WITHDRAWN"}});
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto again = at_udm("POST", notice, {{"deregReason", "SUBSCRIPTION_WITHDRAWN"}});
            return again.has_value() && again->status == 404;
        },
        std::chrono::seconds(5)));
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id, 1, nf_test::build_registration_complete(phone.ue.keys, 1)));
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());
    ASSERT_NO_FATAL_FAILURE(phone.expect_unknown());
}

TEST(AmfUdmRegistration, APhoneThatDoesNotAnswerIsReleasedAfterFiveRequests) {
    const ChangedAmf changed({{"udm_registration", {{"t3522_ms", 200}}}});
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    at_udm("POST", kAmfAtUdm + "/dereg-amf", {{"deregReason", "REREGISTRATION_REQUIRED"}});
    for (std::uint32_t count = 3; count < 8; ++count) {
        EXPECT_EQ(phone.hears(count), (std::vector<std::uint8_t>{0x7e, 0x00, 0x47, 0x05}));
    }
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());
}

TEST(AmfUdmRegistration, AnotherAmfTakesThePhoneOver) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    const auto released = scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total");
    const json other{{"amfInstanceId", "00000000-0000-4000-8000-0000000000bb"},
                     {"deregCallbackUri", "https://127.0.0.1:1/none"},
                     {"guami", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", "0000bb"}}},
                     {"ratType", "NR"},
                     {"initialRegistrationInd", true}};
    const auto put = at_udm("PUT", kAmfAtUdm, other);
    ASSERT_TRUE(put.has_value());
    EXPECT_EQ(put->status, 200);
    ASSERT_NO_FATAL_FAILURE(phone.expect_release()); // without a word to the UE
    EXPECT_TRUE(sessions_released(released));
    ASSERT_NO_FATAL_FAILURE(phone.expect_unknown());
    // The registration of the other AMF is as it was.
    EXPECT_EQ(amf_registration_at_udm().at("amfInstanceId"), other.at("amfInstanceId"));
    EXPECT_FALSE(amf_registration_at_udm().contains("purgeFlag"));
}

TEST(AmfUdmRegistration, ANoticeForAnEarlierRegistrationEndsNothing) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    const auto earlier = amf_registration_at_udm().at("deregCallbackUri").get<std::string>();
    RegisteredUe again;
    again.replaces_ran_ue_id = 1;
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, /*ran_ue_id=*/2, again));
    EXPECT_NE(amf_registration_at_udm().at("deregCallbackUri"), earlier);

    const auto late = at_udm("POST", earlier, {{"deregReason", "SUBSCRIPTION_WITHDRAWN"}});
    ASSERT_TRUE(late.has_value());
    EXPECT_EQ(late->status, 404);
    EXPECT_EQ(json::parse(late->body).at("cause"), "CONTEXT_NOT_FOUND");
    phone.ue = again;
    phone.ran_id = 2;
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(phone.gnb, again, 2, 5, 1));
}

TEST(AmfUdmRegistration, TheUdmRefusesTheRegistration) {
    ScriptedPeer udm({{"PUT", "/nudm-uecm/v1/{ueId}/registrations/amf-3gpp-access"}},
                     sbi_core::http2::Response::json(403, R"({"cause":"ROAMING_NOT_ALLOWED"})"));
    const ChangedAmf changed({{"udm_base_url", udm.base()}});
    const Lab lab;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kGnbId));
    gnb.send_raw(gnb.build_initial_ue_message(
        1, nf_test::build_registration_request(nf_test::kTestSupi, false, {0xE0, 0xE0})));
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
    const auto challenge = nf_test::parse_authentication_request(dl.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        dl.amf_ue_id, 1, nf_test::build_authentication_response(*res_star)));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
    const auto keys =
        nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName, 2, 2);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        dl.amf_ue_id, 1, nf_test::build_security_mode_complete(keys, 0)));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
    const auto plain = nf_test::open_secured_downlink(keys, 1, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    ASSERT_GE(plain->size(), 4U);
    EXPECT_EQ((*plain)[2], 0x44) << "expected a REGISTRATION REJECT";
    EXPECT_EQ((*plain)[3], 13) << "roaming not allowed in this tracking area";
}

// ADR-0960: phones without a connection.

namespace {

void lose_connection(RegisteredPhone& phone) {
    phone.gnb.send_raw(
        NgapTestGnb::build_ue_context_release_request(phone.ue.amf_ue_id, phone.ran_id, 20));
    ASSERT_FALSE(phone.gnb.receive_raw().empty());
    phone.gnb.send_raw(
        phone.gnb.build_ue_context_release_complete(phone.ue.amf_ue_id, phone.ran_id));
    ++phone.ran_id;
}

bool purged_at_udm() {
    return nf_test::wait_until_ready(
        [] { return amf_registration_at_udm().value("purgeFlag", false); },
        std::chrono::seconds(5));
}

const json kShortTimers{{"reachability",
                         {{"enabled", true},
                          {"t3512_s", 2},
                          {"mobile_reachable_extra_s", 1},
                          {"implicit_deregistration_s", 1}}}};

long released_sessions() {
    return scrape_metric_value(kSmfMetricsPort, "smf_release_sm_context_total");
}

} // namespace

TEST(AmfIdlePhones, APhoneSignsOffWithItsFirstMessage) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    const auto released = released_sessions();
    ASSERT_NO_FATAL_FAILURE(lose_connection(phone));

    // One that fails the integrity check ends the connection, not the registration.
    auto wrong =
        nf_test::build_initial_deregistration_request(phone.ue.keys, 3, phone.ue.guti_value);
    wrong[2] ^= 1;
    phone.gnb.send_raw(phone.gnb.build_initial_ue_message(phone.ran_id, wrong));
    long cause = -1;
    ASSERT_TRUE(
        NgapTestGnb::parse_ue_context_release_command_nas_cause(phone.gnb.receive_raw(), cause));
    EXPECT_EQ(cause, 0); // CauseNas_normal_release
    EXPECT_EQ(released_sessions(), released);

    ++phone.ran_id;
    phone.gnb.send_raw(phone.gnb.build_initial_ue_message(
        phone.ran_id,
        nf_test::build_initial_deregistration_request(phone.ue.keys, 4, phone.ue.guti_value)));
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(phone.gnb.receive_raw(), dl));
    ASSERT_GT(dl.nas_pdu.size(), 6U);
    const auto accept = nf_test::open_secured_downlink(phone.ue.keys, dl.nas_pdu[6], dl.nas_pdu);
    ASSERT_TRUE(accept.has_value());
    EXPECT_EQ(accept->at(2), 0x46) << "expected a DEREGISTRATION ACCEPT";
    phone.ue.amf_ue_id = dl.amf_ue_id;
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());
    EXPECT_TRUE(sessions_released(released)) << "the SMF keeps the session";
    EXPECT_TRUE(purged_at_udm());
    ASSERT_NO_FATAL_FAILURE(phone.expect_unknown());
}

TEST(AmfIdlePhones, APhoneThatSignedOffComesBackWithItsOldIdentity) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        1,
        nf_test::build_deregistration_request(phone.ue.keys, 3, phone.ue.guti_value)));
    EXPECT_EQ(phone.hears(3).at(2), 0x46);
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());

    // Initial registration, ngKSI 7 (no key), 5G-GUTI, UE security capability: as a phone sent it.
    RegisteredUe again;
    again.unnamed_request = {0x7e, 0x00, 0x41, 0x79, 0x00, 0x0b};
    again.unnamed_request.insert(
        again.unnamed_request.end(), phone.ue.guti_value.begin(), phone.ue.guti_value.end());
    again.unnamed_request.insert(again.unnamed_request.end(), {0x2e, 0x02, 0xe0, 0xe0});
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, 2, again));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(phone.gnb, again, 2, 5, 1));
}

TEST(AmfIdlePhones, APhoneThatWasSwitchedOffWithoutAWordRegistersAnew) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    ASSERT_NO_FATAL_FAILURE(lose_connection(phone));
    RegisteredUe again;
    // Integrity protected (the check is not what counts), initial registration, ngKSI 0.
    again.unnamed_request = {
        0x7e, 0x01, 0x00, 0x00, 0x00, 0x00, 0x03, 0x7e, 0x00, 0x41, 0x01, 0x00, 0x0b};
    again.unnamed_request.insert(
        again.unnamed_request.end(), phone.ue.guti_value.begin(), phone.ue.guti_value.end());
    again.unnamed_request.insert(again.unnamed_request.end(), {0x2e, 0x02, 0xe0, 0xe0});
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, phone.ran_id, again));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(phone.gnb, again, phone.ran_id, 5, 1));
}

TEST(AmfIdlePhones, AnUpdateWithoutProtectionIsRefused) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    ASSERT_NO_FATAL_FAILURE(lose_connection(phone));
    std::vector<std::uint8_t> update{0x7e, 0x00, 0x41, 0x7b, 0x00, 0x0b}; // periodic
    update.insert(update.end(), phone.ue.guti_value.begin(), phone.ue.guti_value.end());
    phone.gnb.send_raw(phone.gnb.build_initial_ue_message(phone.ran_id, update));
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(phone.gnb.receive_raw(), dl));
    EXPECT_EQ(dl.nas_pdu, (std::vector<std::uint8_t>{0x7e, 0x00, 0x44, 0x09}));
}

TEST(AmfIdlePhones, APhoneThatIsSwitchedOffWithoutAConnection) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    const auto released = released_sessions();
    ASSERT_NO_FATAL_FAILURE(lose_connection(phone));
    phone.gnb.send_raw(phone.gnb.build_initial_ue_message(
        phone.ran_id,
        nf_test::build_initial_deregistration_request(
            phone.ue.keys, 3, phone.ue.guti_value, /*switch_off=*/true)));
    long cause = -1; // no DEREGISTRATION ACCEPT comes first
    ASSERT_TRUE(
        NgapTestGnb::parse_ue_context_release_command_nas_cause(phone.gnb.receive_raw(), cause));
    EXPECT_EQ(cause, 2); // CauseNas_deregister
    EXPECT_TRUE(sessions_released(released));
    EXPECT_TRUE(purged_at_udm());
}

TEST(AmfIdlePhones, APhoneSignsOffBeforeItsFirstSession) {
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_TRUE(phone.gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(phone.gnb.ng_setup(kGnbId));
    ASSERT_NO_FATAL_FAILURE(register_ue(phone.gnb, 1, phone.ue));
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id, 1, nf_test::build_registration_complete(phone.ue.keys, 1)));
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        1,
        nf_test::build_deregistration_request(phone.ue.keys, 2, phone.ue.guti_value)));
    const auto accept = phone.hears(2);
    ASSERT_GT(accept.size(), 2U);
    EXPECT_EQ(accept[2], 0x46);
    ASSERT_NO_FATAL_FAILURE(phone.expect_release());
    EXPECT_TRUE(purged_at_udm());
}

TEST(AmfIdlePhones, APhoneThatStaysSilentIsDeregistered) {
    const ChangedAmf changed(kShortTimers);
    const Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    // T3512 (IEI 5E): once 2 seconds.
    const std::vector<std::uint8_t> t3512{0x5E, 0x01, 0x61};
    EXPECT_FALSE(std::ranges::search(phone.ue.accept_plain, t3512).empty());
    const auto released = released_sessions();
    std::this_thread::sleep_for(std::chrono::seconds(6));
    EXPECT_EQ(released_sessions(), released) << "a phone with a connection is not silent";

    ASSERT_NO_FATAL_FAILURE(lose_connection(phone));
    std::this_thread::sleep_for(std::chrono::seconds(2));
    EXPECT_EQ(released_sessions(), released) << "too early";
    EXPECT_TRUE(sessions_released(released)) << "its session goes on for ever";
    EXPECT_TRUE(purged_at_udm());
    ASSERT_NO_FATAL_FAILURE(phone.expect_unknown());
}

TEST(AmfIdlePhones, ARestartedAmfDeregistersThoseThatDoNotComeBack) {
    // Tests keep no UE contexts unless they say so (spawn_guard.hpp).
    struct Kept {
        Kept() {
            ::setenv("AMF_KEEP_UE_CONTEXTS", "true", 1);
            ::setenv("AMF_STATE_NAME", ("amf-idle-" + std::to_string(::getpid())).c_str(), 1);
        }
        ~Kept() {
            ::unsetenv("AMF_KEEP_UE_CONTEXTS");
            ::unsetenv("AMF_STATE_NAME");
        }
    } const kept;
    const ChangedAmf changed(kShortTimers);
    Lab lab;
    long released = 0;
    {
        RegisteredPhone phone;
        ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
        released = released_sessions();
        // The phone may have its session a moment before the AMF has the SMF's answer.
        std::this_thread::sleep_for(std::chrono::seconds(1));
        ASSERT_EQ(::kill(lab.amf.pid(), SIGKILL), 0);
        siginfo_t ended{}; // gone, before the next AMF takes its ports
        ASSERT_EQ(::waitid(P_PID, lab.amf.pid(), &ended, WEXITED | WNOWAIT), 0);
    }
    const nf_test::SpawnedProcess amf{AMF_PATH};
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return released_sessions() == released + 1; },
                                          std::chrono::seconds(15)));
}

// ADR-0962: the SMF is away while the phone signs off. It has the session again when it is back,
// with the credit at the CHF, so the AMF releases it then.
TEST(AmfSessionRelease, ASessionWhoseSmfWasAwayIsReleasedLater) {
    const struct Kept {
        Kept() {
            const char* url = std::getenv("AMF_REDIS_URL");
            ::setenv("SMF_REDIS_URL", url != nullptr ? url : "tcp://127.0.0.1:6379", 1);
            ::setenv("SMF_STATE_NAME", ("smf-away-" + std::to_string(::getpid())).c_str(), 1);
        }
        ~Kept() {
            ::unsetenv("SMF_REDIS_URL");
            ::unsetenv("SMF_STATE_NAME");
        }
    } kept;
    Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    // The phone may have its session a moment before the AMF has the SMF's answer.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    ::kill(lab.smf.pid(), SIGKILL);
    lab.smf.wait_for_exit();

    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        phone.ran_id,
        nf_test::build_deregistration_request(phone.ue.keys, 3, phone.ue.guti_value)));
    std::this_thread::sleep_for(std::chrono::seconds(2));
    lab.smf = nf_test::SpawnedProcess(SMF_PATH);
    EXPECT_TRUE(nf_test::wait_until_ready([] { return released_sessions() == 1; },
                                          std::chrono::seconds(30)))
        << "the SMF keeps the session";
}

// The AMF is killed while the SMF does not answer the release of the phone's first session.
TEST(AmfSessionRelease, AKilledAmfStillReleasesEverySessionOfThePhone) {
    const struct Kept {
        Kept() {
            ::setenv("AMF_KEEP_UE_CONTEXTS", "true", 1);
            ::setenv("AMF_STATE_NAME", ("amf-killed-" + std::to_string(::getpid())).c_str(), 1);
        }
        ~Kept() {
            ::unsetenv("AMF_KEEP_UE_CONTEXTS");
            ::unsetenv("AMF_STATE_NAME");
        }
    } kept;
    Lab lab;
    RegisteredPhone phone;
    ASSERT_NO_FATAL_FAILURE(phone.register_and_start_session());
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        phone.ran_id,
        nf_test::build_pdu_session_establishment_request(
            phone.ue.keys, /*uplink_count=*/3, /*pdu_session_id=*/6, /*pti=*/2, kDnn, kSst, kSd)));
    ASSERT_FALSE(phone.gnb.receive_raw().empty());
    // The phone may have its session a moment before the AMF has the SMF's answer.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const auto released = released_sessions();

    ::kill(lab.smf.pid(), SIGSTOP);
    phone.gnb.send_raw(phone.gnb.build_uplink_nas_transport(
        phone.ue.amf_ue_id,
        phone.ran_id,
        nf_test::build_deregistration_request(phone.ue.keys, 4, phone.ue.guti_value)));
    std::this_thread::sleep_for(std::chrono::seconds(2));
    ::kill(lab.amf.pid(), SIGKILL);
    lab.amf.wait_for_exit();
    ::kill(lab.smf.pid(), SIGCONT);
    lab.amf = nf_test::SpawnedProcess(AMF_PATH);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return released_sessions() == released + 2; },
                                          std::chrono::seconds(30)))
        << "released: " << released_sessions() - released << " of 2";
}
