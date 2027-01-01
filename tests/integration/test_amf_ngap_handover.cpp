// ADR-0264: the first tests to drive AMF's NGAP handover handlers over a REAL SCTP association.
//
// Everything in the N2 handover chain (ADR-0090/0095/0096/0248/0249/0258/0261) has until now been
// verified by construction and review only. UERANSIM (ADR-0016) cannot help: its gNB implements no
// handover procedure at all. `nf_test::NgapTestGnb` is the real gNB that closes that, and these
// are the first assertions it carries.
//
// Scope, stated rather than implied. These cover the paths reachable WITHOUT a registered UE:
// NGSetup, HandoverRequired for an unknown UE, and HandoverCancel for an unknown UE. The full
// relay (HandoverRequired -> SMF -> HandoverRequest -> target gNB -> HandoverCommand) needs a real
// UE security context in AMF, which means driving NAS registration from this driver -- the next
// increment, deliberately not faked here.
//
// ADR-0265/0266 added that registration, and ADR-0267 carries it through to a real PDU session --
// the last piece of UE state the relay depends on, since AMF asks SMF for each session's real N2
// transfer and skips any session it has no smContextRef for.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <set>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../nfs/amf/src/paging.hpp"
#include "../../nfs/amf/src/slice_admission.hpp"
#include "../../nfs/amf/src/smf_selection.hpp"
#include "../../nfs/smf/src/handover.hpp"
#include "../../nfs/smf/src/nf_profile.hpp"
#include "aka_crypto/kdf.hpp"
#include "location_path.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "ngap_test_gnb.hpp"
#include "no_charging.hpp"
#include "oauth2_enforcement.hpp"
#include "scripted_upf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;

// config/amf.json's own ngap_bind_address/ngap_bind_port.
constexpr const char* kAmfNgapAddress = "127.0.0.5";
constexpr std::uint16_t kAmfNgapPort = 38412;

constexpr std::uint32_t kSourceGnbId = 0x000011;
constexpr std::uint32_t kTargetGnbId = 0x000022;

// The RAN-UE-NGAP-ID the TARGET gNB allocates for the incoming UE. Its own, not the source's --
// that is exactly what HandoverRequestAcknowledge's own RAN-UE-NGAP-ID IE means.
constexpr std::uint32_t kTargetRanUeId = 7777;

// An AMF-UE-NGAP-ID no registration ever allocated, so the cold lookup through amf_ue_id_index
// deliberately misses.
constexpr std::uint64_t kUnknownAmfUeId = 987654;
constexpr std::uint32_t kRanUeId = 4242;

struct Lab {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess amf{AMF_PATH};
};

// This lab's own configured DNN and S-NSSAI (simulators/ransim/config/ue.yaml, and the values
// tests/integration/test_smf_pdu_session.cpp already drives SMF with).
constexpr const char* kDnn = "internet";
constexpr std::uint8_t kSst = 1;
constexpr std::uint32_t kSd = 0x000001;

constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";

// Each NF's own TLS listener, from config/*.json. Probed rather than assumed -- see
// wait_for_sbi_peers.
constexpr const char* kAusfProbe =
    "https://127.0.0.1:7782/nausf-auth/v1/ue-authentications/nonexistent/eap-session";
constexpr const char* kUdmProbe = "https://127.0.0.1:7780/nudm-ueau/v1/nonexistent/nonexistent";
constexpr const char* kUdrProbe =
    "https://127.0.0.1:7781/nudr-dr/v1/subscription-data/nonexistent/nonexistent";
constexpr const char* kPcfProbe = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/none";
constexpr const char* kSmfProbe =
    "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/nonexistent/retrieve";
constexpr const char* kNsacfProbe = "https://127.0.0.1:7797/nnsacf-nsac/v1/slices/ues";

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

// Blocks until every NF this test's procedures traverse is answering on its own SBI port.
//
// This is load-bearing, not defensive boilerplate. `NgapTestGnb::connect` waits only for AMF's
// NGAP listener, which is the FIRST thing ready -- AMF's SCTP listener was up 44 ms into one CI
// run while AUSF took 440 ms to start. The gNB then sends its RegistrationRequest, AMF calls an
// AUSF that is not listening yet, logs `AUSF call failed: Could not connect to server`, and
// answers the UE nothing at all. There is no retry: the UE waits for a message that will never
// come. On a fast local machine the NFs win the race and it passes; on a loaded CI runner it does
// not. Probing here is the fix, since nothing in the NAS procedures themselves is retryable.
//
// Any completed HTTP response counts as ready -- a 404 from a real listener is exactly the proof
// wanted. Only a connection failure means "not up yet".
//
// ADR-0617: 10 s per peer on a plain build (the 200 x 50 ms it always was), scaled for sanitizer
// builds -- under ASan the UDR has needed ~10.3 s here, and this wait gave up just before it.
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
        ASSERT_TRUE(reachable) << "NF never became reachable, so a procedure that depends on it "
                                  "would stall with no reply rather than fail: "
                               << url;
    }
    ASSERT_TRUE(nf_test::wait_ue_can_register())
        << "the AMF or the UDM never registered at the NRF";
}

// The whole registration procedure, from RegistrationRequest to the RegistrationAccept AMF sends
// once it has installed a security context -- ADR-0265's authentication plus ADR-0266's security
// mode procedure, factored out because ADR-0267's PDU session test needs exactly the same prelude.
//
// Assertions live here rather than in the caller so a failure points at the step that broke. The
// substance is unchanged: RES* and the NAS keys are computed from the subscriber's real TS 35.207
// credentials and checked by AUSF/AMF against key material they reached independently, so nothing
// here passes on well-formed framing alone.
struct RegisteredUe {
    std::uint64_t amf_ue_id = 0;
    nf_test::NasKeys keys;
    // ADR-0755: the 5G-GUTI value from the RegistrationAccept, for a later SERVICE REQUEST.
    std::vector<std::uint8_t> guti_value;
    bool over_n3iwf = false; // set by the caller (ADR-0884)
    // ADR-0871: the plain REGISTRATION ACCEPT or REGISTRATION REJECT.
    std::vector<std::uint8_t> answer;
};

// `requested_nssai` is the value part of the Requested NSSAI (TS 24.501 9.11.3.37).
void register_ue(NgapTestGnb& gnb,
                 std::uint32_t ran_ue_id,
                 RegisteredUe& out,
                 const std::vector<std::uint8_t>& requested_nssai = {},
                 std::uint8_t expected_answer = 0x42) {
    const auto registration = nf_test::build_registration_request(nf_test::kTestSupi);
    ASSERT_FALSE(registration.empty());
    gnb.send_raw(gnb.build_initial_ue_message(ran_ue_id, registration));

    // AMF must fetch a real authentication vector from AUSF (which fetches from UDM/UDR) before it
    // can send this, so reaching it at all already exercises the whole SBI chain.
    const auto challenge_pdu = gnb.receive_raw();
    ASSERT_FALSE(challenge_pdu.empty()) << "AMF sent nothing after the RegistrationRequest";
    NgapTestGnb::DownlinkNas challenge_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(challenge_pdu, challenge_nas))
        << "expected a DownlinkNASTransport carrying an AuthenticationRequest";
    const auto challenge = nf_test::parse_authentication_request(challenge_nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value()) << "AMF's NAS PDU was not a decodable AuthenticationRequest";

    // Verifies AUTN's MAC against the real credentials before answering -- a wrong vector fails
    // here rather than being answered anyway.
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value()) << "AUTN did not authenticate the network";

    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id, ran_ue_id, nf_test::build_authentication_response(*res_star)));

    const auto smc_pdu = gnb.receive_raw();
    ASSERT_FALSE(smc_pdu.empty()) << "AMF sent nothing after the AuthenticationResponse -- AUSF "
                                     "rejected RES*, or the exchange stalled";
    NgapTestGnb::DownlinkNas smc_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(smc_pdu, smc_nas));
    // SecurityModeCommand is integrity-protected with a new context: 0x7E, SHT, MAC(4), SEQ(1),
    // then the inner plain message whose type byte is 0x5D (TS 24.501 §8.2.25).
    ASSERT_GE(smc_nas.nas_pdu.size(), 10u);
    ASSERT_EQ(smc_nas.nas_pdu[0], 0x7E);
    ASSERT_NE(smc_nas.nas_pdu[1], 0x00) << "SecurityModeCommand must be security-protected";
    ASSERT_EQ(smc_nas.nas_pdu[9], 0x5D)
        << "expected the inner NAS message to be a SecurityModeCommand";

    // ADR-0266: complete the security mode procedure. AMF verifies this message's MAC with keys it
    // derived independently through AUSF -- so its acceptance is proof both sides reached the same
    // KAMF, not proof this driver can round-trip its own bytes. On a wrong key AMF logs
    // "SecurityModeComplete MAC verification FAILED" and answers nothing.
    out.amf_ue_id = challenge_nas.amf_ue_id;
    out.keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    if (out.over_n3iwf) {
        out.keys.knas_int.nas_connection = out.keys.knas_enc.nas_connection = 2;
    }
    std::vector<std::uint8_t> whole_request;
    if (!requested_nssai.empty()) {
        whole_request = registration;
        whole_request.push_back(0x2F);
        whole_request.push_back(static_cast<std::uint8_t>(requested_nssai.size()));
        whole_request.insert(whole_request.end(), requested_nssai.begin(), requested_nssai.end());
    }
    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id,
        ran_ue_id,
        nf_test::build_security_mode_complete(out.keys, /*uplink_count=*/0, whole_request)));

    if (out.over_n3iwf) {
        // TS 33.501 7.2.1: the N3IWF first gets KN3IWF alone, for the IPsec SA. Only on that SA,
        // set up when it answers, does the NAS answer reach the UE.
        NgapTestGnb::InitialContextSetupRequestInfo setup;
        ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(gnb.receive_raw(), setup));
        EXPECT_TRUE(setup.nas_pdu.empty());
        const auto key = aka_crypto::derive_kgnb(out.keys.kamf, 0, 0x02);
        EXPECT_EQ(setup.security_key, std::vector<std::uint8_t>(key.begin(), key.end()));
        gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(out.amf_ue_id, ran_ue_id));
    }

    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty())
        << "AMF answered nothing after SecurityModeComplete -- it rejected the MAC, which means "
           "the UE and AMF did not derive the same KAMF";
    NgapTestGnb::DownlinkNas accept_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, accept_nas));
    ASSERT_GE(accept_nas.nas_pdu.size(), 8u);
    ASSERT_EQ(accept_nas.nas_pdu[0], 0x7E);
    // RegistrationAccept is integrity protected AND ciphered (security header type 0x02), which is
    // only reachable once AMF has installed the security context this whole exchange establishes.
    ASSERT_EQ(accept_nas.nas_pdu[1], 0x02)
        << "expected a ciphered, integrity-protected RegistrationAccept";

    // The UE deciphers and MAC-verifies it for real. This is the FIRST check in either direction
    // that AMF's own downlink protection is correct: every earlier assertion only read the
    // security header AMF wrote, which a wrong key would not have changed. downlink_count=1 --
    // SecurityModeCommand was 0.
    const auto accept_plain =
        nf_test::open_secured_downlink(out.keys, /*downlink_count=*/1, accept_nas.nas_pdu);
    ASSERT_TRUE(accept_plain.has_value())
        << "RegistrationAccept's MAC did not verify against the UE's own KNASint";
    ASSERT_GE(accept_plain->size(), 3u);
    out.answer = *accept_plain;
    ASSERT_EQ((*accept_plain)[2], expected_answer) << "not the expected answer to the registration";
    if (const auto guti = nf_test::extract_guti_from_registration_accept(*accept_plain)) {
        out.guti_value = *guti;
    }
}

// ADR-0267's own sequence, factored out so ADR-0269's relay test can reach the same UE state
// without duplicating it: RegistrationComplete, then a real PDU Session Establishment Request,
// then the Accept SMF builds and AMF delivers back on the same association. Assertions live here
// for the same reason they do in register_ue -- a failure names the step that broke.
//
// The NAS COUNTs are not free parameters: AMF's phase machine expects uplink 1 for
// RegistrationComplete and 2 for the UlNasTransport, and answers a message at the wrong count
// with silence rather than an error.
void establish_pdu_session(NgapTestGnb& gnb,
                           const RegisteredUe& ue,
                           std::uint32_t ran_ue_id,
                           std::uint8_t pdu_session_id,
                           std::uint8_t pti,
                           std::vector<std::uint8_t>* accept_pdu_out = nullptr) {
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

    // The Accept comes back on this same association, but written from AMF's SBI server thread
    // (SMF calls N1N2MessageTransfer, ADR-0038) rather than as a reply on the NGAP thread.
    const auto accept_pdu = gnb.receive_raw();
    ASSERT_FALSE(accept_pdu.empty())
        << "nothing came back after the PDU Session Establishment Request -- AMF rejected the MAC "
           "or NAS COUNT, SMF never created the SM context, or the N1N2MessageTransfer failed";
    if (accept_pdu_out != nullptr) {
        *accept_pdu_out = accept_pdu;
    }
    // With a UPF associated, the SMF supplies N2 SM information and AMF sends a
    // PDUSessionResourceSetupRequest instead (ADR-0643); extract_downlink_nas reads either.
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(accept_pdu, dl))
        << "expected a DownlinkNASTransport or PDUSessionResourceSetupRequest carrying the "
           "DlNasTransport with the Accept";

    // downlink_count=2: SecurityModeCommand was 0 and RegistrationAccept 1, which is exactly what
    // AMF registers for this UE (next_downlink_count=2). A desync here fails the MAC check.
    const auto plain = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/2, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value())
        << "the DlNasTransport's MAC did not verify against the UE's own KNASint";

    const auto n1_sm = nf_test::extract_dl_nas_payload_container(*plain);
    ASSERT_TRUE(n1_sm.has_value())
        << "deciphered downlink was not a DlNasTransport carrying an N1 SM container";

    // The payload is SMF's own 5GSM message (nfs/smf/src/nas_5gsm_codec.cpp): EPD 0x2E, the PDU
    // session ID and PTI echoed back from the request, then message type 0xC2 -- PDU Session
    // Establishment Accept (TS 24.501 §8.3.5). AMF never decoded any of this; it relayed the
    // bytes.
    ASSERT_GE(n1_sm->size(), 4u);
    EXPECT_EQ((*n1_sm)[0], 0x2E) << "not a 5GSM message";
    EXPECT_EQ((*n1_sm)[1], pdu_session_id) << "SMF answered about a different PDU session";
    EXPECT_EQ((*n1_sm)[2], pti) << "TS 24.501 requires the PTI to be echoed back";
    EXPECT_EQ((*n1_sm)[3], 0xC2)
        << "expected a PDU Session Establishment Accept; 0xC3 would be a Reject";
}

} // namespace

TEST(AmfNgapTestGnb, NgSetupOverRealSctpSucceeds) {
    Lab lab;
    ASSERT_GT(lab.nrf.pid(), 0) << "failed to fork nrf";
    ASSERT_GT(lab.amf.pid(), 0) << "failed to fork amf";

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort))
        << "never established an SCTP association with AMF's N2 listener";
    EXPECT_TRUE(gnb.ng_setup(kSourceGnbId))
        << "AMF did not answer a real NGSetupRequest with a real NGSetupResponse";
}

// The first end-to-end exercise of handle_handover_required's real decode path. AMF must recognise
// the message, fail to resolve the UE, and answer the spec-defined rejection -- not drop the
// association, and not stay silent.
TEST(AmfNgapTestGnb, HandoverRequiredForUnknownUeIsRejectedWithPreparationFailure) {
    Lab lab;
    ASSERT_GT(lab.nrf.pid(), 0);
    ASSERT_GT(lab.amf.pid(), 0);

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    const auto required =
        gnb.build_handover_required(kUnknownAmfUeId, kRanUeId, kTargetGnbId, /*pdu_session_id=*/5);
    ASSERT_FALSE(required.empty()) << "failed to PER-encode a real HandoverRequired";
    gnb.send_raw(required);

    const auto reply = gnb.receive_raw();
    ASSERT_FALSE(reply.empty()) << "AMF closed the association instead of answering";
    const auto summary = NgapTestGnb::summarize(reply);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Unsuccessful);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcHandoverPreparation)
        << "expected an unsuccessfulOutcome for id-HandoverPreparation "
           "(HandoverPreparationFailure)";
}

