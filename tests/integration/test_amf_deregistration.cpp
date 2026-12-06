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

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <netinet/in.h>
#include <regex>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aka_crypto/kdf.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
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
}

struct RegisteredUe {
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
};

// Identical to test_amf_ngap_handover.cpp's own register_ue, plus capturing the real 5G-GUTI this
// test needs that one didn't. Duplicated rather than factored into a shared header, matching this
// suite's own per-TU convention (see that file's own remarks on why).
void register_ue(NgapTestGnb& gnb, std::uint32_t ran_ue_id, RegisteredUe& out) {
    const auto registration = nf_test::build_registration_request(nf_test::kTestSupi);
    ASSERT_FALSE(registration.empty());
    gnb.send_raw(gnb.build_initial_ue_message(ran_ue_id, registration));

    const auto challenge_pdu = gnb.receive_raw();
    ASSERT_FALSE(challenge_pdu.empty()) << "AMF sent nothing after the RegistrationRequest";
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
    out.keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id,
        ran_ue_id,
        nf_test::build_security_mode_complete(out.keys, /*uplink_count=*/0)));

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