// ADR-0261's AMF half, over the wire for the first time. Its handler deliberately still
// acknowledges a HandoverCancel whose AMF-UE-NGAP-ID it cannot resolve -- it has nothing to tell
// SMF or a target gNB about, but the source gNB is still owed its answer. That behaviour was a
// written claim until this test.
TEST(AmfNgapTestGnb, HandoverCancelForUnknownUeIsStillAcknowledged) {
    Lab lab;
    ASSERT_GT(lab.nrf.pid(), 0);
    ASSERT_GT(lab.amf.pid(), 0);

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    const auto cancel = gnb.build_handover_cancel(kUnknownAmfUeId, kRanUeId);
    ASSERT_FALSE(cancel.empty()) << "failed to PER-encode a real HandoverCancel";
    gnb.send_raw(cancel);

    const auto reply = gnb.receive_raw();
    ASSERT_FALSE(reply.empty()) << "AMF closed the association instead of acknowledging";
    const auto summary = NgapTestGnb::summarize(reply);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Successful);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcHandoverCancel)
        << "expected a successfulOutcome for id-HandoverCancel (HandoverCancelAcknowledge)";
}

// ADR-0265/0266: a real UE, registering through authentication and the security mode procedure
// over real NGAP + NAS.
//
// This is the increment that makes the full handover relay reachable: AMF resolves a handover's UE
// through amf_ue_id_index -> ue_security_contexts, and only a real registration populates those.
//
// What makes this a real test rather than a mirror of AMF's own encoders: RES* is computed here
// from the subscriber's TS 35.207 credentials and checked by AUSF against what UDM/UDR
// independently hold, and SecurityModeComplete's MAC is checked by AMF against a KAMF it reached
// through AUSF without ever seeing the UE's CK/IK. Well-formed NAS framing does not get you past
// either -- only correct cryptography does.
TEST(AmfNgapTestGnb, RegistrationCompletesAndAmfInstallsASecurityContext) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    // Authentication traverses AMF -> AUSF -> UDM -> UDR. AMF's NGAP listener is ready long
    // before those are, and AMF does not retry a failed AUSF call -- see wait_for_sbi_peers.
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, /*ran_ue_id=*/1, ue));
    EXPECT_GT(ue.amf_ue_id, 0u) << "AMF never allocated an AMF-UE-NGAP-ID for this UE";
}

// ADR-0267: the same UE carried on to a real PDU session -- RegistrationComplete, then a PDU
// Session Establishment Request, then the Accept SMF builds and delivers back through AMF.
//
// Why this is the piece the handover relay was waiting on. AMF prepares a handover per PDU session
// by asking SMF for that session's real N2 transfer, keyed on an smContextRef it only holds if it
// really created an SM context for the UE (ADR-0249/0258). A session it has no ref for is SKIPPED,
// not filled with a fabricated tunnel -- so a UE with no PDU session can never get past
// HandoverPreparationFailure, no matter how correct the rest of the chain is.
//
// What is genuinely being checked, beyond framing. The uplink messages are MAC'd with the UE's own
// KNASint at the exact NAS COUNTs AMF's phase machine expects (RegistrationComplete=1,
// UlNasTransport=2), so a count or key that disagrees is rejected in silence rather than answered.
// The downlink Accept is deciphered and MAC-verified here against those same keys, and its content
// is a 5GSM message SMF -- a separate process, which never saw this driver's key material --
// encoded from PCF's real policy decision. AMF is opaque to that content by design; it only
// carries the bytes.
//
// This test spans the widest set of real processes in the suite: NRF, UDR, UDM, AUSF, AMF, PCF and
// SMF, over real NGAP/SCTP for N1/N2 and real TLS 1.3 + mTLS HTTP/2 for every SBI hop between
// them.
TEST(AmfNgapTestGnb, RegisteredUeEstablishesARealPduSession) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    // SMF reaches PCF for the SM policy decision that fixes the session AMBR and 5QI the Accept
    // carries, and calls back into AMF's Namf_Communication N1N2MessageTransfer to deliver it.
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    // Every NF this test's two procedures traverse: AMF -> AUSF -> UDM -> UDR for authentication,
    // AMF -> PCF for the AM policy association, AMF -> SMF -> PCF for the PDU session. None of
    // those calls is retried, so a listener that is not up yet costs the test a reply that never
    // arrives -- see wait_for_sbi_peers.
    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));

    // RegistrationComplete, then the PDU session -- see establish_pdu_session, which carries this
    // test's own assertions and is shared with ADR-0269's relay test rather than copied into it.
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kUeRanId, /*pdu_session_id=*/5, /*pti=*/1));
}

namespace {

using nlohmann::json;

std::string fetch_smf_token(sbi_core::http2::Client& client) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nsmf-pdusession&"
        "targetNfType=SMF";
    auto resp = nf_test::send_token_request(req);
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

// The same minimal CreateSmContext body tests/integration/test_smf_handover_n2sminfo.cpp builds.
// Duplicated rather than shared: each integration test in this suite is a standalone translation
// unit and the file already duplicates make_client/wait_for_* for the same reason.
sbi_core::multipart::Encoded encode_create_sm_context_body(const std::string& supi,
                                                           std::int64_t pdu_session_id) {
    sbi_core::multipart::Part part;
    part.content_type = "application/json";
    part.body =
        json{
            {"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
            {"servingNetwork", json{{"mcc", "999"}, {"mnc", "70"}}},
            {"anType", "3GPP_ACCESS"},
            {"smContextStatusUri", "https://example.com/sm-status"},
            {"supi", supi},
            {"pduSessionId", pdu_session_id},
            {"dnn", kDnn},
            {"sNssai", json{{"sst", kSst}}},
        }
            .dump();
    return sbi_core::multipart::encode({part});
}

// Blocks until SMF can actually answer HANDOVER_REQUIRED with a real transfer.
//
// Load-bearing, and the trap ADR-0267 recorded as the second of three. SMF only holds a real N3
// uplink F-TEID once it has discovered UPF through NRF and completed a PFCP Sx Association -- its
// own retry loop, on a 2 s cadence -- and it establishes the N4 session INLINE during
// CreateSmContext rather than coming back to the session later. A PDU session created before that
// association exists therefore carries no tunnel forever, HANDOVER_REQUIRED correctly answers 500
// rather than fabricating one, AMF skips the only session it has, and the relay ends in
// HandoverPreparationFailure that reads exactly like an AMF bug.
//
// This gates on the real thing rather than sleeping a guessed interval: a throwaway SUPI's own
// session is created and probed until SMF answers 200. It must run BEFORE the UE establishes its
// session, not after.
void wait_for_upf_sx_association(int max_attempts = 40) {
    auto client = make_client();
    const std::string token = fetch_smf_token(client);
    ASSERT_FALSE(token.empty()) << "failed to obtain an OAuth2 token from NRF for SMF";

    // Deliberately not kTestSupi: this probe session must not collide with the UE's own.
    const std::string supi = "imsi-999700000000042";
    std::string last_failure = "never attempted";
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        const auto encoded = encode_create_sm_context_body(supi, 100 + attempt);
        sbi_core::http2::ClientRequest create_req;
        create_req.method = "POST";
        create_req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
        create_req.headers.emplace("content-type", encoded.content_type_header);
        create_req.headers.emplace("authorization", "Bearer " + token);
        create_req.body = encoded.body;
        auto create_resp = client.send(create_req);
        ASSERT_TRUE(create_resp.has_value()) << "SMF stopped answering CreateSmContext entirely";
        ASSERT_EQ(create_resp->status, 201) << create_resp->body;
        const auto location = create_resp->headers.find("location");
        ASSERT_NE(location, create_resp->headers.end())
            << "TS 29.502 requires Location on the 201 -- AMF derives its smContextRef from it";
        const std::string ref = location->second.substr(location->second.rfind('/') + 1);

        sbi_core::http2::ClientRequest ho_req;
        ho_req.method = "POST";
        ho_req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/" + ref + "/modify";
        ho_req.headers.emplace("content-type", "application/json");
        ho_req.headers.emplace("authorization", "Bearer " + token);
        ho_req.body = json{{"n2SmInfoType", "HANDOVER_REQUIRED"}}.dump();
        auto resp = client.send(ho_req);
        ASSERT_TRUE(resp.has_value());
        if (resp->status == 200) {
            return;
        }
        last_failure = std::to_string(resp->status) + " " + resp->body;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    FAIL() << "SMF never answered HANDOVER_REQUIRED with a real transfer, so no PDU session in "
              "this lab can be handed over. Last answer: "
           << last_failure;
}

// What the target gNB's own thread did, reported back to the test body. A thread cannot carry a
// gtest fatal assertion out of itself, so it records instead and the body asserts.
struct TargetGnbOutcome {
    bool received_request = false;
    bool sent_acknowledge = false;
    NgapTestGnb::HandoverRequestInfo request;
    std::string failure;
};

} // namespace

// ADR-0269: the whole N2 handover relay, end to end, over two real SCTP associations.
//
// This is the assertion every ADR from ADR-0090 through ADR-0261 was written towards and none
// could make. The chain is: a registered UE with a real PDU session sends HandoverRequired from
// the SOURCE gNB; AMF resolves the UE, asks SMF for that session's real N2 transfer
// (n2SmInfoType=HANDOVER_REQUIRED, ADR-0258), builds a real HandoverRequest, sends it to the
// TARGET gNB over that gNB's own separate association, waits for the target's
// HandoverRequestAcknowledge, and answers the source with a real HandoverCommand.
//
// Why it needs both gNBs to be real. AMF keys the target association on the PER-encoded
// GlobalGNB-ID bytes captured from that gNB's own NGSetupRequest, and resolves the target of a
// handover by re-encoding the TargetID the source sent. A test gNB that did not really NGSetup
// under kTargetGnbId would leave AMF with nowhere to send the HandoverRequest, and the failure
// would be indistinguishable from every other failure in this chain -- all of them end in
// HandoverPreparationFailure on the source association.
//
// The three traps ADR-0267 recorded, all of which produce that same symptom, and what handles
// each here: (1) handle_handover_required BLOCKS the source association while awaiting the
// target's reply, so the target must be driven on its own thread -- it is; (2) spawning UPF is not
// enough, the Sx association must exist BEFORE the UE's session is created -- wait_for_upf_sx_-
// association gates on it; (3) AMF's stores live in a shared, long-lived Redis across runs, so
// this test establishes its own session in its own body rather than leaning on ADR-0267's test
// having run first.
TEST(AmfNgapTestGnb, FullN2HandoverRelayThroughExecutionAndSourceRelease) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    // UPF is what makes this different from ADR-0267's test: without a real PFCP session there is
    // no real N3 uplink F-TEID, and SMF answers HANDOVER_REQUIRED with 500 rather than a
    // fabricated tunnel -- correctly, which is exactly why the relay could not be reached before.
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    NgapTestGnb source;
    ASSERT_TRUE(source.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(source.ng_setup(kSourceGnbId));

    // A second, genuinely separate association -- AMF holds one thread per accepted association
    // (ADR-0096), and this is the first test to make it hold two at once.
    NgapTestGnb target;
    ASSERT_TRUE(target.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(target.ng_setup(kTargetGnbId))
        << "the target gNB never completed NGSetup, so AMF has no association to relay to";

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(source, kUeRanId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(source, ue, kUeRanId, kPduSessionId, /*pti=*/1));

    // Started before HandoverRequired is sent, because AMF sends the HandoverRequest and blocks
    // for the answer within that one call. Its receive is bounded by the driver's own socket
    // timeout, so a HandoverRequest that never arrives fails this test with a message rather than
    // hanging until ctest kills the binary.
    TargetGnbOutcome target_outcome;
    std::thread target_thread([&] {
        const auto request = target.receive_raw();
        if (request.empty()) {
            target_outcome.failure = "no HandoverRequest ever arrived on the target association";
            return;
        }
        if (!NgapTestGnb::parse_handover_request(request, target_outcome.request)) {
            target_outcome.failure = "the PDU AMF sent the target was not a decodable "
                                     "HandoverRequest carrying an AMF-UE-NGAP-ID";
            return;
        }
        target_outcome.received_request = true;
        const auto ack =
            target.build_handover_request_acknowledge(target_outcome.request.amf_ue_id,
                                                      kTargetRanUeId,
                                                      target_outcome.request.pdu_session_ids);
        if (ack.empty()) {
            target_outcome.failure = "could not build a HandoverRequestAcknowledge -- AMF prepared "
                                     "no PDU session, so there was nothing to admit";
            return;
        }
        target.send_raw(ack);
        target_outcome.sent_acknowledge = true;
    });

    const auto required =
        source.build_handover_required(ue.amf_ue_id, kUeRanId, kTargetGnbId, kPduSessionId);
    ASSERT_FALSE(required.empty());
    source.send_raw(required);

    const auto reply = source.receive_raw();
    target_thread.join();

    // The target's own report first: it names which step broke, where the source's reply can only
    // say "not a HandoverCommand".
    ASSERT_TRUE(target_outcome.failure.empty()) << target_outcome.failure;
    ASSERT_TRUE(target_outcome.received_request);
    EXPECT_EQ(target_outcome.request.amf_ue_id, ue.amf_ue_id)
        << "AMF addressed the HandoverRequest to a different UE than the one that registered";
    ASSERT_EQ(target_outcome.request.pdu_session_ids.size(), 1u)
        << "AMF prepared a different number of PDU sessions than the one this UE has -- a session "
           "SMF could not answer for is SKIPPED, never fabricated (ADR-0258)";
    EXPECT_EQ(target_outcome.request.pdu_session_ids[0], kPduSessionId);
    EXPECT_TRUE(target_outcome.sent_acknowledge);

    ASSERT_FALSE(reply.empty()) << "AMF answered the source gNB nothing at all";
    const auto summary = NgapTestGnb::summarize(reply);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Successful)
        << "an unsuccessfulOutcome here is HandoverPreparationFailure -- AMF could not complete "
           "the relay; its own log names which step";
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcHandoverPreparation)
        << "expected a successfulOutcome for id-HandoverPreparation (HandoverCommand)";

    // ADR-0270: the HandoverCommand must name the sessions whose downlink SMF really switched.
    //
    // This is what stops the relay from passing while the user plane is left behind. AMF fills
    // PDUSessionResourceHandoverList only for sessions SMF answered HANDOVER_REQ_ACK for -- which
    // it can only do after a real PFCP Session Modification repointing UPF's downlink FAR at the
    // target's tunnel. An empty list here means the NGAP relay completed while UPF still sends
    // downlink to the SOURCE gNB, which is exactly the state ADR-0269 found and disclosed and
    // ADR-0270 fixed. Without this assertion that regression passes silently.
    std::vector<std::uint8_t> switched;
    ASSERT_TRUE(NgapTestGnb::parse_handover_command(reply, switched));
    ASSERT_EQ(switched.size(), 1u)
        << "the HandoverCommand carried no PDUSessionResourceHandoverList -- AMF answered the "
           "source gNB without telling SMF where the target wants downlink, so UPF is still "
           "pointed at the source";
    EXPECT_EQ(switched[0], kPduSessionId);

    // --- ADR-0271: the execution phase (TS 23.502 §4.9.1.3.3) ---
    //
    // The UE arrives at the target, which says so with HandoverNotify. AMF then owes two things:
    // tell SMF the handover completed (hoState=COMPLETED, per PDU session) and release what the
    // SOURCE gNB is still holding. It does them in that order, so the release arriving here is
    // also evidence the SMF loop ran ahead of it -- SMF's own log
    // ("handover COMPLETED for smContextRef ... recorded") is what confirms SMF answered, and this
    // test deliberately does not assert on SMF's internal state, which it has no read path to.
    target.send_raw(target.build_handover_notify(ue.amf_ue_id, kTargetRanUeId));

    const auto release = source.receive_raw();
    ASSERT_FALSE(release.empty())
        << "the source gNB was never released after the UE arrived at the target -- it would hold "
           "that UE's resources forever";
    const auto release_summary = NgapTestGnb::summarize(release);
    EXPECT_EQ(release_summary.outcome, NgapTestGnb::Outcome::Initiating);
    EXPECT_EQ(release_summary.procedure_code, NgapTestGnb::kProcUeContextRelease)
        << "expected an AMF-initiated UEContextReleaseCommand to the source gNB";
}

// ADR-0272: the reject branch. The target gNB refuses the handover, and AMF must relay that
// refusal to the source gNB as a HandoverPreparationFailure carrying the TARGET's own cause.
//
// Why this needed its own test rather than being assumed from the accept path: that relay is a
// distinct branch of handle_handover_required with its own decode (HandoverFailure's Cause IE is
// pulled out and copied into the HandoverPreparationFailure), and every OTHER failure in the whole
// chain also ends in HandoverPreparationFailure -- an unregistered target, a decode failure, a
// timeout, no preparable session. So "the source got a HandoverPreparationFailure" proves almost
// nothing on its own. Asserting the CAUSE is what separates "AMF relayed the target's refusal"
// from "AMF gave up for one of six other reasons and happened to look the same".
//
// The setup is the accept path's, unchanged, right up to the target's answer -- the same real UE,
// real PDU session and real UPF Sx association -- because AMF only ever contacts the target if it
// really prepared at least one session.
TEST(AmfNgapTestGnb, TargetGnbRefusalIsRelayedToTheSourceWithItsOwnCause) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    NgapTestGnb source;
    ASSERT_TRUE(source.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(source.ng_setup(kSourceGnbId));

    NgapTestGnb target;
    ASSERT_TRUE(target.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(target.ng_setup(kTargetGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(source, kUeRanId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(source, ue, kUeRanId, kPduSessionId, /*pti=*/1));

    // Same threading rule as the accept path: AMF blocks the source association while it waits
    // for this answer, so the refusal has to be sent from the target's own thread.
    TargetGnbOutcome target_outcome;
    std::thread target_thread([&] {
        const auto request = target.receive_raw();
        if (request.empty()) {
            target_outcome.failure = "no HandoverRequest ever arrived on the target association";
            return;
        }
        if (!NgapTestGnb::parse_handover_request(request, target_outcome.request)) {
            target_outcome.failure = "the PDU AMF sent the target was not a decodable "
                                     "HandoverRequest";
            return;
        }
        target_outcome.received_request = true;
        target.send_raw(target.build_handover_failure(target_outcome.request.amf_ue_id));
        target_outcome.sent_acknowledge = true; // a refusal, but the same "answered" flag
    });

    const auto required =
        source.build_handover_required(ue.amf_ue_id, kUeRanId, kTargetGnbId, kPduSessionId);
    ASSERT_FALSE(required.empty());
    source.send_raw(required);

    const auto reply = source.receive_raw();
    target_thread.join();

    ASSERT_TRUE(target_outcome.failure.empty()) << target_outcome.failure;
    ASSERT_TRUE(target_outcome.received_request)
        << "AMF never asked the target at all, so nothing here tests the refusal path";

    ASSERT_FALSE(reply.empty()) << "AMF answered the source gNB nothing at all";
    const auto summary = NgapTestGnb::summarize(reply);
    EXPECT_EQ(summary.outcome, NgapTestGnb::Outcome::Unsuccessful);
    EXPECT_EQ(summary.procedure_code, NgapTestGnb::kProcHandoverPreparation)
        << "expected an unsuccessfulOutcome for id-HandoverPreparation "
           "(HandoverPreparationFailure)";

    // The assertion that actually distinguishes this branch from the other five ways the same
    // message gets sent.
    long relayed_cause = -1;
    ASSERT_TRUE(NgapTestGnb::parse_handover_preparation_failure_cause(reply, relayed_cause))
        << "the HandoverPreparationFailure carried no radioNetwork Cause to relay";
    EXPECT_EQ(relayed_cause, NgapTestGnb::kCauseRadioNoResourcesInTargetCell)
        << "AMF substituted its own cause instead of relaying the target gNB's -- the source gNB "
           "is told the wrong reason its handover failed";
}

// ADR-0277: the wiring. A real UE registering through AMF, and a real PDU session through SMF,
// must reach NSACF -- proved by receiving NSACF's own event report rather than by reading a log.
//
// Why the report is the evidence: Nnsacf_NSAC has no operation that returns the CURRENT count
// (QuotaUpdate returns the configured maxima), so a test cannot ask NSACF "how many UEs do you
// hold". What it can do is subscribe to NUM_OF_REGD_UES with a threshold of 1 and let NSACF say
// so itself. The count in that report came from AMF's own call, made during a registration this
// test drove over real NGAP/NAS -- four processes and two protocols away from the assertion.
TEST(AmfNgapTestGnb, RegistrationAndPduSessionReachNsacf) {
    boost::asio::io_context receiver_ioc;
    sbi_core::http2::TlsConfig receiver_tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Server receiver(receiver_ioc, "127.0.0.1", 19997, receiver_tls);

    std::mutex reports_mutex;
    std::vector<json> reports;
    receiver.add_route(
        "POST", "/sac-report", [&reports_mutex, &reports](const sbi_core::http2::Request& req) {
            std::lock_guard<std::mutex> lock(reports_mutex);
            reports.push_back(json::parse(req.body));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    receiver.start();
    std::thread receiver_thread([&receiver_ioc] { receiver_ioc.run(); });
    // ADR-0617: an ASSERT_* below that returns early (e.g. wait_for_sbi_peers) must not destroy a
    // still-joinable std::thread -- that is std::terminate, which ctest reported as "Subprocess
    // aborted" (CI runs 44976336166 and PR #56) instead of the assertion that actually failed.
    struct StopReceiver {
        boost::asio::io_context& ioc;
        std::thread& thread;
        ~StopReceiver() {
            ioc.stop();
            if (thread.joinable()) {
                thread.join();
            }
        }
    } stop_receiver{receiver_ioc, receiver_thread};

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess nsacf(NSACF_PATH);
    ASSERT_GT(nsacf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe, kNsacfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    // Subscribe before the UE registers, threshold 1, on the lab's own S-NSSAI (sst=1, sd=000001)
    // -- the slice AMF reports and the one config/nsacf.json configures.
    {
        auto client = make_client();
        nf_test::attach_test_tokens(client); // ADR-0499: the NSACF enforces tokens
        sbi_core::http2::ClientRequest sub_req;
        sub_req.method = "POST";
        sub_req.url = "https://127.0.0.1:7797/nnsacf-slice-ee/v1/subscriptions";
        sub_req.headers.emplace("content-type", "application/json");
        sub_req.body =
            json{
                {"event",
                 json{{"eventType", "NUM_OF_REGD_UES"},
                      {"eventTrigger", "THRESHOLD"},
                      {"eventFilter", json::array({json{{"sst", 1}, {"sd", "000001"}}})},
                      {"notifThreshold", json{{"numericValNumUes", 1}}}}},
                {"eventNotifyUri", "https://127.0.0.1:19997/sac-report"},
                {"nfId", "00000000-0000-4000-8000-0000000000bb"},
            }
                .dump();
        auto sub_resp = client.send(sub_req);
        ASSERT_TRUE(sub_resp.has_value());
        ASSERT_EQ(sub_resp->status, 201) << sub_resp->body;
    }

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));
    ASSERT_NO_FATAL_FAILURE(establish_pdu_session(gnb,
                                                  ue,
                                                  kUeRanId,
                                                  /*pdu_session_id=*/5,
                                                  /*pti=*/1));

    for (int attempt = 0; attempt < 60; ++attempt) {
        {
            std::lock_guard<std::mutex> lock(reports_mutex);
            if (!reports.empty()) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    receiver_ioc.stop();
    if (receiver_thread.joinable()) {
        receiver_thread.join();
    }

    std::lock_guard<std::mutex> lock(reports_mutex);
    ASSERT_FALSE(reports.empty())
        << "NSACF never reported a registered UE -- AMF's Nnsacf_NSAC call during Registration "
           "(TS 23.502 §4.2.2.2.2) did not reach it";
    const auto& report = reports.front().at("report");
    EXPECT_EQ(report.at("eventType").get<std::string>(), "NUM_OF_REGD_UES");
    EXPECT_EQ(report.at("eventFilter").at("sst").get<int>(), 1);
    EXPECT_GE(report.at("sliceStautsInfo").at("reachedNumUes").at("numericValNumUes").get<int>(), 1)
        << "the report must count the UE this test registered";
}

// ADR-0651: Namf_EventExposure_Notify (TS 23.502 5.2.2.3.4, TS 29.518 5.3.2.4.1). A consumer that
// subscribed to REGISTRATION_STATE_REPORT and LOCATION_REPORT for this SUPI is notified when the
// UE registers over NGAP, at the eventNotifyUri it gave, with an AmfEventNotification carrying its
// notifyCorrelationId, rmState REGISTERED and the NR location from the UplinkNASTransport. Until
// ADR-0651 the AMF stored such subscriptions and never notified them. This is the AMF input of
// TS 23.288 Table 6.7.2.2-1 (UE mobility analytics).
TEST(AmfNgapTestGnb, RegistrationIsNotifiedToNamfEventExposureSubscribers) {
    boost::asio::io_context receiver_ioc;
    sbi_core::http2::TlsConfig receiver_tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Server receiver(receiver_ioc, "127.0.0.1", 19996, receiver_tls);

    std::mutex notifications_mutex;
    std::vector<json> notifications;
    receiver.add_route("POST",
                       "/amf-ee",
                       [&notifications_mutex, &notifications](const sbi_core::http2::Request& req) {
                           std::lock_guard<std::mutex> lock(notifications_mutex);
                           notifications.push_back(json::parse(req.body));
                           sbi_core::http2::Response resp;
                           resp.status = 204;
                           return resp;
                       });
    receiver.start();
    std::thread receiver_thread([&receiver_ioc] { receiver_ioc.run(); });
    // ADR-0617: see RegistrationAndPduSessionReachNsacf.
    struct StopReceiver {
        boost::asio::io_context& ioc;
        std::thread& thread;
        ~StopReceiver() {
            ioc.stop();
            if (thread.joinable()) {
                thread.join();
            }
        }
    } stop_receiver{receiver_ioc, receiver_thread};

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe}));

    // Subscribe before the UE registers. Retried until the AMF's SBI server answers (it starts
    // after the NGAP listener; ADR-0617 deadline style, 30 s).
    {
        auto client = make_client();
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest sub_req;
        sub_req.method = "POST";
        sub_req.url = "https://127.0.0.1:7778/namf-evts/v1/subscriptions";
        sub_req.headers.emplace("content-type", "application/json");
        sub_req.body =
            json{{"subscription",
                  json{{"eventList",
                        json::array({json{{"type", "REGISTRATION_STATE_REPORT"}},
                                     json{{"type", "LOCATION_REPORT"}}})},
                       {"eventNotifyUri", "https://127.0.0.1:19996/amf-ee"},
                       {"notifyCorrelationId", "nwdaf-ue-mobility-1"},
                       {"nfId", "00000000-0000-4000-8000-0000000000bb"},
                       {"supi", nf_test::kTestSupi},
                       {"options", json{{"trigger", "CONTINUOUS"}, {"maxReports", 10}}}}}}
                .dump();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        long status = 0;
        std::string body;
        while (std::chrono::steady_clock::now() < deadline) {
            auto sub_resp = client.send(sub_req);
            if (sub_resp.has_value()) {
                status = sub_resp->status;
                body = sub_resp->body;
                if (status == 201) {
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        ASSERT_EQ(status, 201) << body;

        // ADR-0945: how many requests each UE sends, told every two seconds.
        auto signalling = json::parse(sub_req.body);
        auto& wanted = signalling["subscription"];
        wanted["eventList"] =
            json::array({json{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"}}});
        wanted["notifyCorrelationId"] = "signalling";
        sub_req.body = signalling.dump();
        const auto refused = client.send(sub_req);
        ASSERT_TRUE(refused.has_value());
        EXPECT_EQ(refused->status, 400) << "without a period: " << refused->body;
        wanted["options"] = {{"trigger", "PERIODIC"}, {"repPeriod", 2}};
        sub_req.body = signalling.dump();
        const auto accepted = client.send(sub_req);
        ASSERT_TRUE(accepted.has_value());
        ASSERT_EQ(accepted->status, 201) << accepted->body;
        std::this_thread::sleep_for(std::chrono::milliseconds(1500)); // the AMF looks once a second
    }

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));

    const auto of_registration = [](const json& n) {
        return n.at("notifyCorrelationId") == "nwdaf-ue-mobility-1";
    };
    const auto counts_registration = [](const json& n) {
        const auto& info =
            n.at("reportList").at(0).value("signallingMeasurementUeRelatedInfo", json::object());
        for (const auto& one : info.value("ueRelatedInfoList", json::array())) {
            for (const auto& count : one.at("ueSignallingInfoList")) {
                if (one.at("supi") == nf_test::kTestSupi &&
                    count.at("ueSignallingType") == "INITIAL_REGISTRATION") {
                    return count.at("numOfReq") == 1 && count.at("numOfReqReject") == 0;
                }
            }
        }
        return false;
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<std::mutex> lock(notifications_mutex);
            if (std::ranges::any_of(notifications, of_registration) &&
                std::ranges::any_of(notifications, counts_registration)) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::lock_guard<std::mutex> lock(notifications_mutex);
    ASSERT_FALSE(notifications.empty())
        << "the AMF never sent Namf_EventExposure_Notify for the registration";
    EXPECT_TRUE(std::ranges::any_of(notifications, counts_registration))
        << "one registration counted: " << json(notifications).dump();
    const auto found = std::ranges::find_if(notifications, of_registration);
    ASSERT_NE(found, notifications.end());
    const auto& n = *found;
    EXPECT_TRUE(n.contains("amfId"));
    const auto& reports = n.at("reportList");
    bool saw_rm = false;
    bool saw_location = false;
    for (const auto& r : reports) {
        EXPECT_EQ(r.at("supi").get<std::string>(), nf_test::kTestSupi);
        EXPECT_TRUE(r.at("state").at("active").get<bool>());
        EXPECT_TRUE(r.contains("timeStamp"));
        if (r.at("type") == "REGISTRATION_STATE_REPORT") {
            saw_rm = true;
            EXPECT_EQ(r.at("rmInfoList").at(0).at("rmState").get<std::string>(), "REGISTERED");
        } else if (r.at("type") == "LOCATION_REPORT") {
            saw_location = true;
            const auto& nr = r.at("location").at("nrLocation");
            EXPECT_TRUE(nr.at("tai").contains("tac"));
            EXPECT_EQ(nr.at("ncgi").at("nrCellId").get<std::string>().size(), 9U);
        }
    }
    EXPECT_TRUE(saw_rm) << n.dump();
    EXPECT_TRUE(saw_location) << "the test gNB's UplinkNASTransport carries an NR "
                                 "UserLocationInformation; "
                              << n.dump();
}

// ADR-0899, TS 29.522 4.4.2, N51: an AF asks the NEF how many UEs are in an area, before and after
// one registers. The second AMF of the NEF does not exist: the sum is of those that answer.
TEST(AmfNgapTestGnb, AnAfLearnsHowManyUesAreInAnArea) {
    std::ifstream in(NEF_CONFIG_TEMPLATE);
    auto nef_config = json::parse(in);
    nef_config["amf_base_urls"] = {"https://127.0.0.1:7778", "https://127.0.0.1:1"};
    const auto nef_config_file =
        (std::filesystem::temp_directory_path() / ("nef-area-" + std::to_string(::getpid())))
            .string();
    std::ofstream(nef_config_file) << nef_config.dump();

    std::mutex mutex;
    std::vector<json> notifications;
    boost::asio::io_context ioc;
    sbi_core::http2::Server af(ioc,
                               "127.0.0.1",
                               0,
                               {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                .key_path = CERTS_DIR "/hello-nf/key.pem",
                                .ca_path = CERTS_DIR "/ca/ca.crt",
                                .verify = {}});
    af.add_route("POST", "/notify", [&](const sbi_core::http2::Request& req) {
        const std::lock_guard lock(mutex);
        notifications.push_back(json::parse(req.body));
        sbi_core::http2::Response resp;
        resp.status = 204;
        return resp;
    });
    af.start();
    struct Runner {
        boost::asio::io_context& ioc;
        std::thread thread{[this] { ioc.run(); }};
        ~Runner() {
            ioc.stop();
            thread.join();
        }
    } runner{ioc};

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ::setenv("NEF_CONFIG_FILE", nef_config_file.c_str(), 1);
    nf_test::SpawnedProcess nef(NEF_PATH);
    ::unsetenv("NEF_CONFIG_FILE");
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe}));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7778));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7790));

    auto client = make_client();
    nf_test::attach_test_tokens(client);
    const std::string collection =
        "https://127.0.0.1:7790/3gpp-monitoring-event/v1/af-0899/subscriptions";
    const auto post = [&](const std::string& tac, const json& more) {
        json body{
            {"notificationDestination",
             "https://127.0.0.1:" + std::to_string(af.local_port()) + "/notify"},
            {"monitoringType", "NUMBER_OF_UES_IN_AN_AREA"},
            {"locationType", "LAST_KNOWN_LOCATION"},
            {"locationArea5G",
             {{"nwAreaInfo",
               {{"tais",
                 json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}}})}}}}}};
        body.update(more);
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = collection;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp.has_value() ? std::pair(static_cast<int>(resp->status),
                                            json::parse(resp->body, nullptr, false))
                                : std::pair(0, json{});
    };
    const auto ues_in = [&](const std::string& tac) {
        const auto [status, body] = post(tac, {{"maximumNumberOfReports", 1}});
        return status == 200 ? body.at("uePerLocationReport").at("ueCount").get<int>() : -status;
    };
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return ues_in("000001") == 0; }, std::chrono::seconds(20)));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 1, ue));
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return ues_in("000001") == 1; }, std::chrono::seconds(5)));
    EXPECT_EQ(ues_in("000002"), 0);

    // Periodic: two reports, then the subscription is gone.
    const auto [status, created] =
        post("000001", {{"repPeriod", 1}, {"maximumNumberOfReports", 2}, {"immediateRep", true}});
    ASSERT_EQ(status, 201) << created;
    EXPECT_EQ(created.at("monitoringEventReport").at("uePerLocationReport").at("ueCount"), 1);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            sbi_core::http2::ClientRequest req;
            req.method = "GET";
            req.url = collection;
            const auto resp = client.send(req);
            return resp.has_value() && resp->body == "[]";
        },
        std::chrono::seconds(10)));
    const std::lock_guard lock(mutex);
    ASSERT_EQ(notifications.size(), 2U);
    EXPECT_EQ(notifications.at(1)
                  .at("monitoringEventReports")
                  .at(0)
                  .at("uePerLocationReport")
                  .at("ueCount"),
              1);
}

// ADR-0278: NSAC is now ENFORCED, not just reported. A UE whose slice NSACF refuses is sent a real
// RegistrationReject instead of a RegistrationAccept, and is never counted as registered.
//
// The slice is emptied of capacity with NSACF's own LocalNumberUpdate (maxUesNumber: 0) rather
// than by registering 100 UEs -- that operation exists precisely so an operator can change the
// maximum at runtime, so using it here exercises a real path instead of brute force.
//
// The assertion is on the DECIPHERED downlink: message type 0x44 (RegistrationReject, TS 24.501
// §8.2.8) carrying 5GMM cause 0x45 (insufficient resources for slice), where a passing UE would
// have received 0x42. The UE verifies it with its own KNASint, so this also proves AMF protected
// the reject with the security context it had just established rather than sending it in the
// clear.
TEST(AmfNgapTestGnb, UeIsRejectedWhenNsacfRefusesItsSlice) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess nsacf(NSACF_PATH);
    ASSERT_GT(nsacf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kNsacfProbe}));

    // Take the lab slice's UE capacity to zero, through the real operation for it.
    {
        auto client = make_client();
        nf_test::attach_test_tokens(client); // ADR-0499: the NSACF enforces tokens
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7797/nnsacf-nsac/v1/slices/local-configs/update";
        req.headers.emplace("content-type", "application/json");
        req.body =
            json{{"snssai", json{{"sst", kSst}, {"sd", "000001"}}}, {"maxUesNumber", 0}}.dump();
        auto resp = client.send(req);
        ASSERT_TRUE(resp.has_value());
        ASSERT_EQ(resp->status, 204) << resp->body;
    }

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    // The registration exchange, up to SecurityModeComplete -- identical to register_ue's, which
    // cannot be reused here because it asserts on the RegistrationAccept this UE must not get.
    constexpr std::uint32_t kUeRanId = 1;
    const auto registration = nf_test::build_registration_request(nf_test::kTestSupi);
    ASSERT_FALSE(registration.empty());
    gnb.send_raw(gnb.build_initial_ue_message(kUeRanId, registration));

    const auto challenge_pdu = gnb.receive_raw();
    ASSERT_FALSE(challenge_pdu.empty());
    NgapTestGnb::DownlinkNas challenge_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(challenge_pdu, challenge_nas));
    const auto challenge = nf_test::parse_authentication_request(challenge_nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id, kUeRanId, nf_test::build_authentication_response(*res_star)));

    const auto smc_pdu = gnb.receive_raw();
    ASSERT_FALSE(smc_pdu.empty());
    NgapTestGnb::DownlinkNas smc_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(smc_pdu, smc_nas));
    const auto keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        challenge_nas.amf_ue_id,
        kUeRanId,
        nf_test::build_security_mode_complete(keys, /*uplink_count=*/0)));

    // Where a passing UE gets RegistrationAccept, this one must get RegistrationReject.
    const auto reject_pdu = gnb.receive_raw();
    ASSERT_FALSE(reject_pdu.empty())
        << "AMF answered nothing after SecurityModeComplete -- a refused UE must still be told, "
           "not left waiting";
    NgapTestGnb::DownlinkNas reject_nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(reject_pdu, reject_nas));
    ASSERT_GE(reject_nas.nas_pdu.size(), 8u);
    EXPECT_EQ(reject_nas.nas_pdu[1], 0x02)
        << "the reject must be integrity protected AND ciphered with the context just established";

    const auto plain =
        nf_test::open_secured_downlink(keys, /*downlink_count=*/1, reject_nas.nas_pdu);
    ASSERT_TRUE(plain.has_value())
        << "the RegistrationReject's MAC did not verify against the UE's own KNASint";
    ASSERT_GE(plain->size(), 4u);
    EXPECT_EQ((*plain)[2], 0x44)
        << "expected RegistrationReject (0x44); 0x42 would mean the UE was accepted onto a slice "
           "NSACF had refused";
    EXPECT_EQ((*plain)[3], 0x45) << "expected 5GMM cause 0x45, insufficient resources for slice";
}

// ADR-0279: SMF enforces slice admission too, and the UE is told why.
//
// This is the half ADR-0278 named as still open. It needed more than moving a call: SMF's error
// responses used generic ProblemDetails, which has nowhere to carry a NAS message, and AMF
// discarded SMF's error bodies entirely -- so a refused UE would have waited for a message that
// never came. SMF now answers 403 with TS 29.502's SmContextCreateError carrying the reject in
// n1SmMsg, and AMF relays it through the same registry path the Accept uses.
//
// The assertion is the whole point: the UE deciphers a DlNasTransport whose N1 SM container is a
// PDU Session Establishment Reject (0xC3) with 5GSM cause 0x45, where a passing UE gets 0xC2.
TEST(AmfNgapTestGnb, PduSessionIsRejectedWhenNsacfRefusesTheSlice) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess nsacf(NSACF_PATH);
    ASSERT_GT(nsacf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe, kNsacfProbe}));

    // UE capacity stays as configured -- the UE must REGISTER successfully -- while the slice's
    // PDU-session capacity goes to zero. That separation is what makes this test about SMF's half
    // rather than AMF's: the same slice admits the UE and refuses its session.
    {
        auto client = make_client();
        nf_test::attach_test_tokens(client); // ADR-0499: the NSACF enforces tokens
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7797/nnsacf-nsac/v1/slices/local-configs/update";
        req.headers.emplace("content-type", "application/json");
        req.body =
            json{{"snssai", json{{"sst", kSst}, {"sd", "000001"}}}, {"maxPdusNumber", 0}}.dump();
        auto resp = client.send(req);
        ASSERT_TRUE(resp.has_value());
        ASSERT_EQ(resp->status, 204) << resp->body;
    }

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    constexpr std::uint8_t kPti = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));

    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id, kUeRanId, nf_test::build_registration_complete(ue.keys, /*uplink_count=*/1)));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id,
        kUeRanId,
        nf_test::build_pdu_session_establishment_request(ue.keys,
                                                         /*uplink_count=*/2,
                                                         kPduSessionId,
                                                         kPti,
                                                         kDnn,
                                                         kSst,
                                                         kSd)));

    const auto reject_pdu = gnb.receive_raw();
    ASSERT_FALSE(reject_pdu.empty())
        << "nothing came back after the PDU Session Establishment Request -- a refused session "
           "must still be answered, which is exactly what this increment fixed";
    NgapTestGnb::DownlinkNas dl;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(reject_pdu, dl));

    const auto plain = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/2, dl.nas_pdu);
    ASSERT_TRUE(plain.has_value())
        << "the DlNasTransport carrying the reject did not verify against the UE's own KNASint";
    const auto n1_sm = nf_test::extract_dl_nas_payload_container(*plain);
    ASSERT_TRUE(n1_sm.has_value()) << "deciphered downlink carried no N1 SM container";

    ASSERT_GE(n1_sm->size(), 5u);
    EXPECT_EQ((*n1_sm)[0], 0x2E) << "not a 5GSM message";
    EXPECT_EQ((*n1_sm)[1], kPduSessionId);
    EXPECT_EQ((*n1_sm)[2], kPti) << "TS 24.501 requires the PTI to be echoed on the reject too";
    EXPECT_EQ((*n1_sm)[3], 0xC3)
        << "expected a PDU Session Establishment Reject; 0xC2 would mean the session was "
           "established on a slice NSACF had refused";
    EXPECT_EQ((*n1_sm)[4], 0x45) << "expected 5GSM cause 0x45, insufficient resources for slice";
}

namespace {

std::string read_log(const std::string& path) {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Polls `path` until it contains `needle` or ~10 s pass.
bool log_shows(const std::string& path, const std::string& needle) {
    for (int i = 0; i < 100; ++i) {
        if (read_log(path).find(needle) != std::string::npos) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

} // namespace

// ADR-0643: TS 23.502 4.3.2.2.1 steps 11-16 through every real NF on the path. With UPF
// associated, SMF's N1N2MessageTransfer carries N2 SM information (ADR-0642), so AMF must send a
// PDU SESSION RESOURCE SETUP REQUEST (step 12) rather than a DownlinkNASTransport, carrying SMF's
// transfer unchanged and the Accept as the item's PDU Session NAS-PDU. The gNB answers with its
// own downlink F-TEID (step 14); AMF forwards it in UpdateSMContext (step 15) and SMF installs it
// at the UPF (step 16a). The last step is asserted on the UPF's own log of the Session
// Modification it received -- the gNB's TEID and address arriving there is the end-to-end proof,
// and neither AMF nor SMF writes that line.
TEST(AmfNgapTestGnb, PduSessionResourceSetupCarriesTheSmfTransferAndTheGnbTunnelReachesTheUpf) {
    const std::string upf_log = ::testing::TempDir() + "adr0643_upf.log";
    const std::string amf_log = ::testing::TempDir() + "adr0643_amf.log";
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    nf_test::SpawnedProcess upf(UPF_PATH, upf_log.c_str());
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH, amf_log.c_str());
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));
    std::vector<std::uint8_t> request_pdu;
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kUeRanId, kPduSessionId, /*pti=*/1, &request_pdu));

    // Step 12.
    NgapTestGnb::PduSessionResourceSetupRequestInfo request;
    ASSERT_TRUE(NgapTestGnb::parse_pdu_session_resource_setup_request(request_pdu, request))
        << "with UPF associated AMF must send PDUSessionResourceSetupRequest, not "
           "DownlinkNASTransport";
    EXPECT_EQ(request.amf_ue_id, ue.amf_ue_id);
    EXPECT_EQ(request.ran_ue_id, kUeRanId);
    EXPECT_EQ(request.pdu_session_id, kPduSessionId);
    // The S-NSSAI the UE asked for, as SMF put it in smInfo.sNssai.
    EXPECT_EQ(request.sst, kSst);
    ASSERT_TRUE(request.sd.has_value());
    EXPECT_EQ(*request.sd,
              (std::array<std::uint8_t, 3>{static_cast<std::uint8_t>((kSd >> 16) & 0xFF),
                                           static_cast<std::uint8_t>((kSd >> 8) & 0xFF),
                                           static_cast<std::uint8_t>(kSd & 0xFF)}));
    NgapTestGnb::SetupRequestTransferInfo transfer;
    ASSERT_TRUE(NgapTestGnb::parse_setup_request_transfer(request.setup_request_transfer, transfer))
        << "the item's transfer is not SMF's PDU Session Resource Setup Request Transfer";
    EXPECT_NE(transfer.ul_teid, 0u) << "UL NG-U UP TNL Information carries no UPF F-TEID";
    EXPECT_GE(transfer.qfi, 0);

    // Step 14: this gNB's downlink tunnel. Distinctive values, so the UPF log line below cannot
    // be some other session's.
    constexpr std::uint32_t kGnbDlTeid = 0x0A0B0C0D;
    constexpr std::array<std::uint8_t, 4> kGnbN3{127, 0, 0, 9};
    const auto rsp_transfer =
        NgapTestGnb::encode_setup_response_transfer(kGnbDlTeid, kGnbN3, transfer.qfi);
    ASSERT_FALSE(rsp_transfer.empty());
    const auto rsp = gnb.build_pdu_session_resource_setup_response(
        request.amf_ue_id, request.ran_ue_id, request.pdu_session_id, rsp_transfer);
    ASSERT_FALSE(rsp.empty());
    gnb.send_raw(rsp);

    // Step 15 (AMF's account, which includes SMF's status code) and step 16a (the UPF's).
    EXPECT_TRUE(log_shows(amf_log,
                          "forwarded PDU_RES_SETUP_RSP for SUPI " +
                              std::string(nf_test::kTestSupi) + " pduSessionId=5 to SMF"))
        << "AMF did not forward the Response, or SMF did not answer 2xx:\n"
        << read_log(amf_log);
    EXPECT_TRUE(log_shows(upf_log, "peer TEID=0xa0b0c0d, peer IPv4=127.0.0.9"))
        << "the gNB's downlink tunnel never reached the UPF:\n"
        << read_log(upf_log);
}

namespace {

// ADR-0755: one Prometheus counter of a spawned NF (a plain HTTP/1.1 GET of /metrics), the same
// scrape test_amf_deregistration.cpp's scrape_metric_value does; -1 when unreachable, 0 when the
// counter was never added to. Duplicated per this suite's per-TU convention.
long scrape_counter(int port, const std::string& name) {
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
    std::size_t value_start = 0;
    if (const auto at = body.find("\n" + name + " "); at != std::string::npos) {
        value_start = at + name.size() + 2;
    } else if (const auto lb = body.find("\n" + name + "{"); lb != std::string::npos) {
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
constexpr const char* kSmfUpdateCounter = "smf_update_sm_context_total";

// Polls the SMF's UpdateSMContext counter until it reaches `target` (the AMF calls the SMF from its
// NGAP thread after the gNB's message, so the count moves shortly after the send).
long wait_for_smf_updates(long target) {
    long value = -1;
    nf_test::wait_until_ready(
        [&] {
            value = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
            return value >= target;
        },
        std::chrono::seconds(10),
        std::chrono::milliseconds(100));
    return value;
}

} // namespace

// ADR-0755, TS 23.502 V19.9.0 4.2.6 then 4.2.3.2: after a radio link failure the gNB releases the
// UE context and the AMF deactivates the PDU session's user plane at the SMF (4.2.6 step 5). The
// UE comes back with a SERVICE REQUEST whose Uplink data status (in the NAS message container,
// TS 24.501 V19.8.0 4.4.6) names the session: the AMF asks the SMF to re-activate it (step 4),
// puts the SMF's N2 SM information and the SERVICE ACCEPT in one INITIAL CONTEXT SETUP REQUEST
// (step 12) and relays the gNB's PDU Session Resource Setup Response Transfer back (step 15).
// Before ADR-0755 the Accept came alone in a DownlinkNASTransport and the session's user plane
// never came back.
TEST(AmfNgapTestGnb, AServiceRequestAfterAnAnReleaseReactivatesTheUserPlane) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    // The UPF gives the SMF an N3 tunnel; without it the SMF cannot build the N2 SM information.
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));
    ASSERT_EQ(ue.guti_value.size(), 11u) << "the RegistrationAccept carried no 5G-GUTI";
    std::vector<std::uint8_t> setup_pdu;
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kUeRanId, kPduSessionId, /*pti=*/1, &setup_pdu));
    NgapTestGnb::PduSessionResourceSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_pdu_session_resource_setup_request(setup_pdu, setup))
        << "with a UPF the Accept comes in a PDUSessionResourceSetupRequest (ADR-0643)";
    NgapTestGnb::SetupRequestTransferInfo established;
    ASSERT_TRUE(
        NgapTestGnb::parse_setup_request_transfer(setup.setup_request_transfer, established));

    // The gNB sets the session up (TS 23.502 4.3.2.2.1 step 14).
    const long before_setup = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    ASSERT_GE(before_setup, 0) << "the SMF's metrics endpoint did not answer";
    gnb.send_raw(gnb.build_pdu_session_resource_setup_response(
        ue.amf_ue_id,
        kUeRanId,
        kPduSessionId,
        NgapTestGnb::encode_setup_response_transfer(0x00001001, {127, 0, 0, 21}, 1)));
    ASSERT_GE(wait_for_smf_updates(before_setup + 1), before_setup + 1);

    // Radio link failure: UE CONTEXT RELEASE REQUEST, COMMAND, COMPLETE (4.2.6 steps 1-4).
    gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
        ue.amf_ue_id, kUeRanId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
    const auto command = gnb.receive_raw();
    ASSERT_FALSE(command.empty()) << "the AMF did not answer the UE CONTEXT RELEASE REQUEST";
    ASSERT_EQ(NgapTestGnb::summarize(command).procedure_code, NgapTestGnb::kProcUeContextRelease);
    const long before_release = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, kUeRanId));
    // Step 5: UpdateSMContext with upCnxState DEACTIVATED reaches the SMF.
    EXPECT_GE(wait_for_smf_updates(before_release + 1), before_release + 1)
        << "the AMF did not deactivate the user plane at the SMF on the AN release";

    // The UE comes back on a new RRC connection with uplink data for PDU session 5: SERVICE
    // REQUEST (service type "data", 1) at uplink COUNT 3 -- SMC 0, Registration Complete 1, PDU
    // Session Establishment Request 2. Uplink data status and PDU session status (PSI 5: octet 3
    // bit 6) are non-cleartext, so they go in the NAS message container.
    constexpr std::uint32_t kNewRanUeId = 2;
    const long before_service_request = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    const std::vector<std::uint8_t> container_ies{0x40, 0x02, 0x20, 0x00, 0x50, 0x02, 0x20, 0x00};
    gnb.send_raw(gnb.build_initial_ue_message(
        kNewRanUeId,
        nf_test::build_service_request(
            ue.keys, /*uplink_count=*/3, ue.guti_value, /*service_type=*/1, container_ies)));

    const auto ics_pdu = gnb.receive_raw();
    ASSERT_FALSE(ics_pdu.empty()) << "the AMF did not answer the SERVICE REQUEST";
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(ics_pdu, ics))
        << "the SERVICE ACCEPT did not come in an INITIAL CONTEXT SETUP REQUEST";
    EXPECT_EQ(ics.ran_ue_id, kNewRanUeId);
    const auto kgnb = aka_crypto::derive_kgnb(ue.keys.kamf, 3, aka_crypto::kAccessType3gpp);
    EXPECT_EQ(ics.security_key, std::vector<std::uint8_t>(kgnb.begin(), kgnb.end()))
        << "KgNB is derived from the SERVICE REQUEST's uplink NAS COUNT (TS 33.501 6.8.1.2.2)";
    // Steps 4 and 11: the SMF was asked, and its N2 SM information is the session's own tunnel.
    EXPECT_GE(scrape_counter(kSmfMetricsPort, kSmfUpdateCounter), before_service_request + 1);
    EXPECT_TRUE(ics.has_ue_ambr) << "TS 38.413 9.2.2.1: UE-AMBR goes with a PDU session list";
    ASSERT_EQ(ics.pdu_sessions.size(), 1u);
    EXPECT_EQ(ics.pdu_sessions[0].pdu_session_id, kPduSessionId);
    EXPECT_EQ(ics.pdu_sessions[0].sst, setup.sst);
    EXPECT_EQ(ics.pdu_sessions[0].sd, setup.sd);
    EXPECT_FALSE(ics.pdu_sessions[0].has_nas_pdu);
    NgapTestGnb::SetupRequestTransferInfo reactivated;
    ASSERT_TRUE(NgapTestGnb::parse_setup_request_transfer(
        ics.pdu_sessions[0].setup_request_transfer, reactivated));
    EXPECT_EQ(reactivated.ul_teid, established.ul_teid);
    EXPECT_EQ(reactivated.ul_ipv4, established.ul_ipv4);

    // The SERVICE ACCEPT at downlink COUNT 3 (SMC 0, Registration Accept 1, the PDU Session
    // Establishment Accept 2): PDU session status, then the reactivation result with no bit set.
    const auto accept = nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/3, ics.nas_pdu);
    ASSERT_TRUE(accept.has_value()) << "the SERVICE ACCEPT did not verify at downlink COUNT 3";
    EXPECT_EQ(*accept,
              (std::vector<std::uint8_t>{
                  0x7e, 0x00, 0x4e, 0x50, 0x02, 0x20, 0x00, 0x26, 0x02, 0x00, 0x00}));

    // Steps 14-15: the gNB's new downlink tunnel goes back to the SMF.
    const long before_response = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    gnb.send_raw(NgapTestGnb::build_initial_context_setup_response(
        ics.amf_ue_id,
        kNewRanUeId,
        {{kPduSessionId,
          NgapTestGnb::encode_setup_response_transfer(0x00002002, {127, 0, 0, 22}, 1)}}));
    EXPECT_GE(wait_for_smf_updates(before_response + 1), before_response + 1)
        << "the INITIAL CONTEXT SETUP RESPONSE's PDU session was not relayed to the SMF";
}

// ADR-0865, TS 23.502 V19.9.0 4.2.3.3: for downlink data the SMF sends N1N2MessageTransfer with N2
// SM information and no N1 message (step 3a). The AMF pages the idle UE (4b), and after its SERVICE
// REQUEST the session is set up without a NAS-PDU. Before this the AMF answered 400 and never
// paged.
TEST(AmfNgapTestGnb, N2InformationAloneAnIdleUeIsPagedForSetsUpItsSession) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    ASSERT_GT(ausf.pid(), 0);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0);
    // The UPF gives the SMF an N3 tunnel; without it the SMF cannot build the N2 SM information.
    nf_test::SpawnedProcess upf(UPF_PATH);
    ASSERT_GT(upf.pid(), 0);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_GT(amf.pid(), 0);

    ASSERT_NO_FATAL_FAILURE(
        wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
    ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint32_t kUeRanId = 1;
    constexpr std::uint8_t kPduSessionId = 5;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue));
    ASSERT_EQ(ue.guti_value.size(), 11u) << "the RegistrationAccept carried no 5G-GUTI";
    std::vector<std::uint8_t> setup_pdu;
    ASSERT_NO_FATAL_FAILURE(
        establish_pdu_session(gnb, ue, kUeRanId, kPduSessionId, /*pti=*/1, &setup_pdu));
    NgapTestGnb::PduSessionResourceSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_pdu_session_resource_setup_request(setup_pdu, setup))
        << "with a UPF the Accept comes in a PDUSessionResourceSetupRequest (ADR-0643)";
    NgapTestGnb::SetupRequestTransferInfo established;
    ASSERT_TRUE(
        NgapTestGnb::parse_setup_request_transfer(setup.setup_request_transfer, established));

    // The gNB sets the session up (TS 23.502 4.3.2.2.1 step 14).
    const long before_setup = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    ASSERT_GE(before_setup, 0) << "the SMF's metrics endpoint did not answer";
    gnb.send_raw(gnb.build_pdu_session_resource_setup_response(
        ue.amf_ue_id,
        kUeRanId,
        kPduSessionId,
        NgapTestGnb::encode_setup_response_transfer(0x00001001, {127, 0, 0, 21}, 1)));
    ASSERT_GE(wait_for_smf_updates(before_setup + 1), before_setup + 1);

    // Radio link failure: UE CONTEXT RELEASE REQUEST, COMMAND, COMPLETE (4.2.6 steps 1-4).
    gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
        ue.amf_ue_id, kUeRanId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
    const auto command = gnb.receive_raw();
    ASSERT_FALSE(command.empty()) << "the AMF did not answer the UE CONTEXT RELEASE REQUEST";
    ASSERT_EQ(NgapTestGnb::summarize(command).procedure_code, NgapTestGnb::kProcUeContextRelease);
    const long before_release = scrape_counter(kSmfMetricsPort, kSmfUpdateCounter);
    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, kUeRanId));
    // Step 5: UpdateSMContext with upCnxState DEACTIVATED reaches the SMF.
    EXPECT_GE(wait_for_smf_updates(before_release + 1), before_release + 1)
        << "the AMF did not deactivate the user plane at the SMF on the AN release";

    const std::string transfer(established.ul_ipv4.size() + 4, '\x5a');
    auto client = nf_test::oauth2_test_client();
    const auto token = nf_test::oauth2_test_token(client, "namf-comm", "AMF");
    ASSERT_FALSE(token.empty());
    const auto transfer_n2_only = [&] {
        sbi_core::multipart::Part root;
        root.content_type = "application/json";
        root.body = nlohmann::json{{"pduSessionId", kPduSessionId},
                                   {"n2InfoContainer",
                                    {{"n2InformationClass", "SM"},
                                     {"smInfo",
                                      {{"pduSessionId", kPduSessionId},
                                       {"sNssai", {{"sst", 1}}},
                                       {"n2InfoContent",
                                        {{"ngapIeType", "PDU_RES_SETUP_REQ"},
                                         {"ngapData", {{"contentId", "n2"}}}}}}}}}}
                        .dump();
        sbi_core::multipart::Part n2;
        n2.content_type = "application/vnd.3gpp.ngap";
        n2.content_id = "n2";
        n2.body = transfer;
        const auto encoded = sbi_core::multipart::encode({root, n2});
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string("https://127.0.0.1:7778/namf-comm/v1/ue-contexts/") +
                  nf_test::kTestSupi + "/n1-n2-messages";
        req.headers.emplace("content-type", encoded.content_type_header);
        req.headers.emplace("authorization", "Bearer " + token);
        req.body = encoded.body;
        return client.send(req);
    };
    const auto answer = transfer_n2_only();
    ASSERT_TRUE(answer.has_value());
    ASSERT_EQ(answer->status, 202) << answer->body;
    EXPECT_EQ(nlohmann::json::parse(answer->body).value("cause", ""), "ATTEMPTING_TO_REACH_UE");
    const auto paging = amf::paging::decode_paging(gnb.receive_raw());
    ASSERT_TRUE(paging.has_value()) << "the AMF did not page the idle UE";

    // Service type 2, "mobile terminated services" (TS 24.501 9.11.3.50), no Uplink data status.
    constexpr std::uint32_t kNewRanUeId = 2;
    const std::vector<std::uint8_t> container_ies{0x50, 0x02, 0x20, 0x00};
    gnb.send_raw(gnb.build_initial_ue_message(
        kNewRanUeId,
        nf_test::build_service_request(
            ue.keys, /*uplink_count=*/3, ue.guti_value, /*service_type=*/2, container_ies)));
    NgapTestGnb::InitialContextSetupRequestInfo ics;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(gnb.receive_raw(), ics));
    EXPECT_TRUE(ics.pdu_sessions.empty());
    NgapTestGnb::PduSessionResourceSetupRequestInfo resumed;
    ASSERT_TRUE(NgapTestGnb::parse_pdu_session_resource_setup_request(gnb.receive_raw(), resumed))
        << "the stored N2 information did not follow the SERVICE ACCEPT";
    EXPECT_EQ(resumed.pdu_session_id, kPduSessionId);
    EXPECT_TRUE(resumed.pdu_session_nas_pdu.empty()) << "there was no NAS message to carry";
    EXPECT_EQ(
        std::string(resumed.setup_request_transfer.begin(), resumed.setup_request_transfer.end()),
        transfer);

    // Connected now: the same request goes straight out, still without a NAS-PDU.
    const auto direct = transfer_n2_only();
    ASSERT_TRUE(direct.has_value());
    EXPECT_EQ(direct->status, 200) << direct->body;
    ASSERT_TRUE(NgapTestGnb::parse_pdu_session_resource_setup_request(gnb.receive_raw(), resumed));
    EXPECT_TRUE(resumed.pdu_session_nas_pdu.empty());
}

namespace {

// Stands in for an SMF: registers itself as one that serves `served_slices`, creates every SM
// context it is asked for, and keeps what it was sent.
class RecordingSmf {
public:
    RecordingSmf(std::string name,
                 std::string instance_id,
                 const nlohmann::json& served_slices,
                 const nlohmann::json& served_tais = nlohmann::json::array())
        : name_(std::move(name)), instance_id_(std::move(instance_id)),
          server_(ioc_,
                  "127.0.0.1",
                  0,
                  sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                             .key_path = CERTS_DIR "/hello-nf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"}) {
        const std::string contexts = "/nsmf-pdusession/v1/sm-contexts";
        server_.add_route("POST", contexts, [this](const sbi_core::http2::Request& req) {
            const std::lock_guard lock(mutex_);
            created_.push_back(req.body);
            sbi_core::http2::Response resp;
            resp.status = 201;
            if (req.body.find("\"upCnxState\":\"ACTIVATING\"") != std::string::npos) { // N38
                const auto encoded = sbi_core::multipart::encode(
                    {{.content_type = "application/json",
                      .content_id = std::nullopt,
                      .body = R"({"upCnxState":"ACTIVATING","n2SmInfo":{"contentId":"n2"},)"
                              R"("n2SmInfoType":"PDU_RES_SETUP_REQ"})"},
                     {.content_type = "application/vnd.3gpp.ngap",
                      .content_id = "n2",
                      .body = name_}});
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
            }
            resp.headers.emplace("location", "/nsmf-pdusession/v1/sm-contexts/" + name_);
            return resp;
        });
        server_.add_route(
            "POST", contexts + "/{ref}/modify", [this](const sbi_core::http2::Request& req) {
                const std::lock_guard lock(mutex_);
                modified_.push_back(req.path_params.at("ref"));
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            });
        server_.add_route(
            "POST", contexts + "/{ref}/release", [this](const sbi_core::http2::Request& req) {
                const std::lock_guard lock(mutex_);
                released_.push_back(req.body);
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            });
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });

        sbi_core::http2::ClientRequest put;
        put.method = "PUT";
        put.url = "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/" + instance_id_;
        put.headers.emplace("content-type", "application/json");
        put.body =
            smf::nf_profile(
                instance_id_, "127.0.0.1", server_.local_port(), 3600, served_slices, served_tais)
                .dump();
        const auto resp = make_client().send(put);
        registered_ = resp.has_value() && resp->status == 201;
    }

    ~RecordingSmf() { ioc_.stop(); }

    RecordingSmf(const RecordingSmf&) = delete;
    RecordingSmf& operator=(const RecordingSmf&) = delete;

    bool registered() const { return registered_; }
    std::string address() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port());
    }

    std::vector<std::string> created() {
        const std::lock_guard lock(mutex_);
        return created_;
    }

    std::vector<std::string> modified() {
        const std::lock_guard lock(mutex_);
        return modified_;
    }

    std::vector<std::string> released() {
        const std::lock_guard lock(mutex_);
        return released_;
    }

private:
    std::string name_;
    std::string instance_id_;
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    std::vector<std::string> created_;
    std::vector<std::string> modified_;
    std::vector<std::string> released_;
    bool registered_ = false;
    std::jthread thread_; // last: ends before what it uses
};

// Stands in for the UDM's Nudm_SDM, answering what the test sets for the subscriber's slices. The
// real UDM still authenticates the UE.
class SliceUdm {
public:
    SliceUdm()
        : server_(ioc_,
                  "127.0.0.1",
                  0,
                  sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                             .key_path = CERTS_DIR "/hello-nf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"}) {
        server_.add_route(
            "GET", "/nudm-sdm/v2/{supi}/nssai", [this](const sbi_core::http2::Request&) {
                const std::lock_guard lock(mutex_);
                return sbi_core::http2::Response::json(status_, body_.dump());
            });
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~SliceUdm() { ioc_.stop(); }
    SliceUdm(const SliceUdm&) = delete;
    SliceUdm& operator=(const SliceUdm&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }

    void answer(int status, nlohmann::json body) {
        const std::lock_guard lock(mutex_);
        status_ = status;
        body_ = std::move(body);
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    int status_ = 404;
    nlohmann::json body_ = nlohmann::json::object();
    std::jthread thread_; // last: ends before what it uses
};

// An AMF whose configuration is config/amf.json with `changes`, and whose slices come from `udm`.
class AmfSettings {
public:
    AmfSettings(const nlohmann::json& changes, const std::string& udm) {
        auto config = nlohmann::json::parse(std::ifstream(CONFIG_DIR "/amf.json"));
        config.update(changes);
        config["udm_base_url"] = udm;
        std::ofstream(path_) << config.dump();
        ::setenv("AMF_CONFIG_FILE", path_.c_str(), 1);
    }
    ~AmfSettings() {
        ::unsetenv("AMF_CONFIG_FILE");
        std::filesystem::remove(path_);
    }
    AmfSettings(const AmfSettings&) = delete;
    AmfSettings& operator=(const AmfSettings&) = delete;

private:
    const std::filesystem::path path_ = std::filesystem::temp_directory_path() /
                                        ("amf-slices-" + std::to_string(::getpid()) + ".json");
};

nlohmann::json slice_list(const std::vector<int>& ssts) {
    auto out = nlohmann::json::array();
    for (const int sst : ssts) {
        out.push_back({{"sst", sst}, {"sd", "000001"}});
    }
    return out;
}

// {sst, SD 000001} as an S-NSSAI value (TS 24.501 9.11.3.37), one after the other.
std::vector<std::uint8_t> nssai_value(const std::vector<std::uint8_t>& ssts) {
    std::vector<std::uint8_t> out;
    for (const auto sst : ssts) {
        out.insert(out.end(), {0x04, sst, 0x00, 0x00, 0x01});
    }
    return out;
}

bool has_bytes(const std::vector<std::uint8_t>& in, const std::vector<std::uint8_t>& what) {
    return std::search(in.begin(), in.end(), what.begin(), what.end()) != in.end();
}

bool wait_for(const std::function<bool()>& done) {
    return nf_test::wait_until_ready(done, std::chrono::seconds(5), std::chrono::milliseconds(20));
}

} // namespace

// ADR-0884: an N3IWF is a RAN node like a gNB, its NAS connection has its own number and key, and a
// UE that comes back over the other access leaves nothing behind at the first one.
TEST(AmfNgapTestGnb, APhoneRegistersOverAnN3iwfAndLeavesTheGnb) {
    SliceUdm slices;
    slices.answer(200, {{"defaultSingleNssais", slice_list({1})}});
    const AmfSettings settings({{"supported_slices", slice_list({1})}}, slices.base());
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));
    NgapTestGnb n3iwf;
    ASSERT_TRUE(n3iwf.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(n3iwf.ng_setup_as_n3iwf(0x0087));

    // The 5GS registration result (TS 24.501 9.11.3.6) follows the message type and its length.
    RegisteredUe radio;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 11, radio));
    EXPECT_EQ(radio.answer.at(4) & 0x07, 1);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        radio.amf_ue_id, 11, nf_test::build_registration_complete(radio.keys, 1)));

    RegisteredUe wifi;
    wifi.over_n3iwf = true;
    ASSERT_NO_FATAL_FAILURE(register_ue(n3iwf, 22, wifi));
    EXPECT_EQ(wifi.answer.at(4) & 0x07, 2);

    const auto released = gnb.receive_raw();
    EXPECT_EQ(NgapTestGnb::release_command_ran_ue_id(released), 11U);
    long cause = -1;
    EXPECT_TRUE(NgapTestGnb::parse_ue_context_release_command_nas_cause(released, cause));
}

// ADR-0870, TS 23.502 4.3.2.2.3.2: real AMF, NSSF and NRF. Two slices reach their own SMF, later
// messages of a session go to the SMF that has it, and a session without an SMF is refused with the
// 5GMM cause of TS 24.501 5.4.5.3.1 case e.
TEST(AmfNgapTestGnb, EachSliceReachesItsSmfAndAnUnservedOneIsRefused) {
    SliceUdm slices;
    slices.answer(200,
                  {{"defaultSingleNssais", slice_list({1})}, {"singleNssais", slice_list({2, 3})}});
    const AmfSettings settings(
        {{"smf_selection", "nrf"}, {"supported_slices", slice_list({1, 2, 3, 4})}}, slices.base());
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    nf_test::SpawnedProcess nssf(NSSF_PATH);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers(
        {kUdrProbe,
         kUdmProbe,
         kAusfProbe,
         kPcfProbe,
         "https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information"}));

    RecordingSmf office("office",
                        "4947a69a-f61b-4bc1-b9da-47c9c5d14b01",
                        {{{"sNssai", {{"sst", 1}, {"sd", "000001"}}}, {"dnns", {"internet"}}}});
    const auto area = [](const char* tac) {
        return nlohmann::json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}}});
    };
    RecordingSmf factory("factory",
                         "4947a69a-f61b-4bc1-b9da-47c9c5d14b02",
                         {{{"sNssai", {{"sst", 2}, {"sd", "000001"}}}, {"dnns", {"machines"}}}},
                         area("000001"));
    RecordingSmf east("east",
                      "4947a69a-f61b-4bc1-b9da-47c9c5d14b04",
                      {{{"sNssai", {{"sst", 2}, {"sd", "000001"}}}, {"dnns", {"machines"}}}},
                      area("000002"));
    // ADR-0922: the DNN "remote" has an SMF in another tracking area only.
    RecordingSmf far("far",
                     "4947a69a-f61b-4bc1-b9da-47c9c5d14b03",
                     {{{"sNssai", {{"sst", 2}, {"sd", "000001"}}}, {"dnns", {"remote"}}}},
                     area("0000ff"));
    ASSERT_TRUE(office.registered());
    ASSERT_TRUE(factory.registered());
    ASSERT_TRUE(far.registered());
    ASSERT_TRUE(east.registered());

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));
    constexpr std::uint32_t kUeRanId = 1;
    RegisteredUe ue;
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, kUeRanId, ue, nssai_value({1, 2, 3, 4})));
    // Slice 4 is served here, but this customer has not subscribed to it.
    EXPECT_TRUE(has_bytes(ue.answer, {0x15, 15, 4, 1, 0, 0, 1, 4, 2, 0, 0, 1, 4, 3, 0, 0, 1}));
    EXPECT_TRUE(has_bytes(ue.answer, {0x11, 5, 0x40, 4, 0, 0, 1}));
    EXPECT_TRUE(has_bytes(ue.answer, {0x31, 15, 4, 1, 0, 0, 1, 4, 2, 0, 0, 1, 4, 3, 0, 0, 1}));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        ue.amf_ue_id, kUeRanId, nf_test::build_registration_complete(ue.keys, 1)));
    const auto ask =
        [&](std::uint32_t count, std::uint8_t session, std::uint8_t sst, const std::string& dnn) {
            gnb.send_raw(gnb.build_uplink_nas_transport(
                ue.amf_ue_id,
                kUeRanId,
                nf_test::build_pdu_session_establishment_request(
                    ue.keys, count, session, /*pti=*/session, dnn, sst, /*sd=*/1)));
        };

    ask(2, 5, 1, "internet");
    ask(3, 6, 2, "machines");
    ASSERT_TRUE(wait_for([&] {
        return office.created().size() == 1 && factory.created().size() == 1;
    })) << "office got "
        << office.created().size() << ", factory " << factory.created().size();
    EXPECT_NE(office.created()[0].find("\"dnn\":\"internet\""), std::string::npos);
    EXPECT_NE(factory.created()[0].find("\"dnn\":\"machines\""), std::string::npos);

    // Neither SMF answers over N1, so the next two downlinks are the refusals.
    const auto refusal = [&](std::uint32_t downlink_count, std::uint8_t session) -> int {
        NgapTestGnb::DownlinkNas dl;
        if (!NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl)) {
            return -1;
        }
        const auto plain = nf_test::open_secured_downlink(ue.keys, downlink_count, dl.nas_pdu);
        if (!plain.has_value()) {
            return -2;
        }
        const auto sm = nf_test::extract_dl_nas_payload_container(*plain);
        // The UE's own request comes back: PDU session, PTI, type 0xC1 (establishment request).
        if (!sm.has_value() || sm->size() < 4 || (*sm)[1] != session || (*sm)[3] != 0xC1) {
            return -3;
        }
        return (*plain)[plain->size() - 2] == 0x58 ? plain->back() : -4;
    };
    ask(4, 7, 1, "machines");
    EXPECT_EQ(refusal(2, 7), 91) << "the slice has an SMF, but not for this DNN";
    ask(5, 8, 3, "internet");
    EXPECT_EQ(refusal(3, 8), 90) << "the NSSF does not know the slice";
    ask(6, 9, 4, "internet");
    EXPECT_EQ(refusal(4, 9), 90) << "the slice is not in the allowed NSSAI";
    EXPECT_EQ(office.created().size(), 1u);
    EXPECT_EQ(factory.created().size(), 1u);

    // TS 23.502 4.23.5.1: an SMF that serves this area gets the session, and is told where it goes.
    ask(7, 10, 2, "remote");
    ASSERT_TRUE(wait_for([&] { return factory.created().size() == 2; }));
    EXPECT_NE(factory.created()[1].find("\"dnn\":\"remote\""), std::string::npos);
    EXPECT_NE(factory.created()[1].find("\"smfUri\":\"" + far.address() + "/nsmf-pdusession/v1\""),
              std::string::npos)
        << factory.created()[1];
    EXPECT_EQ(factory.created()[0].find("smfUri"), std::string::npos);
    EXPECT_TRUE(far.created().empty());

    // The radio is released: each session's user plane is deactivated at its own SMF.
    gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
        ue.amf_ue_id, kUeRanId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
    ASSERT_FALSE(gnb.receive_raw().empty());
    gnb.send_raw(gnb.build_ue_context_release_complete(ue.amf_ue_id, kUeRanId));
    EXPECT_TRUE(
        wait_for([&] { return office.modified().size() == 1 && factory.modified().size() == 2; }));
    EXPECT_EQ(office.modified(), std::vector<std::string>{"office"});
    EXPECT_EQ(factory.modified(), (std::vector<std::string>{"factory", "factory"}));

    // N38, TS 23.502 4.23.4.3: the UE comes back where another SMF serves. That one takes over the
    // session that goes on to `far`, and no other; the old one lets go of its own part only.
    const auto come_back = [&](std::uint32_t ran_id, std::uint32_t count, std::uint8_t tac) {
        const std::vector<std::uint8_t> data_for_10{0x40, 0x02, 0x00, 0x04, 0x50, 0x02, 0x60, 0x04};
        gnb.send_raw(gnb.build_initial_ue_message(
            ran_id,
            nf_test::build_service_request(ue.keys, count, ue.guti_value, /*data*/ 1, data_for_10),
            tac));
        NgapTestGnb::InitialContextSetupRequestInfo out;
        EXPECT_TRUE(NgapTestGnb::parse_initial_context_setup_request(gnb.receive_raw(), out));
        return out;
    };
    const auto back = come_back(2, 8, 2);
    ASSERT_EQ(back.pdu_sessions.size(), 1U);
    EXPECT_EQ(back.pdu_sessions[0].pdu_session_id, 10);
    EXPECT_EQ(back.pdu_sessions[0].setup_request_transfer,
              (std::vector<std::uint8_t>{'e', 'a', 's', 't'}));
    ASSERT_EQ(east.created().size(), 1U);
    for (const auto& part :
         {"\"smContextRef\":\"" + factory.address() + "/nsmf-pdusession/v1/sm-contexts/factory\"",
          "\"smfUri\":\"" + far.address() + "/nsmf-pdusession/v1\"",
          std::string("\"pduSessionId\":10")}) {
        EXPECT_NE(east.created()[0].find(part), std::string::npos) << part;
    }
    EXPECT_EQ(factory.released(), std::vector<std::string>{R"({"ismfReleaseOnly":true})"});
    EXPECT_EQ(factory.modified().size(), 2U);
    EXPECT_TRUE(far.released().empty());

    // Where `far` itself serves, the session stays at its I-SMF (ADR-0923).
    gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
        back.amf_ue_id, 2, NgapTestGnb::kCauseRadioConnectionWithUeLost));
    ASSERT_FALSE(gnb.receive_raw().empty());
    gnb.send_raw(gnb.build_ue_context_release_complete(back.amf_ue_id, 2));
    ASSERT_TRUE(wait_for([&] { return east.modified().size() == 1; }));
    come_back(3, 9, 0xFF);
    EXPECT_EQ(east.modified().size(), 2U);
    EXPECT_TRUE(east.released().empty());
    EXPECT_TRUE(far.created().empty());
}

TEST(AmfSmfSelection, TheOrderAndTheAddressOfTheSmfsFound) {
    const auto smf_at = [](const char* ip, nlohmann::json more) {
        auto profile = smf::nf_profile("id", ip, 7779, 30, nlohmann::json::array());
        profile.update(more);
        return profile;
    };
    auto named = smf_at("10.0.0.4", {{"priority", 3}});
    named["nfServices"][0]["fqdn"] = "smf.example.net";
    const nlohmann::json result{{"nfInstances",
                                 {smf_at("10.0.0.1", {{"priority", 2}, {"load", 10}}),
                                  smf_at("10.0.0.2", {{"priority", 2}, {"load", 5}}),
                                  smf_at("10.0.0.3", {{"priority", 1}, {"nfStatus", "SUSPENDED"}}),
                                  named,
                                  {{"nfStatus", "REGISTERED"}},
                                  7}}};
    EXPECT_EQ(amf::smf_api_roots(result),
              (std::vector<std::string>{"https://10.0.0.2:7779",
                                        "https://10.0.0.1:7779",
                                        "https://smf.example.net:7779"}));
    EXPECT_TRUE(amf::smf_api_roots(nlohmann::json::object()).empty());
}

// ADR-0871, TS 24.501 5.5.1.2.5: a phone with no slice left is refused with cause #62 and its own
// list; one that asks for a wrong slice but has a default one is accepted on that.
TEST(AmfNgapTestGnb, APhoneRegistersOnlyOnSlicesOfItsSubscription) {
    SliceUdm slices;
    const AmfSettings settings({{"supported_slices", slice_list({1, 2})}}, slices.base());
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    nf_test::SpawnedProcess amf(AMF_PATH);
    ASSERT_NO_FATAL_FAILURE(wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect(kAmfNgapAddress, kAmfNgapPort));
    ASSERT_TRUE(gnb.ng_setup(kSourceGnbId));

    constexpr std::uint8_t kReject = 0x44;
    RegisteredUe ue;
    slices.answer(200, {{"defaultSingleNssais", slice_list({3})}});
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 1, ue, nssai_value({1}), kReject));
    EXPECT_EQ(ue.answer,
              (std::vector<std::uint8_t>{0x7E, 0x00, kReject, 62, 0x69, 5, 0x40, 1, 0, 0, 1}));

    slices.answer(404, {{"cause", "USER_NOT_FOUND"}});
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 2, ue, {}, kReject));
    EXPECT_EQ(ue.answer, (std::vector<std::uint8_t>{0x7E, 0x00, kReject, 62}));

    slices.answer(500, nlohmann::json::object());
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 3, ue, nssai_value({1}), kReject));
    EXPECT_EQ(ue.answer, (std::vector<std::uint8_t>{0x7E, 0x00, kReject, 111}));

    slices.answer(200, {{"defaultSingleNssais", slice_list({2})}});
    ASSERT_NO_FATAL_FAILURE(register_ue(gnb, 4, ue, nssai_value({1})));
    EXPECT_TRUE(has_bytes(ue.answer, {0x15, 5, 4, 2, 0, 0, 1, 0x11, 5, 0x40, 1, 0, 0, 1, 0x31}));
}

// ADR-0924: what the UDM says about local offloading (TS 29.503 6.1.6.2.18), by slice and DNN.
TEST(AmfSliceAdmission, LocalOffloadingIsAllowedByTheSubscription) {
    const nlohmann::json data{
        {"subscribedSnssaiInfos",
         {{"1-00000A",
           {{"dnnInfos",
             {{{"dnn", "internet"}, {"localOffloadingMngtInd", true}}, {{"dnn", "ims"}}}}}},
          {"2",
           {{"dnnInfos",
             {{{"dnn", "*"}, {"localOffloadingMngtInd", true}},
              {{"dnn", "ims"}, {"localOffloadingMngtInd", false}}}}}}}}};
    const nlohmann::json one{{"sst", 1}, {"sd", "00000a"}};
    EXPECT_TRUE(amf::allows_local_offloading(data, one, "Internet"));
    EXPECT_FALSE(amf::allows_local_offloading(data, one, "ims"));
    EXPECT_FALSE(amf::allows_local_offloading(data, one, "other"));
    EXPECT_FALSE(amf::allows_local_offloading(data, {{"sst", 1}}, "internet"));
    EXPECT_TRUE(amf::allows_local_offloading(data, {{"sst", 2}}, "other"));
    EXPECT_FALSE(amf::allows_local_offloading(data, {{"sst", 2}}, "ims")) << "its own says no";
    EXPECT_FALSE(amf::allows_local_offloading(nlohmann::json::object(), one, "internet"));
}

TEST(AmfSliceAdmission, AllowedRejectedAndConfiguredSlices) {
    using Slices = amf::Nssai;
    const amf::ngap::SNssaiBytes one{1, std::array<std::uint8_t, 3>{0, 0, 1}};
    const amf::ngap::SNssaiBytes one_plain{1, std::nullopt};
    const amf::ngap::SNssaiBytes two{2, std::nullopt};
    const amf::ngap::SNssaiBytes three{3, std::nullopt};
    const amf::SubscribedNssai customer{
        .defaults = {two}, .others = {one, three}, .needs_authentication = {}};

    auto d = amf::decide_slices(Slices{one, two}, customer, {one, two});
    EXPECT_EQ(d.allowed, (Slices{two, one})) << "the default slice comes first";
    EXPECT_TRUE(d.rejected.empty());
    EXPECT_TRUE(d.configured.empty()) << "nothing new to tell";

    d = amf::decide_slices(std::nullopt, customer, {one, two});
    EXPECT_EQ(d.allowed, Slices{two});
    EXPECT_EQ(d.configured, (Slices{two, one}));

    d = amf::decide_slices(Slices{three, one_plain, one}, customer, {one, two});
    EXPECT_EQ(d.allowed, Slices{one});
    EXPECT_EQ(d.rejected, (Slices{three, one_plain})) << "not served here; another SD";

    d = amf::decide_slices(
        Slices{one}, {.defaults = {three}, .others = {}, .needs_authentication = {}}, {one, two});
    EXPECT_TRUE(d.allowed.empty());
    EXPECT_EQ(d.rejected, Slices{one});

    // ADR-0907: a slice with an authentication of its own.
    const amf::SubscribedNssai checked{
        .defaults = {two}, .others = {one}, .needs_authentication = {one}};
    d = amf::decide_slices(Slices{one, two}, checked, {one, two}, /*can_authenticate=*/true);
    EXPECT_EQ(d.allowed, Slices{two});
    EXPECT_EQ(d.pending, Slices{one});
    EXPECT_TRUE(d.rejected.empty());
    d = amf::decide_slices(Slices{one, two}, checked, {one, two}, /*can_authenticate=*/false);
    EXPECT_EQ(d.allowed, Slices{two});
    EXPECT_TRUE(d.pending.empty());
    EXPECT_EQ(d.rejected, Slices{one});

    // ADR-0934, TS 23.501 5.15.12: the Allowed NSSAI is of one NSSRG; what is left out is not
    // refused, and the UE gets a Configured NSSAI that fits.
    amf::SubscribedNssai in_groups{.defaults = {two},
                                   .others = {one, three},
                                   .needs_authentication = {},
                                   .groups = {{two, {"0001"}}, {one, {"0002"}}, {three, {"0001"}}}};
    d = amf::decide_slices(Slices{one, two, three}, in_groups, {one, two, three});
    EXPECT_EQ(d.allowed, (Slices{two, three}));
    EXPECT_TRUE(d.rejected.empty());
    EXPECT_EQ(d.configured, (Slices{two, three}));
    in_groups.all_despite_groups = true;
    d = amf::decide_slices(Slices{one, two, three}, in_groups, {one, two, three});
    EXPECT_EQ(d.allowed, (Slices{two, three}));
    EXPECT_EQ(d.configured, (Slices{two, one, three}));
    d = amf::decide_slices(Slices{one}, in_groups, {one, two, three});
    EXPECT_EQ(d.allowed, Slices{one}) << "a group of its own";

    EXPECT_EQ(amf::session_slice(std::nullopt, {two, one}), two);
    EXPECT_EQ(amf::session_slice(one, {two, one}), one);
    EXPECT_EQ(amf::session_slice(three, {two, one}), std::nullopt);
    EXPECT_EQ(amf::session_slice(std::nullopt, {}), std::nullopt);

    EXPECT_EQ(amf::nssai_from_json(nlohmann::json::parse(amf::to_string({one, two}))),
              (Slices{one, two}));
    EXPECT_FALSE(amf::slice_from_json({{"sst", 256}}).has_value());
    EXPECT_FALSE(amf::slice_from_json({{"sst", -1}}).has_value());
    // The generated types hold the SST as a signed number (ADR-0907).
    EXPECT_TRUE(amf::slice_from_json({{"sst", std::int64_t{1}}}).has_value());
    EXPECT_FALSE(amf::slice_from_json({{"sst", 1}, {"sd", "xyz"}}).has_value());
}

// --- ADR-0882 ---------------------------------------------------------------------------------

namespace {

// A UE with a PDU session at a source gNB, a target gNB beside it, and a UPF that writes down what
// the SMF tells it.
class ChangeOfGnb : public ::testing::Test {
protected:
    static constexpr std::uint32_t kUeRanId = 1;
    static constexpr std::uint8_t kSession = 5;
    static constexpr std::uint32_t kSourceDlTeid = 0x00001001;

    void SetUp() override {
        const auto path = std::filesystem::path(::testing::TempDir()) / "adr0882_amf.json";
        std::ifstream in(CONFIG_DIR "/amf.json");
        auto config = nlohmann::json::parse(in);
        config["handover"]["source_release_milliseconds"] = 700;
        change_amf_config(config);
        std::ofstream(path) << config.dump();
        nrf.emplace(NRF_PATH);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
        udr.emplace(UDR_PATH);
        udm.emplace(UDM_PATH);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        smf.emplace(SMF_PATH);
        ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
        amf.emplace(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
        ASSERT_NO_FATAL_FAILURE(
            wait_for_sbi_peers({kUdrProbe, kUdmProbe, kAusfProbe, kPcfProbe, kSmfProbe}));
        ASSERT_NO_FATAL_FAILURE(wait_for_upf_sx_association());
        ASSERT_TRUE(source.connect(kAmfNgapAddress, kAmfNgapPort));
        ASSERT_TRUE(source.ng_setup(kSourceGnbId));
        ASSERT_TRUE(target.connect(kAmfNgapAddress, kAmfNgapPort));
        ASSERT_TRUE(target.ng_setup(kTargetGnbId));
        ASSERT_NO_FATAL_FAILURE(register_ue(source, kUeRanId, ue));
        ASSERT_NO_FATAL_FAILURE(before_the_session());
        ASSERT_NO_FATAL_FAILURE(establish_pdu_session(source, ue, kUeRanId, kSession, /*pti=*/1));
        const auto before = upf.modifications().size();
        source.send_raw(source.build_pdu_session_resource_setup_response(
            ue.amf_ue_id,
            kUeRanId,
            kSession,
            NgapTestGnb::encode_setup_response_transfer(kSourceDlTeid, {127, 0, 0, 21}, 1)));
        ASSERT_TRUE(wait([&] { return upf.modifications().size() > before; }))
            << "the source gNB's tunnel never reached the UPF";
        seen = upf.modifications().size();
    }

    virtual void before_the_session() {}
    virtual void change_amf_config(nlohmann::json& /*config*/) {}

    static bool wait(const std::function<bool()>& done,
                     std::chrono::milliseconds limit = std::chrono::seconds(5)) {
        const auto until = std::chrono::steady_clock::now() + limit;
        while (!done()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return true;
    }

    // What the SMF has asked of the UPF since the last call.
    std::vector<std::vector<std::uint8_t>> new_modifications() {
        auto all = upf.modifications();
        std::vector<std::vector<std::uint8_t>> out(all.begin() + static_cast<std::ptrdiff_t>(seen),
                                                   all.end());
        seen = all.size();
        return out;
    }

    // HANDOVER REQUIRED to HANDOVER COMMAND. The target takes packets the source forwards.
    std::vector<std::uint8_t> prepare(bool direct_path, bool refuse = false) {
        std::thread answer([&] {
            const auto request = target.receive_raw();
            EXPECT_TRUE(NgapTestGnb::parse_handover_request(request, requested));
            target.send_raw(
                refuse ? target.build_handover_failure(requested.amf_ue_id)
                       : target.build_handover_request_acknowledge(requested.amf_ue_id,
                                                                   kTargetRanUeId,
                                                                   requested.pdu_session_ids,
                                                                   /*takes_forwarded=*/true));
        });
        source.send_raw(source.build_handover_required(
            ue.amf_ue_id, kUeRanId, kTargetGnbId, kSession, direct_path));
        auto reply = source.receive_raw();
        answer.join();
        return reply;
    }

    static nf_test::NgapTestGnb::Outcome outcome(const std::vector<std::uint8_t>& pdu) {
        return NgapTestGnb::summarize(pdu).outcome;
    }

    // The UE is served by the association it is at now: the AMF answers its DEREGISTRATION REQUEST.
    static void expect_served(NgapTestGnb& gnb, const RegisteredUe& ue, std::uint32_t ran_ue_id) {
        gnb.send_raw(gnb.build_uplink_nas_transport(
            ue.amf_ue_id,
            ran_ue_id,
            nf_test::build_deregistration_request(ue.keys, /*uplink_count=*/3, ue.guti_value)));
        NgapTestGnb::DownlinkNas answer;
        const auto pdu = gnb.receive_raw();
        ASSERT_FALSE(pdu.empty()) << "the AMF does not know the UE at its new gNB";
        ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, answer));
        const auto plain =
            nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/3, answer.nas_pdu);
        ASSERT_TRUE(plain.has_value()) << "not at the UE's next downlink NAS COUNT";
        EXPECT_EQ(plain->at(2), 0x46) << "not a DEREGISTRATION ACCEPT";
    }

    // TS 33.501 6.9.2.1.1, A.10: the UE's own calculation of the n-th fresh NH (NCC 2 is the
    // first).
    aka_crypto::NextHopKey next_hop(int ncc) const {
        const auto kgnb = aka_crypto::derive_kgnb(ue.keys.kamf, 0, aka_crypto::kAccessType3gpp);
        auto nh = aka_crypto::derive_nh(ue.keys.kamf, kgnb);
        for (int i = 1; i < ncc; ++i) {
            nh = aka_crypto::derive_nh(ue.keys.kamf, nh);
        }
        return nh;
    }
    void expect_keys(long ncc, const std::vector<std::uint8_t>& nh, int expected_ncc) const {
        EXPECT_EQ(ncc, expected_ncc);
        const auto expected = next_hop(expected_ncc);
        EXPECT_EQ(nh, std::vector<std::uint8_t>(expected.begin(), expected.end()));
    }

    nf_test::ScriptedUpf upf;
    std::optional<nf_test::SpawnedProcess> nrf, udr, udm, ausf, pcf, smf, amf;
    NgapTestGnb source;
    NgapTestGnb target;
    RegisteredUe ue;
    NgapTestGnb::HandoverRequestInfo requested;
    std::size_t seen = 0;
};

const smf::handover::Tunnel kTargetTunnel{NgapTestGnb::kTargetDlTeid, NgapTestGnb::kTargetIpv4};
const smf::handover::Tunnel kTargetForwarding{NgapTestGnb::kTargetForwardingTeid,
                                              NgapTestGnb::kTargetIpv4};
using Modifications = std::vector<std::vector<std::uint8_t>>;

} // namespace

TEST_F(ChangeOfGnb, OverN2TheDownlinkMovesWhenTheUeHasArrived) {
    const auto command = prepare(/*direct_path=*/false);
    ASSERT_EQ(outcome(command), NgapTestGnb::Outcome::Successful);
    expect_keys(requested.ncc, requested.nh, 2);
    // Prepared: the UPF got the forwarding tunnel and nothing else; the source is told its end.
    EXPECT_EQ(new_modifications(),
              Modifications{smf::handover::build_forwarding_ies(kTargetForwarding)});
    EXPECT_EQ(NgapTestGnb::handover_command_forwarding_teid(command), nf_test::kForwardingTeid);

    target.send_raw(target.build_handover_notify(ue.amf_ue_id, kTargetRanUeId));
    const auto arrived = std::chrono::steady_clock::now();
    ASSERT_TRUE(wait([&] { return upf.modifications().size() > seen; }));
    EXPECT_EQ(new_modifications(),
              Modifications{smf::handover::build_switch_ies(kTargetTunnel, true)});

    // The source keeps the UE context for as long as the setting says.
    const auto release = source.receive_raw();
    EXPECT_GE(std::chrono::steady_clock::now() - arrived, std::chrono::milliseconds(600));
    EXPECT_EQ(NgapTestGnb::summarize(release).procedure_code, NgapTestGnb::kProcUeContextRelease);
    source.send_raw(source.build_ue_context_release_complete(ue.amf_ue_id, kUeRanId));
    // The forwarding tunnel goes; the user plane at the target stays.
    ASSERT_TRUE(wait([&] { return upf.modifications().size() > seen; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(new_modifications(), Modifications{smf::handover::build_forwarding_removal_ies()});
    expect_served(target, ue, kTargetRanUeId);
}

TEST_F(ChangeOfGnb, OverN2WithADirectPathTheUpfForwardsNothing) {
    const auto command = prepare(/*direct_path=*/true);
    ASSERT_EQ(outcome(command), NgapTestGnb::Outcome::Successful);
    EXPECT_EQ(new_modifications(), Modifications{});
    EXPECT_EQ(NgapTestGnb::handover_command_forwarding_teid(command),
              NgapTestGnb::kTargetForwardingTeid);
}

TEST_F(ChangeOfGnb, ACancelledHandoverLeavesTheUeWhereItIs) {
    ASSERT_EQ(outcome(prepare(/*direct_path=*/false)), NgapTestGnb::Outcome::Successful);
    new_modifications();
    source.send_raw(source.build_handover_cancel(ue.amf_ue_id, kUeRanId));
    const auto acknowledge = source.receive_raw();
    EXPECT_EQ(NgapTestGnb::summarize(acknowledge).procedure_code, NgapTestGnb::kProcHandoverCancel);
    EXPECT_EQ(NgapTestGnb::summarize(target.receive_raw()).procedure_code,
              NgapTestGnb::kProcUeContextRelease)
        << "the target keeps what it had reserved";
    ASSERT_TRUE(wait([&] { return upf.modifications().size() > seen; }));
    EXPECT_EQ(new_modifications(), Modifications{smf::handover::build_forwarding_removal_ies()});

    // A HANDOVER NOTIFY after that changes nothing.
    target.send_raw(target.build_handover_notify(ue.amf_ue_id, kTargetRanUeId));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(new_modifications(), Modifications{});
    expect_served(source, ue, kUeRanId);
}

TEST_F(ChangeOfGnb, ARefusedHandoverLeavesTheUeWhereItIsAndTheNextOneWorks) {
    ASSERT_EQ(outcome(prepare(/*direct_path=*/false, /*refuse=*/true)),
              NgapTestGnb::Outcome::Unsuccessful);
    EXPECT_EQ(new_modifications(), Modifications{});
    ASSERT_EQ(outcome(prepare(/*direct_path=*/false)), NgapTestGnb::Outcome::Successful);
    expect_keys(requested.ncc, requested.nh, 3); // a fresh pair for each attempt
    expect_served(source, ue, kUeRanId);
}

TEST_F(ChangeOfGnb, OverXnThePathIsSwitchedAtTheUpf) {
    constexpr std::uint32_t kFirstTeid = 0x2002;
    constexpr std::uint32_t kSecondTeid = 0x3003;
    const std::array<std::uint8_t, 4> gnb{127, 0, 0, 22};
    target.send_raw(NgapTestGnb::build_path_switch_request(
        ue.amf_ue_id, kTargetRanUeId, kSession, kFirstTeid, gnb));
    auto acknowledge = NgapTestGnb::parse_path_switch_acknowledge(target.receive_raw());
    ASSERT_TRUE(acknowledge.has_value());
    EXPECT_EQ(acknowledge->ran_ue_id, kTargetRanUeId);
    EXPECT_EQ(acknowledge->switched, std::vector<std::uint8_t>{kSession});
    EXPECT_NE(acknowledge->ul_teid, 0u);
    expect_keys(acknowledge->ncc, acknowledge->nh, 2);
    EXPECT_EQ(new_modifications(),
              Modifications{smf::handover::build_switch_ies({kFirstTeid, gnb}, true)});

    // And back.
    source.send_raw(NgapTestGnb::build_path_switch_request(
        ue.amf_ue_id, kUeRanId + 1, kSession, kSecondTeid, {127, 0, 0, 21}));
    acknowledge = NgapTestGnb::parse_path_switch_acknowledge(source.receive_raw());
    ASSERT_TRUE(acknowledge.has_value());
    expect_keys(acknowledge->ncc, acknowledge->nh, 3);
    EXPECT_EQ(new_modifications(),
              Modifications{smf::handover::build_switch_ies({kSecondTeid, {127, 0, 0, 21}}, true)});
    expect_served(source, ue, kUeRanId + 1);
}

TEST_F(ChangeOfGnb, APathSwitchWithoutAnySessionFails) {
    target.send_raw(NgapTestGnb::build_path_switch_request(
        ue.amf_ue_id, kTargetRanUeId, /*pdu_session_id=*/9, 0x2002, {127, 0, 0, 22}));
    const auto answer = target.receive_raw();
    EXPECT_EQ(outcome(answer), NgapTestGnb::Outcome::Unsuccessful);
    EXPECT_EQ(NgapTestGnb::summarize(answer).procedure_code, NgapTestGnb::kProcPathSwitchRequest);
    EXPECT_EQ(new_modifications(), Modifications{});
    expect_served(source, ue, kUeRanId);
}

// --- ADR-0901 ---------------------------------------------------------------------------------

namespace {

// An AF monitors the PDU session status of the UE from before its session on: AF -> NEF -> UDM ->
// SMF, and the SMF reports to the NEF (N29, TS 23.502 4.15.3.2.3 steps 3c and 6e).
class SessionStatusForAnAf : public ChangeOfGnb {
protected:
    SessionStatusForAnAf()
        : af(ioc,
             "127.0.0.1",
             0,
             {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
              .key_path = CERTS_DIR "/hello-nf/key.pem",
              .ca_path = CERTS_DIR "/ca/ca.crt",
              .verify = {}}) {
        af.add_route("POST", "/notify", [this](const sbi_core::http2::Request& req) {
            const std::lock_guard lock(mutex);
            reports.push_back(json::parse(req.body).at("monitoringEventReports").at(0));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        af.start();
        thread = std::thread([this] { ioc.run(); });
    }
    ~SessionStatusForAnAf() override {
        ioc.stop();
        thread.join();
    }

    std::pair<int, std::string> subscribe(const json& more) {
        json body{{"notificationDestination",
                   "https://127.0.0.1:" + std::to_string(af.local_port()) + "/notify"},
                  {"monitoringType", "PDN_CONNECTIVITY_STATUS"},
                  {"msisdn", "9997000001"}};
        body.update(more);
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7790/3gpp-monitoring-event/v1/af-0901/subscriptions";
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        if (!resp.has_value()) {
            return {0, ""};
        }
        const auto location = resp->headers.find("location");
        return {static_cast<int>(resp->status),
                location != resp->headers.end() ? location->second : resp->body};
    }

    // The UDR's record of whose number it is (TS 29.505 IdentityData).
    void patch_identity(const json& operation) {
        sbi_core::http2::ClientRequest req;
        req.method = "PATCH";
        req.url = "https://127.0.0.1:7781/nudr-dr/v2/subscription-data/msisdn-9997000001"
                  "/identity-data";
        req.headers.emplace("content-type", "application/json-patch+json");
        req.body = json::array({operation}).dump();
        const auto resp = client.send(req);
        ASSERT_TRUE(resp.has_value());
        ASSERT_LT(resp->status, 300U) << resp->body;
    }
    // Other tests share the database, and expect no such record.
    void TearDown() override { patch_identity({{"op", "remove"}, {"path", "/supiList"}}); }

    void before_the_session() override {
        nef.emplace(NEF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7790));
        nf_test::attach_test_tokens(client);
        ASSERT_NO_FATAL_FAILURE(patch_identity({{"op", "add"},
                                                {"path", "/supiList"},
                                                {"value", json::array({"imsi-999700000000001"})}}));
        std::pair<int, std::string> other;
        ASSERT_TRUE(wait(
            [&] {
                other = subscribe(json::object({{"dnn", "other"}}));
                return other.first == 201;
            },
            std::chrono::seconds(20)))
            << other.first << " " << other.second;
        ASSERT_EQ(subscribe(json::object({{"maximumNumberOfReports", 1}})).first, 201);
        const auto [status, location] = subscribe(json::object());
        ASSERT_EQ(status, 201) << location;
        const auto [second, ended] = subscribe(json::object());
        ASSERT_EQ(second, 201) << ended;
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = ended.starts_with("http") ? ended : "https://127.0.0.1:7790" + ended;
        const auto resp = client.send(req);
        ASSERT_TRUE(resp.has_value());
        ASSERT_EQ(resp->status, 204);
        EXPECT_EQ(subscribe(json::object({{"msisdn", "9990000000"}})).first, 404);
    }

    std::size_t count() {
        const std::lock_guard lock(mutex);
        return reports.size();
    }

    boost::asio::io_context ioc;
    sbi_core::http2::Server af;
    std::thread thread;
    std::mutex mutex;
    std::vector<json> reports;
    sbi_core::http2::Client client = make_client();
    std::optional<nf_test::SpawnedProcess> nef;
};

} // namespace

TEST_F(SessionStatusForAnAf, TheSmfReportsTheStartAndTheEndOfASession) {
    // The one with one report, and the one without a limit. Not the other DNN, nor the ended one.
    ASSERT_TRUE(wait([this] { return count() >= 2; }));
    {
        const std::lock_guard lock(mutex);
        const auto& report = reports.at(0);
        EXPECT_EQ(report.at("monitoringType"), "PDN_CONNECTIVITY_STATUS");
        EXPECT_EQ(report.at("msisdn"), "9997000001");
        const auto& session = report.at("pdnConnInfoList").at(0);
        EXPECT_EQ(session.at("status"), "CREATED");
        EXPECT_EQ(session.at("pdnType"), "IPV4");
        EXPECT_TRUE(session.contains("ipv4Addr"));
        EXPECT_FALSE(report.dump().contains("imsi-")) << "the SUPI left the network";
    }
    expect_served(source, ue, kUeRanId); // deregistration ends the session
    ASSERT_TRUE(wait([this] { return count() >= 3; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::lock_guard lock(mutex);
    ASSERT_EQ(reports.size(), 3U);
    EXPECT_EQ(reports.at(2).at("pdnConnInfoList").at(0).at("status"), "RELEASED");
}

// --- ADR-0903 ---------------------------------------------------------------------------------

namespace {

constexpr const char* kSecondAmfAddress = "127.0.0.6";

// Another AMF of the same network, with a gNB of its own (`target`).
class ChangeOfAmf : public ChangeOfGnb {
protected:
    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(ChangeOfGnb::SetUp());
        ASSERT_NO_FATAL_FAILURE(start_second_amf());
    }

    virtual void identity_of_second_amf(json& config) { config["amf_set_id"] = 1; }

    static std::set<std::string> registered_amfs() {
        sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/af/cert.pem",
            .key_path = CERTS_DIR "/af/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        });
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest ask;
        ask.method = "GET";
        ask.url = "https://127.0.0.1:7777/nnrf-disc/v1/nf-instances?target-nf-type=AMF"
                  "&requester-nf-type=AF";
        std::set<std::string> ids;
        if (const auto got = client.send(ask); got.has_value() && got->status == 200) {
            for (const auto& one : json::parse(got->body).value("nfInstances", json::array())) {
                ids.insert(one.at("nfInstanceId").get<std::string>());
            }
        }
        return ids;
    }

    void start_second_amf() {
        const auto path = std::filesystem::path(::testing::TempDir()) / "adr0903_amf.json";
        std::ifstream in(CONFIG_DIR "/amf.json");
        auto config = json::parse(in);
        config["port"] = 7978;
        config["metrics_bind_address"] = "0.0.0.0:9565";
        config["ngap_bind_address"] = kSecondAmfAddress;
        change_amf_config(config);
        identity_of_second_amf(config);
        config["state_name"] = "amf-0903";
        // A database of its own, at the server the first AMF uses.
        const char* const set = std::getenv("AMF_REDIS_URL");
        const std::optional<std::string> given =
            set != nullptr ? std::optional<std::string>(set) : std::nullopt;
        const std::string server = given.value_or(config.at("redis_url").get<std::string>());
        ::setenv("AMF_REDIS_URL", (server + "/1").c_str(), 1);
        std::ofstream(path) << config.dump();
        ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
        const auto before = registered_amfs();
        second_amf.emplace(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
        if (given) {
            ::setenv("AMF_REDIS_URL", given->c_str(), 1);
        } else {
            ::unsetenv("AMF_REDIS_URL");
        }
        ASSERT_TRUE(nf_test::wait_tcp_listening(7978));
        // It serves gNBs before the NRF knows it, and a UE that comes that early is sent away: it
        // cannot ask for the UE's old AMF yet.
        ASSERT_TRUE(wait([&] {
            const auto now = registered_amfs();
            return std::any_of(now.begin(), now.end(), [&](const std::string& id) {
                return !before.contains(id);
            });
        })) << "the second AMF did not register at the NRF";
        ASSERT_TRUE(wait([this] { return second_gnb.connect(kSecondAmfAddress, kAmfNgapPort); }));
        ASSERT_TRUE(second_gnb.ng_setup(kTargetGnbId));
    }

    // The mobility registration update of the UE at the second AMF, and what comes back. Uplink
    // COUNT 3: the UE has sent three messages to its first AMF.
    std::vector<std::uint8_t> come_back(std::uint32_t ran_ue_id,
                                        bool forged,
                                        const std::vector<std::uint8_t>& capability = {}) {
        // Uplink data status and PDU session status: session 5.
        auto container = capability;
        container.insert(container.end(), {0x40, 0x02, 0x20, 0x00, 0x50, 0x02, 0x20, 0x00});
        auto request = nf_test::build_registration_update_request(ue.keys,
                                                                  /*uplink_count=*/3,
                                                                  ue.guti_value,
                                                                  /*mobility updating*/ 0b010,
                                                                  container);
        if (forged) {
            request.back() ^= 0x01;
        }
        second_gnb.send_raw(second_gnb.build_initial_ue_message(ran_ue_id, request));
        return second_gnb.receive_raw();
    }

    std::optional<nf_test::SpawnedProcess> second_amf;
    NgapTestGnb second_gnb;
};

} // namespace

TEST_F(ChangeOfAmf, TheNewAmfTakesTheUeAndItsSessionFromTheOldOne) {
    // Somebody else with the UE's 5G-GUTI gets nothing, and the UE loses nothing.
    NgapTestGnb::DownlinkNas refused;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(come_back(1, /*forged=*/true), refused));
    ASSERT_GE(refused.nas_pdu.size(), 4U);
    EXPECT_EQ(refused.nas_pdu.at(2), 0x44) << "expected a REGISTRATION REJECT";
    EXPECT_EQ(refused.nas_pdu.at(3), 9);

    constexpr std::uint32_t kRanUeId = 2;
    const auto answer = come_back(kRanUeId, /*forged=*/false);
    NgapTestGnb::DownlinkNas accept;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(answer, accept));
    NgapTestGnb::InitialContextSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(answer, setup))
        << "the second AMF did not accept the UE";
    // The same KAMF and the next downlink COUNT: no new authentication.
    const auto plain =
        nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/3, accept.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->at(2), 0x42) << "expected a REGISTRATION ACCEPT";
    const auto guti = nf_test::extract_guti_from_registration_accept(*plain);
    ASSERT_TRUE(guti.has_value());
    EXPECT_NE(std::vector(guti->begin() + 4, guti->begin() + 7),
              std::vector(ue.guti_value.begin() + 4, ue.guti_value.begin() + 7))
        << "the 5G-GUTI is not one of the second AMF";
    EXPECT_TRUE(setup.has_pdu_session_list) << "the PDU session did not come along";

    // The first AMF gives the UE up, with its connection.
    const auto release = source.receive_raw();
    ASSERT_FALSE(release.empty());
    EXPECT_EQ(NgapTestGnb::summarize(release).procedure_code, NgapTestGnb::kProcUeContextRelease);

    second_gnb.send_raw(
        NgapTestGnb::build_initial_context_setup_response(setup.amf_ue_id, kRanUeId));
    second_gnb.send_raw(second_gnb.build_uplink_nas_transport(
        setup.amf_ue_id, kRanUeId, nf_test::build_registration_complete(ue.keys, 4)));
    // The session is still there, and ends only with the UE's deregistration at the second AMF.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    EXPECT_EQ(upf.deletions(), 0U);
    second_gnb.send_raw(second_gnb.build_uplink_nas_transport(
        setup.amf_ue_id,
        kRanUeId,
        nf_test::build_deregistration_request(ue.keys, /*uplink_count=*/5, *guti)));
    NgapTestGnb::DownlinkNas farewell;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(second_gnb.receive_raw(), farewell));
    const auto end =
        nf_test::open_secured_downlink(ue.keys, /*downlink_count=*/4, farewell.nas_pdu);
    ASSERT_TRUE(end.has_value());
    EXPECT_EQ(end->at(2), 0x46) << "expected a DEREGISTRATION ACCEPT";
    EXPECT_TRUE(wait([this] { return upf.deletions() == 1; }));
}

// ADR-0998, TS 23.287 6.5.2: a vehicle that moves is authorized for PC5 at its new AMF at once, and
// the PCF of that AMF sends the PC5 QoS.
TEST_F(ChangeOfAmf, AVehicleIsAuthorizedAtTheNewAmfToo) {
    constexpr std::uint32_t kRanUeId = 2;
    const auto pc5 = [](const std::vector<std::uint8_t>& bytes) {
        std::pair<bool, bool> services_and_qos;
        auto* pdu = ngap::decode_pdu(bytes);
        if (pdu != nullptr && pdu->present == NGAP_PDU_PR_initiatingMessage) {
            const auto& value = pdu->choice.initiatingMessage->value;
            const auto* ies =
                value.present == InitiatingMessage__value_PR_InitialContextSetupRequest
                    ? value.choice.InitialContextSetupRequest.protocolIEs
                : value.present == InitiatingMessage__value_PR_UEContextModificationRequest
                    ? value.choice.UEContextModificationRequest.protocolIEs
                    : nullptr;
            services_and_qos = {ngap::find_ie(ies, 216) != nullptr,
                                ngap::find_ie(ies, 219) != nullptr};
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return services_and_qos;
    };
    // 5GMM capability (TS 24.501 9.11.3.1): V2XCNPC5.
    const auto answer = come_back(kRanUeId, /*forged=*/false, {0x10, 0x02, 0x00, 0x10});
    NgapTestGnb::InitialContextSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(answer, setup));
    EXPECT_TRUE(pc5(answer).first) << "NR V2X Services Authorized";
    second_gnb.send_raw(
        NgapTestGnb::build_initial_context_setup_response(setup.amf_ue_id, kRanUeId));
    second_gnb.send_raw(second_gnb.build_uplink_nas_transport(
        setup.amf_ue_id, kRanUeId, nf_test::build_registration_complete(ue.keys, 4)));
    EXPECT_EQ(pc5(second_gnb.receive_raw()), std::pair(true, true)) << "the PC5 QoS of the PCF";
}

// --- ADR-0905 ---------------------------------------------------------------------------------

namespace {

constexpr const char* kUdsfRecords =
    "https://127.0.0.1:7830/nudsf-dr/v1/Realm01/Storage01/records/";

// The first AMF dies. `GetParam()`: another AMF of its set takes its place, or one with its GUAMI
// that has lost its own store.
class LossOfAmf : public ChangeOfAmf, public ::testing::WithParamInterface<bool> {
protected:
    void SetUp() override {
        kek = std::filesystem::path(::testing::TempDir()) / "adr0905.kek";
        std::ofstream(kek) << std::string(64, '5');
        udsf.emplace(UDSF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7830));
        ASSERT_NO_FATAL_FAILURE(ChangeOfGnb::SetUp());
    }
    void change_amf_config(json& config) override {
        config["context_backup"]["enabled"] = true;
        config["context_backup"]["kek_file"] = kek.string();
    }
    void identity_of_second_amf(json& config) override {
        if (GetParam()) {
            config["amf_pointer"] = config.at("amf_pointer").get<int>() ^ 1;
        }
    }
    int record_status() const {
        sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/af/cert.pem",
            .key_path = CERTS_DIR "/af/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        });
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = std::string(kUdsfRecords) + "imsi-999700000000001";
        const auto resp = client.send(req);
        if (resp.has_value()) {
            EXPECT_EQ(resp->body.find("keyAmf"), std::string::npos) << "a key in clear";
        }
        return resp.has_value() ? resp->status : 0;
    }

    std::filesystem::path kek;
    std::optional<nf_test::SpawnedProcess> udsf;
};

} // namespace

TEST_P(LossOfAmf, AnotherAmfFindsTheUeAtTheUdsf) {
    ASSERT_TRUE(wait([this] { return record_status() == 200; })) << "no copy at the UDSF";
    std::this_thread::sleep_for(std::chrono::milliseconds(500)); // the session is in it too
    ASSERT_EQ(::kill(amf->pid(), SIGKILL), 0);
    ASSERT_NO_FATAL_FAILURE(start_second_amf());

    // The copy is no way in for somebody else.
    NgapTestGnb::DownlinkNas refused;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(come_back(1, /*forged=*/true), refused));
    ASSERT_GE(refused.nas_pdu.size(), 4U);
    EXPECT_EQ(refused.nas_pdu.at(2), 0x44) << "expected a REGISTRATION REJECT";

    constexpr std::uint32_t kRanUeId = 2;
    const auto answer = come_back(kRanUeId, /*forged=*/false);
    NgapTestGnb::InitialContextSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(answer, setup))
        << "the second AMF did not accept the UE";
    EXPECT_TRUE(setup.has_pdu_session_list) << "the PDU session did not come along";
    NgapTestGnb::DownlinkNas accept;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(answer, accept));
    // As the UE does, from the sequence number: the COUNT is above all it has seen, by less than
    // 256.
    const std::uint32_t count = accept.nas_pdu.at(6);
    EXPECT_GE(count, 3U);
    const auto plain = nf_test::open_secured_downlink(ue.keys, count, accept.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->at(2), 0x42) << "expected a REGISTRATION ACCEPT";
    const auto guti = nf_test::extract_guti_from_registration_accept(*plain);
    ASSERT_TRUE(guti.has_value());

    second_gnb.send_raw(
        NgapTestGnb::build_initial_context_setup_response(setup.amf_ue_id, kRanUeId));
    second_gnb.send_raw(second_gnb.build_uplink_nas_transport(
        setup.amf_ue_id, kRanUeId, nf_test::build_registration_complete(ue.keys, 4)));
    std::this_thread::sleep_for(std::chrono::seconds(1));
    EXPECT_EQ(upf.deletions(), 0U) << "the session was lost";
    second_gnb.send_raw(second_gnb.build_uplink_nas_transport(
        setup.amf_ue_id,
        kRanUeId,
        nf_test::build_deregistration_request(ue.keys, /*uplink_count=*/5, *guti)));
    EXPECT_TRUE(wait([this] { return upf.deletions() == 1; }));
    EXPECT_TRUE(wait([this] { return record_status() == 404; }))
        << "the copy of a UE that is gone stays";
}

INSTANTIATE_TEST_SUITE_P(N18, LossOfAmf, ::testing::Bool(), [](const auto& which) {
    return which.param ? "AnotherOfTheSet" : "OneThatLostItsStore";
});
