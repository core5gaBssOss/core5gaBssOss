#include "ngap_task.hpp"

#include "sbi_core/http2_client.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/tls_config.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/steady_timer.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <future>
#include <map>
#include <thread>
#include <unordered_set>
#include <utility>

#include "TS26510_CommonData_grp.hpp"
#include "TS29509_Nausf_UEAuthentication.hpp"
#include "access.hpp"
#include "aiot_relay.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "am_policy.hpp"
#include "amf_reallocation.hpp"
#include "amf_ue_id_index_store.hpp"
#include "broadcast_relay.hpp"
#include "event_exposure.hpp"
#include "gnb_association_registry.hpp"
#include "handover_messages.hpp"
#include "initial_context_setup.hpp"
#include "li_location.hpp"
#include "li_poi.hpp"
#include "nas_codec.hpp"
#include "nas_keys.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/sctp_socket.hpp"
#include "ngap_core/warning.hpp"
#include "ngap_handover.hpp"
#include "ngap_nssai.hpp"
#include "paging.hpp"
#include "pdu_session_resource_modify.hpp"
#include "pdu_session_resource_release.hpp"
#include "pdu_session_resource_setup.hpp"
#include "peer_uris.hpp"
#include "radio_capability.hpp"
#include "radio_capability_ngap.hpp"
#include "reduced_capability.hpp"
#include "slice_availability.hpp"
#include "tbcd_core/radio_capability_id.hpp"
#include "ue_queues.hpp"
#include "warning_relay.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <AMFName.h>
#include <AMFPointer.h>
#include <AMFRegionID.h>
#include <AMFSetID.h>
#include <AllocationAndRetentionPriority.h>
#include <AllowedNSSAI-Item.h>
#include <AllowedNSSAI.h>
#include <BroadcastPLMNItem.h>
#include <BroadcastPLMNList.h>
#include <Cause.h>
#include <CauseNas.h>
#include <CauseProtocol.h>
#include <CauseRadioNetwork.h>
#include <DownlinkNASTransport.h>
#include <ErrorIndication.h>
#include <FiveQI.h>
#include <GNB-ID.h>
#include <GTP-TEID.h>
#include <GTPTunnel.h>
#include <GUAMI.h>
#include <GlobalGNB-ID.h>
#include <GlobalN3IWF-ID.h>
#include <GlobalRANNodeID.h>
#include <GlobalTNGF-ID.h>
#include <HandoverCommand.h>
#include <HandoverFailure.h>
#include <HandoverNotify.h>
#include <HandoverPreparationFailure.h>
#include <HandoverRequest.h>
#include <HandoverRequestAcknowledge.h>
#include <HandoverRequestAcknowledgeTransfer.h>
#include <HandoverRequired.h>
#include <HandoverRequiredTransfer.h>
#include <HandoverType.h>
#include <InitialUEMessage.h>
#include <InitiatingMessage.h>
#include <N3IWF-ID.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <NGSetupRequest.h>
#include <NGSetupResponse.h>
#include <NonDynamic5QIDescriptor.h>
#include <NotifySourceNGRANNode.h>
#include <PDUSessionResourceAdmittedItem.h>
#include <PDUSessionResourceAdmittedList.h>
#include <PDUSessionResourceItemHORqd.h>
#include <PDUSessionResourceListHORqd.h>
#include <PDUSessionResourceSetupItemHOReq.h>
#include <PDUSessionResourceSetupListHOReq.h>
#include <PDUSessionResourceSetupRequestTransfer.h>
#include <PDUSessionResourceSwitchedItem.h>
#include <PDUSessionResourceSwitchedList.h>
#include <PDUSessionResourceToBeSwitchedDLItem.h>
#include <PDUSessionResourceToBeSwitchedDLList.h>
#include <PDUSessionType.h>
#include <PLMNIdentity.h>
#include <PLMNSupportItem.h>
#include <PLMNSupportList.h>
#include <PathSwitchRequest.h>
#include <PathSwitchRequestAcknowledge.h>
#include <PathSwitchRequestAcknowledgeTransfer.h>
#include <PathSwitchRequestFailure.h>
#include <ProcedureCode.h>
#include <ProtocolIE-Field.h>
#include <QosCharacteristics.h>
#include <QosFlowIdentifier.h>
#include <QosFlowLevelQosParameters.h>
#include <QosFlowSetupRequestItem.h>
#include <QosFlowSetupRequestList.h>
#include <RAN-UE-NGAP-ID.h>
#include <RelativeAMFCapacity.h>
#include <S-NSSAI.h>
#include <SD.h>
#include <SST.h>
#include <SecurityContext.h>
#include <ServedGUAMIItem.h>
#include <ServedGUAMIList.h>
#include <SliceSupportItem.h>
#include <SliceSupportList.h>
#include <SourceToTarget-TransparentContainer.h>
#include <SuccessfulOutcome.h>
#include <SupportedTAItem.h>
#include <SupportedTAList.h>
#include <TNGF-ID.h>
#include <TargetID.h>
#include <TargetRANNodeID.h>
#include <TargetToSource-TransparentContainer.h>
#include <UE-NGAP-IDs.h>
#include <UEAggregateMaximumBitRate.h>
#include <UEContextReleaseCommand.h>
#include <UEContextReleaseComplete.h>
#include <UEContextReleaseRequest.h>
#include <UESecurityCapabilities.h>
#include <UPTransportLayerInformation.h>
#include <UnsuccessfulOutcome.h>
#include <UplinkNASTransport.h>
#include <UserLocationInformation.h>
}

namespace amf::ngap {

namespace {

// This lab's fixed test PLMN/AMF identity, matching simulators/ransim/config/gnb.yaml's
// mcc=999/mnc=70/tac=1/sst=1/sd=1 (see docs/DECISIONS.md ADR-0016) -- not invented, the same
// values already used throughout this project's certs/UDM/PCF test configuration. AMF Region ID/
// Set ID/Pointer (TS 23.003 clause 2.10.1's 8+10+6-bit AMF Identifier split) are set to all-zero
// as an arbitrary, unambiguous lab placeholder -- disclosed, not sourced from any real deployment
// plan, chosen specifically to sidestep bit-packing direction ambiguity for this first stage
// (an all-zero bit pattern is unambiguous regardless of MSB/LSB-first packing convention).
// 5GMM causes, TS 24.501 table 9.11.3.2.1.
constexpr std::uint8_t kMmCauseNoNetworkSlicesAvailable = 62;
constexpr std::uint8_t kMmCauseIllegalMe = 6; // ADR-0894: on the prohibited list
constexpr std::uint8_t kMmCauseProtocolErrorUnspecified = 111;

constexpr const char* kMcc = kOwnMcc;
constexpr const char* kMnc = kOwnMnc;

// The services of the PCF, and the scope of the tokens for it (ADR-0976: the UE policy).
constexpr const char* kAmPolicy = "npcf-am-policy-control";
constexpr const char* kUePolicy = "npcf-ue-policy-control";
constexpr const char* kPcfServices = "npcf-am-policy-control npcf-ue-policy-control";

// Task #109 (ADR-0273): AUSF's, PCF's and SMF's base URLs, and this AMF's own advertised base,
// were four compile-time literals here (https://127.0.0.1:7782/7783/7779/7778). They now arrive
// in `peers` (amf::ngap::PeerEndpoints), loaded from config/amf.json in main() -- the standing
// rule is that a deployment endpoint never lives in a .cpp literal. The API roots they are
// concatenated with (/nausf-auth/v1, /npcf-am-policy-control/v1, /nsmf-pdusession/v1) stay here:
// those are the peers' 3GPP-defined service paths, not deployment configuration, and reaching
// into another NF's headers for them would break CLAUDE.md's "no NF includes another NF's private
// headers" rule.
//
// peers.self_base feeds PolicyAssociationRequest.notificationUri, a mandatory field PCF's schema
// requires even though nothing here implements a receiver for it yet -- the same disclosed,
// deliberately-deferred gap nfs/pcf/src/main.cpp's own file header states for both directions of
// this callback. Unchanged by the retrofit.

// TS 23.003 §28.3.2.5 serving network name format ("5G:mnc<3-digit>.mcc<3-digit>.
// 3gppnetwork.org"), zero-padded MNC even for this lab's 2-digit mnc=70 -- same string this
// project's own AUSF integration tests already use (tests/integration/test_ausf_ue_authentication.
// cpp), not invented here.
constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";

// This lab's single-UE-at-a-time scope (see docs/DECISIONS.md ADR-0031) makes a simple
// monotonically increasing counter a correct, unambiguous AMF-UE-NGAP-ID allocator -- a real AMF
// serving many concurrent UEs would need a real allocation/reuse scheme.
std::atomic<unsigned long> g_next_amf_ue_ngap_id{1};

// The AMF's LI IRI-POI, set once at run_ngap_lifecycle entry (nullptr when LI is disabled). A
// file-scope pointer rather than a parameter threaded through the five-deep handler call chain
// (run_ngap_lifecycle -> run_association_thread -> handle_association ->
// handle_uplink_nas_transport
// -> handle_uplink_nas_transport_smc_complete), matching this file's existing g_next_amf_ue_ngap_id
// pattern: the POI is process-lifetime singleton state, exactly like that allocator. Read only on
// the NGAP task thread(s); set before any association is accepted.
LiPoi* g_li_poi = nullptr;

// ADR-0651: the Namf_EventExposure notifier, published like g_li_poi above. Its on_event only
// queues (bounded), so calling it from an NGAP procedure never waits on a consumer.
EventExposureNotifier* g_event_notifier = nullptr;

// ADR-0665: counts InitialContextSetup outcomes (true = RESPONSE); published by
// set_initial_context_setup_hook before the NGAP thread starts.
std::function<void(bool)> g_ics_outcome_hook;

// ADR-0656: published by set_paging_store before the NGAP thread starts; read on the NGAP threads.
paging::PagingStore* g_paging = nullptr;

// ADR-0656, TS 23.502 4.2.3.3 step 6 / TS 29.518 5.2.2.3.1.2: the UE answered the paging with a
// Service Request, so the AMF sends the N1/N2 information it stored, as it would have sent it to a
// CM-CONNECTED UE: an NGAP PDU SESSION RESOURCE SETUP REQUEST when the SMF gave a PDU Session
// Resource Setup Request Transfer, a DL NAS TRANSPORT otherwise. `activated`: the PDU sessions the
// UE asked for itself and that are being set up already; their stored N2 information is not needed.
void deliver_paged_transfer(NgapUeRegistry& ue_ngap_registry,
                            const std::string& supi,
                            const std::vector<std::uint8_t>& activated) {
    if (g_paging == nullptr) {
        return;
    }
    auto pending = g_paging->take(supi);
    if (!pending.has_value()) {
        return;
    }
    if (pending->ue_policy) {
        const bool policy_sent = ue_ngap_registry.send_dl_nas_ue_policy(supi, pending->n1);
        spdlog::info("amf-paging: SUPI {} answered paging; its UE policy is {} ({})",
                     supi,
                     policy_sent ? "sent" : "lost",
                     pending->location);
        return;
    }
    if (std::ranges::find(activated, pending->pdu_session_id) != activated.end()) {
        pending->n2.reset();
    }
    if (!pending->n2.has_value() && pending->n1.empty()) {
        spdlog::info(
            "amf-paging: SUPI {} answered paging and has PDU session {} set up itself ({})",
            supi,
            pending->pdu_session_id,
            pending->location);
        return;
    }
    const bool sent =
        pending->n2.has_value()
            ? ue_ngap_registry.send_pdu_session_resource_setup_request(supi,
                                                                       pending->pdu_session_id,
                                                                       pending->sst,
                                                                       pending->sd,
                                                                       pending->n1,
                                                                       *pending->n2)
            : ue_ngap_registry.send_dl_nas_transport(supi, pending->pdu_session_id, pending->n1);
    if (sent) {
        spdlog::info("amf-paging: SUPI {} answered paging; stored N1/N2 information for PDU "
                     "session {} sent ({})",
                     supi,
                     pending->pdu_session_id,
                     pending->location);
    } else {
        spdlog::warn("amf-paging: SUPI {} answered paging but the stored N1/N2 information for "
                     "{} could not be sent",
                     supi,
                     pending->location);
    }
}

// Queues one UE event for the Namf_EventExposure subscribers. `uli` is the message's decoded
// UserLocationInformation, if any (only an NR location is reported).
void notify_ue_event(UeEvent::Kind kind,
                     const std::string& supi,
                     const std::optional<li_core::xiri::UserLocation>& uli,
                     amf::Access access) {
    if (g_event_notifier == nullptr || supi.empty()) {
        return;
    }
    UeEvent event;
    event.kind = kind;
    event.supi = supi;
    event.access = access;
    event.at = std::chrono::system_clock::now();
    if (uli.has_value()) {
        event.location = to_sbi_user_location(*uli);
    }
    g_event_notifier->on_event(std::move(event));
}

// ADR-0945: a request of this UE, or with `rejected` the AMF's refusal of it.
void note_signalling(const std::string& supi, const std::string& type, bool rejected = false) {
    if (g_event_notifier != nullptr) {
        g_event_notifier->signalling().note(supi, type, rejected);
    }
}

// ADR-0394: real, coordinated shutdown for the NGAP task's own detached-thread-per-association
// model (ADR-0030/ADR-0095). Found while testing ADR-0393: this AMF's per-association threads had
// no way to be told to stop, so a real SIGTERM could race main()'s own subsequent teardown of the
// shared SBI clients/stores those threads were still using, crashing the process (reproduced
// identically in several PRE-EXISTING, unrelated tests too -- a genuine, previously-undiscovered
// gap, not a regression). run_ngap_lifecycle's own accept loop polls stop_requested() via
// accept_or_timeout() instead of blocking on accept() forever (SctpSocket::accept_or_timeout's own
// comment explains why a listening socket can't be interrupted the other way); each association's
// blocking receive() is interrupted for real via SctpSocket::shutdown_now(), the POSIX-well-defined
// "shutdown() a socket another thread is blocked reading from" technique. Mirrors
// nfs/upf/src/main.cpp's own run_pfcp_lifecycle shutdown-nudge pattern (ADR-0357) -- the same real
// problem (a thread blocked in a synchronous socket call that sbi_core::stop_on_shutdown_signal's
// own io_context::stop() cannot reach), solved with sbi_core::on_shutdown_signal the same way, just
// for N per-association sockets instead of UPF's one shared PFCP socket.
class NgapShutdownCoordinator {
public:
    // Called from the SIGTERM callback (sbi_core::on_shutdown_signal, runs on ShutdownWatcher's
    // own thread): stops the accept loop and interrupts every currently-live association's own
    // blocking receive() so its thread can notice and exit.
    void begin_shutdown() {
        stop_requested_.store(true);
        const std::lock_guard<std::mutex> lock(mutex_);
        for (auto* assoc : live_associations_) {
            assoc->shutdown_now();
        }
    }

    bool stop_requested() const { return stop_requested_.load(); }

    // Brackets one association's own live SctpSocket for the whole time it could still be
    // blocked in receive() -- see handle_association's own use (RAII, so every return path is
    // covered without duplicating the unregister call at each one).
    void register_association(ngap_core::SctpSocket* assoc) {
        const std::lock_guard<std::mutex> lock(mutex_);
        live_associations_.insert(assoc);
        // Closes the real race window between "shutdown began" and "this brand-new association
        // registered": begin_shutdown() only interrupts sockets already in the set at the moment
        // it iterates, so one that finishes accept() and registers a heartbeat later would
        // otherwise never be told to stop.
        if (stop_requested_.load()) {
            assoc->shutdown_now();
        }
    }
    void unregister_association(ngap_core::SctpSocket* assoc) {
        const std::lock_guard<std::mutex> lock(mutex_);
        live_associations_.erase(assoc);
        cv_.notify_all();
    }

    // Called once, from run_ngap_lifecycle itself right after its own accept loop ends, so this
    // thread's own return -- and main()'s subsequent teardown of the shared SBI clients/stores
    // every association thread uses -- waits for real in-flight work to actually finish instead
    // of racing it. Bounded: a peer-NF call one of these threads is blocked on (SMF/PCF/AUSF) can
    // legitimately outlast a short grace period, and this project's own fail-open discipline
    // (e.g. NSACF's) already accepts that a slow peer must not hang shutdown forever -- this
    // mitigates the real race ADR-0394 found, it does not claim to eliminate every possible delay.
    void wait_for_associations(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        const bool all_done =
            cv_.wait_for(lock, timeout, [this] { return live_associations_.empty(); });
        if (!all_done) {
            spdlog::warn(
                "amf-ngap: {} association(s) still in flight after a {} ms shutdown grace "
                "period -- waiting for them (each is most likely blocked on a peer-NF call)",
                live_associations_.size(),
                timeout.count());
        }
    }

private:
    std::atomic<bool> stop_requested_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_set<ngap_core::SctpSocket*> live_associations_;
};

// Written by the UE's queue; the thread of the association reads it too, when the gNB goes.
class Flag {
public:
    Flag() = default;
    Flag(const Flag& other) : set_(other.set_.load()) {}
    Flag& operator=(const Flag& other) {
        set_ = other.set_.load();
        return *this;
    }
    Flag& operator=(bool set) {
        set_ = set;
        return *this;
    }
    operator bool() const { return set_; }

private:
    std::atomic<bool> set_{false};
};

// Minimal per-association state carried from Stage 2's InitialUEMessage handler to Stage 3's
// UplinkNASTransport handler -- both are separate, otherwise-stateless per-message handlers, but
// Stage 3's AUSF confirmation call needs Stage 2's SUPI and the auth-context confirmation URL
// AUSF returned when it created the authentication context. ADR-0666: handle_association keeps one
// of these per UE, keyed by RAN-UE-NGAP-ID (it was one per association, ADR-0031's single-UE
// scope).
struct UeAuthState {
    std::shared_ptr<UeQueue> queue; // ADR-0877
    // Called with a new 5G-TMSI before the UE hears of it: the UE may use it at once on another
    // connection, and that message must come into the same queue.
    std::function<void(std::uint32_t tmsi)> reached_by = [](std::uint32_t) {};
    std::string supi;
    // ADR-0884: of the association the UE is on. Set before each message is handled.
    amf::Access access = amf::Access::ThreeGpp;
    std::string n3iwf_id;
    std::string rat_type;       // ADR-0886: TS 29.571 RatType of the node; empty for a gNB
    std::string nr_rat = "NR";  // ADR-0983: the RatType at a gNB
    nlohmann::json ran_node_id; // ADR-0895: TS 29.571 GlobalRanNodeId; null when not known
    const std::string& known_rat_type() const { return rat_type.empty() ? nr_rat : rat_type; }
    // The NAS answer that goes out once the N3IWF has the UE's context: until then the UE has no
    // IPsec SA to get it on (TS 33.501 7.2.1 steps 12 to 17).
    std::vector<std::uint8_t> nas_after_context_setup;
    // Full path AUSF returned in UEAuthenticationCtx._links["5g-aka"]["href"] (already includes
    // the auth context id) -- not reconstructed from parts, since AUSF owns that ID's format.
    std::string confirmation_path;
    // ADR-0908: the identity the UE registers with, until then its SUCI stands in
    // `supi`; and the EAP request the UE has to answer, empty in 5G AKA.
    std::string claimed;
    bool eap = false;
    // Raw UE Security Capability TLV value bytes captured from the RegistrationRequest (Stage 2),
    // replayed verbatim in Stage 4's SecurityModeCommand -- see
    // amf::nas::RegistrationRequestInfo::ue_security_capability's own comment for why.
    std::vector<std::uint8_t> ue_security_capability;
    // ADR-0864: chosen at initial registration from the operator's lists.
    amf::NasAlgorithms nas_algorithms{.ciphering = 2, .integrity = 2};
    // ADR-0486: the RegistrationRequest's 5GS update type "SMS requested" bit, and whether the SMSF
    // confirmed Nsmsf_SMService_Activate (TS 23.502 §4.13.3.1 steps 5-9) so RegistrationAccept
    // may carry "SMS over NAS allowed".
    bool sms_requested = false;
    bool sms_allowed = false;
    // ADR-0871: the slices this UE may use, its default ones first.
    Nssai allowed_nssai;
    // ADR-0907: whether the UE can be authenticated for a slice; the slices that wait for it; those
    // taken from the UE that it has not been told of; and when to ask again after no answer.
    bool slice_authentication = false;
    Nssai pending_nssai;
    Nssai untold_nssai;
    std::chrono::steady_clock::time_point ask_slices_after;
    // UUAA: whether the record in the UE context still has to be looked at, and not before when.
    bool look_at_uuaa = true;
    std::chrono::steady_clock::time_point ask_uss_after;
    // No slice was allowed, so the gNB got no INITIAL CONTEXT SETUP REQUEST yet. KgNB comes from
    // this uplink NAS COUNT then.
    bool context_setup_due = false;
    std::uint32_t kgnb_count = 0;
    std::optional<std::string> pei; // ADR-0894
    // ADR-0930: the ngKSI, with bit 4 for a key mapped from 4G; what the UE is told for 4G; how
    // many SECURITY MODE COMMANDs this registration has had; and what the first one was answered
    // with.
    std::uint8_t ngksi = 0;
    bool from_eps = false;
    std::optional<amf::NasAlgorithms> eps_algorithms;
    std::vector<std::uint8_t> s1_ue_network_capability;
    std::uint32_t security_mode_commands = 1;
    std::optional<amf::nas::SecurityModeCompleteOutcome> whole_request;
    // ADR-0933: the first REGISTRATION REQUEST; and the name of the AMF the UE came from, until the
    // gNB has heard of it.
    std::vector<std::uint8_t> first_request;
    // ADR-0960: a REGISTRATION REQUEST that waits for the UE's SUCI; whether the UE shall send its
    // request again with the SECURITY MODE COMPLETE.
    std::vector<std::uint8_t> unnamed_request;
    bool request_again = false;
    std::string old_amf;
    // ADR-0909: the capabilities of the UE, as in its entry of the UeContextStore; whether the UE
    // has a CONFIGURATION UPDATE COMMAND with its ID.
    amf::UeRadio radio;
    bool radio_id_sent = false;
    amf::Pc5Radio pc5;                             // ADR-0976
    nlohmann::json v2x = nlohmann::json::object(); // V2xContext
    // Allocated in Stage 2 (handle_initial_ue_message) and reused for every later
    // DownlinkNASTransport this association sends (Stage 4's SecurityModeCommand, and beyond) --
    // this lab's single-UE-at-a-time scope (ADR-0031) makes storing them here, once, correct.
    unsigned long amf_ue_id = 0;
    unsigned long ran_ue_id = 0;
    // Populated once Stage 4 derives them from KAMF (TS 33.501 Annex A.8) -- see
    // aka_crypto/kdf.hpp's derive_knas_int/derive_knas_enc.
    std::optional<aka_crypto::NasIntKey> knas_int;
    std::optional<aka_crypto::NasEncKey> knas_enc;
    // KAMF itself (TS 33.501 Annex A.6), stored alongside its two derived keys above -- gap-
    // closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075) needs the real root key
    // persisted (UeSecurityContextStore) once registration completes, not just its two derived
    // children, so a later ServiceRequest can re-derive knas_int/knas_enc the same way this
    // struct's own Stage 4 does today.
    std::optional<aka_crypto::Kamf> kamf;
    // The RAND from the most recently sent AuthenticationRequest -- needed if THIS attempt itself
    // gets an AuthenticationFailure+AUTS back (SQN resync, ADR-0037): decoding AUTS only works
    // with the exact RAND the UE used, which the AuthenticationFailure message itself doesn't
    // repeat.
    std::optional<aka_crypto::Key128> last_auth_rand;
    // At most one resync retry per association -- this lab's scope (ADR-0031); a real AMF would
    // still cap retries (TS 33.102 doesn't allow unbounded resync loops either), just possibly
    // higher than 1.
    bool sqn_resync_attempted = false;
    // ADR-0393: this UE's persisted identity, set once RegistrationAccept assigns a real 5G-GUTI
    // (or, on a ServiceRequest reconnect, the TMSI the UE presented -- guti is NOT reconstructed
    // there, see handle_service_request's own comment; a Deregistration immediately following a
    // ServiceRequest reconnect still runs correctly, just without a gUTI in its own xIRIs).
    // Needed here (not just built locally where each site used to build it) so a later
    // Deregistration on this SAME association can report it and clean up the tmsi-keyed persisted
    // stores.
    std::optional<std::uint32_t> tmsi;
    // ADR-0754: during a registration update, the 5G-TMSI the UE registered with. Its stored
    // security context is removed once REGISTRATION COMPLETE acknowledges the new 5G-GUTI.
    std::optional<std::uint32_t> previous_tmsi;
    // ADR-0903: the UE came from another AMF; its AM Policy Association is due at the end.
    bool from_other_amf = false;
    std::optional<GutiParts> guti;
    // ADR-0393: the PCF AM Policy Association's own polAssoId, captured from the Location header
    // of PCF's 201 (same ADR-0249 pattern SMF's smContextRef capture already established) so
    // Deregistration can terminate it (TS 23.502 §4.16.2.2's own real prerequisite for a clean
    // AMF-side teardown -- see handle_uplink_nas_transport_deregistration's own header comment).
    std::optional<std::string> pol_asso_id;
    // ADR-0393: which secured uplink NAS COUNT this association's NEXT message (a Deregistration,
    // the only procedure genuinely reachable from Phase::Done) must verify against. NOT a free
    // parameter like the fixed 0/1/2 every earlier stage hardcodes: Phase::Done is reached by TWO
    // different paths with different real counts (post-PDU-session-establishment=3, or a
    // ServiceRequest reconnect's own persisted next_uplink_count), so hardcoding one value here
    // would silently fail the MAC on whichever path did not set it.
    std::uint32_t next_uplink_count = 0;
    // ADR-0393: set true only by handle_uplink_nas_transport_deregistration, just before it
    // triggers this association's own release -- distinguishes "this release IS the deregistration
    // completing" from the pre-existing RAN-initiated UEContextRelease round trip (radio-link
    // failure, O&M intervention, ...), which must NOT remove the persisted security context: a UE
    // released for those reasons is still registered and a real ServiceRequest reconnect still
    // needs UeSecurityContextStore/AmfUeIdIndexStore to have it.
    Flag deregistered;
    // ADR-0896: 5GMM-DEREGISTERED-INITIATED, a DEREGISTRATION REQUEST of the network is out.
    Flag deregistering;
    // Which UplinkNASTransport this association is next expecting -- this lab's
    // single-registration-per-association scope (ADR-0031) makes a simple linear phase enum a
    // correct dispatch key; a real AMF would need a full per-UE 5GMM state machine.
    enum class Phase {
        AwaitingAuthenticationResponse,
        AwaitingSecurityModeComplete,
        // UPDATE (gap-closure, docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): this phase
        // now genuinely exists, where it previously didn't. TS 24.501's real UE behavior
        // (confirmed via source, simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/
        // register.cpp:346-426) sends RegistrationComplete if RegistrationAccept carried a
        // 5G-GUTI, an NSSCI=CHANGED indication, or a configuredNSSAI -- encode_registration_accept
        // now sends a real 5G-GUTI (the ServiceRequest gap-closure's own real prerequisite), so a
        // real UE now genuinely sends RegistrationComplete in response, and this AMF must consume
        // it (real, load-bearing: skipping it would desync the NAS uplink COUNT this UE's every
        // later secured uplink message's own MAC verification depends on, not just a missed log
        // line).
        AwaitingRegistrationComplete,
        AwaitingPduSessionEstablishmentRequest,
        // ADR-0754: REGISTRATION ACCEPT of a mobility or periodic registration update sent with a
        // new 5G-GUTI; the UE owes REGISTRATION COMPLETE (TS 24.501 V19.8.0 5.5.1.3.4).
        AwaitingRegistrationUpdateComplete,
        Done,
    };
    Phase phase = Phase::AwaitingAuthenticationResponse;
    // ADR-0882: the UE is at another association now, or never came to this one. Set on the queue,
    // read by the association's receive loop.
    std::shared_ptr<std::atomic<bool>> left = std::make_shared<std::atomic<bool>>(false);
};

// ADR-0907: the authentication of UEs for their slices, further down.
class SliceChecks;
std::shared_ptr<SliceChecks> running_slice_checks();
// True when the message was one of it.
bool take_slice_uplink(SliceChecks& checks, UeAuthState& ue, const InitiatingMessage_t& msg);
void start_slice_checks(SliceChecks& checks, const std::shared_ptr<UeQueue>& queue);

// UUAA-MM: the authentication of drones by their USS, in the same way.
class DroneChecks;
std::shared_ptr<DroneChecks> running_drone_checks();
bool take_drone_uplink(DroneChecks& checks, UeAuthState& ue, const InitiatingMessage_t& msg);
void start_drone_checks(DroneChecks& checks, const std::shared_ptr<UeQueue>& queue);

// TS 23.256 5.2.2.1 steps 3 and 4. nullopt: the UDM did not answer. Anything but a rejection is
// kept in the UE context.
std::optional<amf::UuaaDecision> uuaa_at_registration(const PeerEndpoints& peers,
                                                      UeContextStore& ue_contexts,
                                                      const std::string& supi,
                                                      amf::Access access,
                                                      const std::vector<std::uint8_t>& container,
                                                      const Nssai& allowed,
                                                      bool initial) {
    amf::UuaaDecision out;
    if (peers.uav_authentication == nullptr) {
        return out;
    }
    const auto asked = uas::decode_service_level_aa(container);
    if (!asked.has_value()) {
        spdlog::warn("amf-ngap: SUPI {} sent a malformed Service-level-AA container", supi);
    }
    if (asked.has_value() && !asked->device_id.empty() && access == amf::Access::ThreeGpp &&
        has_aerial_slice(peers.uuaa, allowed)) {
        const auto subscription = peers.slice_subscriptions->aerial(supi);
        if (!subscription.has_value()) {
            spdlog::error(
                "amf-ngap: no aerial subscription of SUPI {}: {}", supi, subscription.error());
            return std::nullopt;
        }
        // The USS knows a UE by its GPSI only.
        out = decide_uuaa(*asked,
                          subscription->allowed && !subscription->gpsi.empty(),
                          subscription->gpsi,
                          uuaa_of(ue_contexts.get(supi)));
        spdlog::info("amf-ngap: SUPI {} is the UAV {}: {}",
                     supi,
                     asked->device_id,
                     out.rejected             ? "it has no aerial subscription"
                     : out.record.has_value() ? "its USS is asked"
                                              : "it is authorized");
    }
    if (!out.rejected && (out.record.has_value() || (initial && out.for_accept.empty()))) {
        ue_contexts.change(supi, [&](nlohmann::json& c) {
            c.erase("uuaa"); // one from before does not hold for a UE that names no UAV now
            if (out.record.has_value()) {
                c["uuaa"] = to_json(*out.record);
            }
        });
    }
    return out;
}

// TS 33.501 Annex A.7's SUPI input for KAMF derivation is the bare identity digits, NOT the
// "imsi-"-prefixed SBI string representation this project otherwise uses for auth_state.supi
// everywhere else (AUSF/PCF/SMF calls all correctly use the full "imsi-..." string -- confirmed
// working, since those calls succeed). Confirmed via real interop, not assumed: a first attempt
// using the full "imsi-..." string produced a KAMF the UE could never converge on
// (SecurityModeCommand MAC verification failed against a real nr-ue), tracked down to
// simulators/ransim/vendor/UERANSIM/src/utils/common_types.cpp's own Supi::Parse stripping the
// "imsi-" prefix before its own KDF calls (e.g. keys.cpp:33's
// `EncodeKdfString(ueConfig.supi->value)` -- `value` is deliberately prefix-free). Only this
// project's own prefixes need stripping: P0 is the IMSI or the NAI (TS 33.501 A.7.0). See
// docs/DECISIONS.md ADR-0037 and ADR-0908.
std::string bare_identity(const std::string& supi) {
    for (const std::string_view prefix : {"imsi-", "nai-"}) {
        if (supi.starts_with(prefix)) {
            return supi.substr(prefix.size());
        }
    }
    return supi;
}

// Shared by every Stage 2+/4 handler that needs to pull the NAS-PDU out of an UplinkNASTransport
// (previously duplicated inline in handle_uplink_nas_transport; factored out once a second caller
// -- the SecurityModeComplete handler -- needed the identical extraction).
std::optional<std::vector<std::uint8_t>> extract_uplink_nas_pdu(const InitiatingMessage_t& msg) {
    const auto& container = msg.value.choice.UplinkNASTransport.protocolIEs;
    const auto* nas_pdu_ie = ::ngap::find_ie(container, 38 /* id-NAS-PDU */);
    if (nas_pdu_ie == nullptr) {
        spdlog::warn("amf-ngap: UplinkNASTransport missing mandatory NAS-PDU IE, ignoring");
        return std::nullopt;
    }
    auto* nas_pdu = static_cast<NAS_PDU_t*>(::ngap::decode_ie_value(&asn_DEF_NAS_PDU, *nas_pdu_ie));
    if (nas_pdu == nullptr) {
        spdlog::warn("amf-ngap: UplinkNASTransport's NAS-PDU failed to PER-decode, ignoring");
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(nas_pdu->buf, nas_pdu->buf + nas_pdu->size);
    ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas_pdu);
    return bytes;
}

// ADR-0909: whether it is the CONFIGURATION UPDATE COMPLETE that the UE Radio Capability ID waits
// for. The slices may wait for one too (ADR-0907).
bool radio_id_acknowledged(UeContextStore& ue_contexts,
                           UeAuthState& ue,
                           const InitiatingMessage_t& msg) {
    if (!ue.radio_id_sent || ue.radio.id_told || !ue.knas_int.has_value() ||
        !ue.knas_enc.has_value()) {
        return false;
    }
    const auto nas = extract_uplink_nas_pdu(msg);
    const auto message =
        nas.has_value()
            ? amf::nas::decode_slice_uplink(*ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas)
            : std::nullopt;
    if (!message.has_value() ||
        message->what != amf::nas::SliceUplink::What::ConfigurationUpdated) {
        return false;
    }
    ue.radio.id_told = true;
    ue_contexts.change(ue.supi, [&](nlohmann::json& c) { c["radio"] = amf::to_json(ue.radio); });
    ue.next_uplink_count = message->uplink_count + 1;
    return true;
}

// PLMN identity encoding per TS 24.008/38.413 (half-octet BCD, filler 0xF for a 2-digit MNC's
// third digit) -- the same standard encoding every 3GPP PLMN identity field uses, not specific to
// NGAP.
void encode_plmn_identity(const char* mcc, const char* mnc, std::uint8_t out[3]) {
    const int mcc1 = mcc[0] - '0';
    const int mcc2 = mcc[1] - '0';
    const int mcc3 = mcc[2] - '0';
    const bool mnc_is_3_digit = std::strlen(mnc) == 3;
    const int mnc1 = mnc[0] - '0';
    const int mnc2 = mnc[1] - '0';
    const int mnc3 = mnc_is_3_digit ? (mnc[2] - '0') : 0xF;
    out[0] = static_cast<std::uint8_t>((mcc2 << 4) | mcc1);
    out[1] = static_cast<std::uint8_t>((mnc3 << 4) | mcc3);
    out[2] = static_cast<std::uint8_t>((mnc2 << 4) | mnc1);
}

OCTET_STRING_t make_octet_string(const std::uint8_t* data, std::size_t len) {
    OCTET_STRING_t s{};
    s.buf = static_cast<std::uint8_t*>(std::malloc(len));
    s.size = len;
    std::memcpy(s.buf, data, len);
    return s;
}

BIT_STRING_t make_zero_bit_string(std::size_t bits) {
    const std::size_t bytes = (bits + 7) / 8;
    BIT_STRING_t s{};
    s.buf = static_cast<std::uint8_t*>(std::calloc(bytes, 1));
    s.size = bytes;
    s.bits_unused = static_cast<int>(bytes * 8 - bits);
    return s;
}

template <typename Container>
void add_plmn_support_list(Container& ies, const Nssai& supported_slices) {
    // id-PLMNSupportList -- this lab's fixed PLMN and the slices of `supported_slices`.
    std::uint8_t plmn_bytes[3];
    encode_plmn_identity(kMcc, kMnc, plmn_bytes);
    PLMNSupportList_t plmn_support{};
    auto* plmn_item = static_cast<PLMNSupportItem_t*>(std::calloc(1, sizeof(PLMNSupportItem_t)));
    plmn_item->pLMNIdentity = make_octet_string(plmn_bytes, 3);
    for (const auto& slice : supported_slices) {
        auto* slice_item =
            static_cast<SliceSupportItem_t*>(std::calloc(1, sizeof(SliceSupportItem_t)));
        set_s_nssai(::ngap::ensure(slice_item->s_NSSAI), slice);
        ASN_SEQUENCE_ADD(&::ngap::ensure(plmn_item->sliceSupportList).list, slice_item);
    }
    ASN_SEQUENCE_ADD(&plmn_support.list, plmn_item);
    ::ngap::add_ie(ies,
                   ::ngap::make_ie(80 /* id-PLMNSupportList */,
                                   Criticality_reject,
                                   &asn_DEF_PLMNSupportList,
                                   &plmn_support));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PLMNSupportList, &plmn_support);
}

NGSetupResponse_t build_ng_setup_response(const Nssai& supported_slices, const std::string& name) {
    NGSetupResponse_t resp{};

    // id-AMFName (mandatory).
    AMFName_t amf_name{};
    amf_name.buf = reinterpret_cast<std::uint8_t*>(::strdup(name.c_str()));
    amf_name.size = name.size();
    ::ngap::add_ie(
        resp.protocolIEs,
        ::ngap::make_ie(1 /* id-AMFName */, Criticality_reject, &asn_DEF_AMFName, &amf_name));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMFName, &amf_name);

    // id-ServedGUAMIList (mandatory) -- one GUAMI, this lab's fixed PLMN + all-zero AMF Identifier.
    ServedGUAMIList_t guami_list{};
    auto* guami_item = static_cast<ServedGUAMIItem_t*>(std::calloc(1, sizeof(ServedGUAMIItem_t)));
    std::uint8_t plmn_bytes[3];
    encode_plmn_identity(kMcc, kMnc, plmn_bytes);
    auto& guami = ::ngap::ensure(guami_item->gUAMI);
    guami.pLMNIdentity = make_octet_string(plmn_bytes, 3);
    guami.aMFRegionID = make_zero_bit_string(8);
    guami.aMFSetID = make_zero_bit_string(10);
    guami.aMFPointer = make_zero_bit_string(6);
    ASN_SEQUENCE_ADD(&guami_list.list, guami_item);
    ::ngap::add_ie(resp.protocolIEs,
                   ::ngap::make_ie(96 /* id-ServedGUAMIList */,
                                   Criticality_reject,
                                   &asn_DEF_ServedGUAMIList,
                                   &guami_list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_ServedGUAMIList, &guami_list);

    // id-RelativeAMFCapacity (mandatory) -- arbitrary mid-range lab value (0..255 per spec range).
    RelativeAMFCapacity_t capacity = 128;
    ::ngap::add_ie(resp.protocolIEs,
                   ::ngap::make_ie(86 /* id-RelativeAMFCapacity */,
                                   Criticality_ignore,
                                   &asn_DEF_RelativeAMFCapacity,
                                   &capacity));

    add_plmn_support_list(resp.protocolIEs, supported_slices);

    return resp;
}

NGAP_PDU_t wrap_successful_outcome_ng_setup(NGSetupResponse_t response) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = 21 /* id-NGSetup */;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present = SuccessfulOutcome__value_PR_NGSetupResponse;
    pdu.choice.successfulOutcome->value.choice.NGSetupResponse = response;
    return pdu;
}

// Who set up this association: GlobalRANNodeID (TS 38.413 9.3.1.6, id-GlobalRANNodeID=27).
struct RanNode {
    amf::Access access = amf::Access::ThreeGpp;
    // The PER-encoded GlobalGNB-ID (PLMN and gNB ID): the key under which a handover finds this
    // gNB's association (ADR-0095). An N3IWF or a TNGF has none: nobody is paged or handed over
    // there.
    std::optional<std::vector<std::uint8_t>> gnb_id;
    std::string n3iwf_id; // ADR-0884: the 16 bits of 9.3.1.57 as TS 29.571 n3IwfId writes them
    // TS 23.501 5.3.2.3: of a non-3GPP node, its kind says the RAT type. Empty for a gNB, where the
    // cell of the UE does.
    std::string rat_type;
    nlohmann::json global_id;          // ADR-0895: TS 29.571 GlobalRanNodeId; null when not known
    std::vector<nlohmann::json> tais;  // ADR-0910, of a gNB: TS 29.571 Tai
    std::vector<nlohmann::json> areas; // ADR-0932: RanNodeInfo
};

std::string hex_of(const BIT_STRING_t& bits) {
    std::string out;
    for (std::size_t i = 0; i < bits.size; ++i) {
        out += fmt::format("{:02x}", bits.buf[i]);
    }
    return out;
}

// TS 38.413 9.3.3.5: digit 2 | digit 1, digit 1 of the MNC or 0xF | digit 3, and the MNC.
nlohmann::json plmn_json(const OCTET_STRING_t& plmn) {
    if (plmn.size != 3) {
        return nullptr;
    }
    const auto digit = [&](int octet, int shift) {
        return static_cast<char>('0' + ((plmn.buf[octet] >> shift) & 0xF));
    };
    std::string mnc{digit(2, 0), digit(2, 4)};
    if ((plmn.buf[1] >> 4) != 0xF) {
        mnc.insert(mnc.begin(), digit(1, 4));
    }
    return {{"mcc", std::string{digit(0, 0), digit(0, 4), digit(1, 0)}}, {"mnc", mnc}};
}

nlohmann::json gnb_global_id(const GlobalGNB_ID_t& id) {
    const auto plmn = plmn_json(id.pLMNIdentity);
    if (plmn.is_null() || id.gNB_ID == nullptr || id.gNB_ID->present != GNB_ID_PR_gNB_ID) {
        return nullptr;
    }
    const auto& bits = id.gNB_ID->choice.gNB_ID;
    return amf::gnb_node_id(plmn.at("mcc").get<std::string>(),
                            plmn.at("mnc").get<std::string>(),
                            {bits.buf, bits.buf + bits.size},
                            bits.size * 8 - static_cast<std::size_t>(bits.bits_unused));
}

// ADR-0910: the answer to a warning message, or a PWS RESTART or FAILURE INDICATION.
bool is_warning_from_gnb(const NGAP_PDU_t& pdu) {
    namespace warning = ::ngap::warning;
    if (pdu.present == NGAP_PDU_PR_initiatingMessage) {
        const auto procedure = pdu.choice.initiatingMessage->procedureCode;
        return procedure == warning::kPwsRestart || procedure == warning::kPwsFailure;
    }
    if (pdu.present == NGAP_PDU_PR_successfulOutcome) {
        const auto procedure = pdu.choice.successfulOutcome->procedureCode;
        return procedure == warning::kWriteReplace || procedure == warning::kPwsCancel;
    }
    return false;
}

// ADR-0980: a message of the procedures InventoryRequest (82) to AIOTSessionReleaseRequest (86).
bool is_aiot(const NGAP_PDU_t& pdu) {
    const auto procedure =
        pdu.present == NGAP_PDU_PR_initiatingMessage   ? pdu.choice.initiatingMessage->procedureCode
        : pdu.present == NGAP_PDU_PR_successfulOutcome ? pdu.choice.successfulOutcome->procedureCode
        : pdu.present == NGAP_PDU_PR_unsuccessfulOutcome
            ? pdu.choice.unsuccessfulOutcome->procedureCode
            : 0;
    return procedure >= 82 && procedure <= 86;
}

// ADR-1096: a message of the broadcast session procedures.
bool is_broadcast_session(const NGAP_PDU_t& pdu) {
    namespace broadcast = ::ngap::broadcast;
    const auto procedure =
        pdu.present == NGAP_PDU_PR_initiatingMessage   ? pdu.choice.initiatingMessage->procedureCode
        : pdu.present == NGAP_PDU_PR_successfulOutcome ? pdu.choice.successfulOutcome->procedureCode
        : pdu.present == NGAP_PDU_PR_unsuccessfulOutcome
            ? pdu.choice.unsuccessfulOutcome->procedureCode
            : 0;
    return procedure == broadcast::kSetup || procedure == broadcast::kModification ||
           procedure == broadcast::kRelease || procedure == broadcast::kReleaseRequired;
}

// TS 29.571 Snssai of an S-NSSAI IE; null when it is none.
nlohmann::json snssai_json(const S_NSSAI_t* slice) {
    if (slice == nullptr || slice->sST.size != 1) {
        return nullptr;
    }
    nlohmann::json out{{"sst", slice->sST.buf[0]}};
    if (slice->sD != nullptr) {
        out["sd"] = "";
        for (std::size_t octet = 0; octet < slice->sD->size; ++octet) {
            out["sd"].get_ref<std::string&>() += fmt::format("{:02x}", slice->sD->buf[octet]);
        }
    }
    return out;
}

// ADR-0910, ADR-0932: {"tai": Tai, "slices": [Snssai]} for each tracking area and PLMN of the
// Supported TA List.
std::vector<nlohmann::json> supported_areas(const InitiatingMessage_t& msg) {
    std::vector<nlohmann::json> out;
    const auto* ie = ::ngap::find_ie(msg.value.choice.NGSetupRequest.protocolIEs, 102);
    const std::shared_ptr<SupportedTAList_t> list(
        ie == nullptr ? nullptr
                      : static_cast<SupportedTAList_t*>(
                            ::ngap::decode_ie_value(&asn_DEF_SupportedTAList, *ie)),
        [](SupportedTAList_t* p) {
            if (p != nullptr) {
                ASN_STRUCT_FREE(asn_DEF_SupportedTAList, p);
            }
        });
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        const auto& area = *list->list.array[i];
        std::string tac;
        for (std::size_t octet = 0; octet < area.tAC.size; ++octet) {
            tac += fmt::format("{:02x}", area.tAC.buf[octet]);
        }
        for (int k = 0; area.broadcastPLMNList != nullptr && k < area.broadcastPLMNList->list.count;
             ++k) {
            const auto& network = *area.broadcastPLMNList->list.array[k];
            auto slices = nlohmann::json::array();
            for (int n = 0; network.tAISliceSupportList != nullptr &&
                            n < network.tAISliceSupportList->list.count;
                 ++n) {
                if (auto slice = snssai_json(network.tAISliceSupportList->list.array[n]->s_NSSAI);
                    !slice.is_null()) {
                    slices.push_back(std::move(slice));
                }
            }
            out.push_back({{"tai", {{"plmnId", plmn_json(network.pLMNIdentity)}, {"tac", tac}}},
                           {"slices", std::move(slices)}});
        }
    }
    return out;
}

// nullopt for a node that is neither a gNB nor an N3IWF nor a TNGF: an ng-eNB, a TWIF or a W-AGF.
std::optional<RanNode> ran_node_of(const InitiatingMessage_t& msg) {
    const auto& container = msg.value.choice.NGSetupRequest.protocolIEs;
    const auto* id_ie = ::ngap::find_ie(container, 27 /* id-GlobalRANNodeID */);
    if (id_ie == nullptr) {
        spdlog::warn("amf-ngap: NGSetupRequest missing mandatory GlobalRANNodeID IE");
        return std::nullopt;
    }
    const std::shared_ptr<GlobalRANNodeID_t> id(
        static_cast<GlobalRANNodeID_t*>(::ngap::decode_ie_value(&asn_DEF_GlobalRANNodeID, *id_ie)),
        [](GlobalRANNodeID_t* p) {
            if (p != nullptr) {
                ASN_STRUCT_FREE(asn_DEF_GlobalRANNodeID, p);
            }
        });
    if (id == nullptr) {
        spdlog::warn("amf-ngap: NGSetupRequest's GlobalRANNodeID failed to PER-decode");
        return std::nullopt;
    }
    RanNode node;
    if (id->present == GlobalRANNodeID_PR_globalGNB_ID) {
        node.gnb_id = ::ngap::encode_value(&asn_DEF_GlobalGNB_ID, id->choice.globalGNB_ID);
        if (node.gnb_id->empty()) {
            spdlog::warn("amf-ngap: failed to re-encode GlobalGNB-ID as a registry key");
            return std::nullopt;
        }
        node.global_id = gnb_global_id(*id->choice.globalGNB_ID);
        node.areas = supported_areas(msg);
        for (const auto& area : node.areas) {
            node.tais.push_back(area.at("tai"));
        }
        return node;
    }
    if (id->present == GlobalRANNodeID_PR_globalN3IWF_ID &&
        id->choice.globalN3IWF_ID->n3IWF_ID != nullptr &&
        id->choice.globalN3IWF_ID->n3IWF_ID->present == N3IWF_ID_PR_n3IWF_ID) {
        node.access = amf::Access::NonThreeGpp;
        node.rat_type = "WLAN"; // TS 29.571 has one name for untrusted access
        node.n3iwf_id = hex_of(id->choice.globalN3IWF_ID->n3IWF_ID->choice.n3IWF_ID);
        node.global_id = {{"plmnId", plmn_json(id->choice.globalN3IWF_ID->pLMNIdentity)},
                          {"n3IwfId", node.n3iwf_id}};
        spdlog::info("amf-ngap: N3IWF {}: untrusted non-3GPP access", node.n3iwf_id);
        return node;
    }
    // ADR-0886: the TNGF is one of the later additions to the CHOICE.
    if (id->present == GlobalRANNodeID_PR_choice_Extensions &&
        id->choice.choice_Extensions != nullptr &&
        id->choice.choice_Extensions->value.present ==
            GlobalRANNodeID_ExtIEs__value_PR_GlobalTNGF_ID) {
        const auto& tngf = id->choice.choice_Extensions->value.choice.GlobalTNGF_ID;
        node.access = amf::Access::NonThreeGpp;
        node.rat_type = "TRUSTED_N3GA";
        if (tngf.tNGF_ID != nullptr && tngf.tNGF_ID->present == TNGF_ID_PR_tNGF_ID) {
            node.global_id = {{"plmnId", plmn_json(tngf.pLMNIdentity)},
                              {"tngfId", hex_of(tngf.tNGF_ID->choice.tNGF_ID)}};
        }
        spdlog::info("amf-ngap: TNGF {}: trusted non-3GPP access",
                     tngf.tNGF_ID != nullptr && tngf.tNGF_ID->present == TNGF_ID_PR_tNGF_ID
                         ? hex_of(tngf.tNGF_ID->choice.tNGF_ID)
                         : "?");
        return node;
    }
    spdlog::warn("amf-ngap: NGSetupRequest from a RAN node that is neither a gNB, an N3IWF nor a "
                 "TNGF (present={})",
                 static_cast<int>(id->present));
    return std::nullopt;
}

// The NGSetupResponse is sent whatever the node is; of an unknown one the UEs are treated as on
// 3GPP access, as before.
std::optional<RanNode> handle_ng_setup_request(ngap_core::SctpSocket& assoc,
                                               const Nssai& supported_slices,
                                               const std::string& amf_name,
                                               const InitiatingMessage_t& msg) {
    spdlog::info("amf-ngap: received NGSetupRequest, sending NGSetupResponse");
    auto node = ran_node_of(msg);

    NGSetupResponse_t response = build_ng_setup_response(supported_slices, amf_name);
    NGAP_PDU_t pdu = wrap_successful_outcome_ng_setup(response);
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);

    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode NGSetupResponse");
        return std::nullopt;
    }
    {
        std::string hex;
        for (auto b : bytes) {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%02x", b);
            hex += buf;
        }
        spdlog::info("amf-ngap: NGSetupResponse hex: {}", hex);
    }
    assoc.send(bytes);
    spdlog::info("amf-ngap: sent NGSetupResponse ({} bytes)", bytes.size());
    return node;
}

NGAP_PDU_t wrap_initiating_downlink_nas_transport(DownlinkNASTransport_t msg) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = 4 /* id-DownlinkNASTransport */;
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_DownlinkNASTransport;
    pdu.choice.initiatingMessage->value.choice.DownlinkNASTransport = msg;
    return pdu;
}

// Shared DownlinkNASTransport send path -- Stage 2's AuthenticationRequest and Stage 4's
// SecurityModeCommand both just wrap a NAS-PDU byte string with the same two UE identifiers and
// send it, previously duplicated inline (see this function's call sites).
void send_downlink_nas_transport(ngap_core::SctpSocket& assoc,
                                 unsigned long amf_ue_id,
                                 unsigned long ran_ue_id,
                                 const std::vector<std::uint8_t>& nas_bytes,
                                 const Nssai& allowed_nssai = {},
                                 const std::string& old_amf = {}) { // ADR-0933
    NAS_PDU_t out_nas_pdu = make_octet_string(nas_bytes.data(), nas_bytes.size());
    AMF_UE_NGAP_ID_t amf_ue_ngap_id{};
    asn_ulong2INTEGER(&amf_ue_ngap_id, amf_ue_id);
    RAN_UE_NGAP_ID_t out_ran_ue_id = ran_ue_id;

    DownlinkNASTransport_t dl{};
    ::ngap::add_ie(dl.protocolIEs,
                   ::ngap::make_ie(10 /* id-AMF-UE-NGAP-ID */,
                                   Criticality_reject,
                                   &asn_DEF_AMF_UE_NGAP_ID,
                                   &amf_ue_ngap_id));
    ::ngap::add_ie(dl.protocolIEs,
                   ::ngap::make_ie(85 /* id-RAN-UE-NGAP-ID */,
                                   Criticality_reject,
                                   &asn_DEF_RAN_UE_NGAP_ID,
                                   &out_ran_ue_id));
    if (!old_amf.empty()) {
        ::ngap::add_ie(dl.protocolIEs, amf::ngap::old_amf_ie(old_amf));
    }
    ::ngap::add_ie(
        dl.protocolIEs,
        ::ngap::make_ie(38 /* id-NAS-PDU */, Criticality_reject, &asn_DEF_NAS_PDU, &out_nas_pdu));
    if (!allowed_nssai.empty()) {
        AllowedNSSAI_t allowed{};
        set_allowed_nssai(allowed, allowed_nssai);
        ::ngap::add_ie(
            dl.protocolIEs,
            ::ngap::make_ie(
                0 /* id-AllowedNSSAI */, Criticality_reject, &asn_DEF_AllowedNSSAI, &allowed));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AllowedNSSAI, &allowed);
    }
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_ue_ngap_id);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NAS_PDU, &out_nas_pdu);

    NGAP_PDU_t pdu = wrap_initiating_downlink_nas_transport(dl);
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);

    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode DownlinkNASTransport");
        return;
    }
    assoc.send(bytes);
}

// ADR-0755: defined with the other N2 relays further down.
void forward_n2_sm_info_to_smf(const PeerEndpoints& peers,
                               sbi_core::http2::Client& smf_client,
                               sbi_core::OAuth2Client& smf_oauth,
                               const std::optional<nlohmann::json>& ctx,
                               const std::string& supi,
                               long pdu_session_id,
                               const std::vector<std::uint8_t>& transfer,
                               const std::string& n2_sm_info_type,
                               const char* step);

namespace {

// nullopt: the UDM gave no answer.
std::optional<SubscribedNssai> subscribed_slices(const PeerEndpoints& peers,
                                                 const std::string& supi) {
    if (peers.slice_subscriptions == nullptr) {
        return SubscribedNssai{
            .defaults = *peers.supported_slices->now(), .others = {}, .needs_authentication = {}};
    }
    auto answer = peers.slice_subscriptions->get(supi);
    if (!answer.has_value()) {
        spdlog::error("amf-ngap: no slice subscription for SUPI {}: {}", supi, answer.error());
        return std::nullopt;
    }
    return std::move(*answer);
}

// ADR-0871: the slices of a registration (TS 23.501 5.15.5.2.1). nullopt: the UDM did not answer.
std::optional<SliceDecision> decide_slices_for(const PeerEndpoints& peers,
                                               const std::string& supi,
                                               const std::optional<Nssai>& requested,
                                               bool ue_can_authenticate,
                                               std::optional<SubscribedNssai> subscribed = {}) {
    if (!subscribed.has_value()) {
        subscribed = subscribed_slices(peers, supi);
    }
    if (!subscribed.has_value()) {
        return std::nullopt;
    }
    auto decision = decide_slices(requested,
                                  *subscribed,
                                  *peers.supported_slices->now(),
                                  ue_can_authenticate && peers.slice_authentication != nullptr);
    spdlog::info("amf-ngap: SUPI {} asks for slices {}, allowed {}, pending {}, rejected {}",
                 supi,
                 requested.has_value() ? to_string(*requested) : "(none named)",
                 to_string(decision.allowed),
                 to_string(decision.pending),
                 to_string(decision.rejected));
    return decision;
}

nlohmann::json tai_json(const li_core::xiri::Tai& tai) {
    std::string tac;
    for (const auto octet : tai.tac) {
        tac += fmt::format("{:02x}", octet);
    }
    return {{"plmnId", {{"mcc", tai.plmn.mcc}, {"mnc", tai.plmn.mnc}}}, {"tac", tac}};
}

// ADR-0755: Nsmf_PDUSession_UpdateSMContext (POST .../sm-contexts/{smContextRef}/modify) with a
// JSON-only SmContextUpdateData.
tl::expected<sbi_core::http2::ClientResponse, std::string>
post_sm_context_update(const PeerEndpoints& peers,
                       sbi_core::http2::Client& smf_client,
                       sbi_core::OAuth2Client& smf_oauth,
                       const std::string& sm_context_ref,
                       const sbi_gen::SmContextUpdateData_Nsmf_PDUSession& update) {
    const auto token = smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        return tl::make_unexpected("no SMF token: " + token.error());
    }
    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = sm_context_uri(peers, sm_context_ref) + "/modify";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = nlohmann::json(update).dump();
    return smf_client.send(http_req);
}

// ADR-0755, TS 23.502 V19.9.0 4.2.3.2 steps 4 and 11: for each PDU session in `requested` (the
// UE's Uplink data status, bit N for PSI N) the SMF is asked for upCnxState ACTIVATING and answers
// with the N2 SM information -- a PDU Session Resource Setup Request Transfer -- for the gNB.
// A session with no SM context here, or that the SMF does not answer with that transfer, stays
// set in not_reactivated (TS 24.501 V19.8.0 9.11.3.42).
struct UserPlaneActivation {
    std::vector<amf::ngap::InitialContextSetupInput::PduSession> sessions;
    std::uint16_t not_reactivated = 0;

    std::vector<std::uint8_t> session_ids() const {
        std::vector<std::uint8_t> out;
        for (const auto& s : sessions) {
            out.push_back(s.pdu_session_id);
        }
        return out;
    }
};

void release_sm_context(const PeerEndpoints& peers,
                        sbi_core::http2::Client& smf_client,
                        sbi_core::OAuth2Client& smf_oauth,
                        const std::string& sm_context_ref,
                        bool i_smf_only = false) { // N38: not at the SMF behind it
    const auto uri = sm_context_uri(peers, sm_context_ref);
    if (peers.session_releases != nullptr) { // ADR-0962: sent again when there is no answer
        peers.session_releases->begin(uri, i_smf_only);
    }
    const auto answer = send_sm_context_release(smf_client, smf_oauth, uri, i_smf_only);
    if (peers.session_releases != nullptr) {
        peers.session_releases->end(uri, answer);
    }
}

// ADR-0962: before the first of these releases is sent, and before the UE's context forgets them.
void note_releases(const PeerEndpoints& peers, const std::vector<std::string>& sm_context_refs) {
    if (peers.session_releases == nullptr) {
        return;
    }
    std::vector<std::string> uris;
    uris.reserve(sm_context_refs.size());
    for (const auto& ref : sm_context_refs) {
        uris.push_back(sm_context_uri(peers, ref));
    }
    peers.session_releases->begin(uris);
}

// ADR-0873, TS 24.501 5.5.1.3.4 and 5.6.1.4: the PDU sessions the UE no longer has are released
// here and at the SMF. Returns those this AMF has, for the Accept: the UE then releases the others,
// such as a session that ended while the UE or the network was away.
std::uint16_t synchronize_pdu_sessions(const PeerEndpoints& peers,
                                       sbi_core::http2::Client& smf_client,
                                       sbi_core::OAuth2Client& smf_oauth,
                                       UeContextStore& ue_contexts,
                                       const std::string& supi,
                                       std::uint16_t ue_status) {
    const auto ctx = ue_contexts.get(supi);
    if (!ctx.has_value() || !ctx->contains("smContextRefs")) {
        return 0;
    }
    std::uint16_t active = 0;
    std::vector<std::pair<std::string, std::string>> gone;
    for (const auto& [psi, ref] : ctx->at("smContextRefs").items()) {
        const auto bit = static_cast<std::uint16_t>(1U << (std::stoul(psi) & 0x0F));
        if ((ue_status & bit) != 0) {
            active |= bit;
        } else {
            gone.emplace_back(psi, ref.get<std::string>());
        }
    }
    for (const auto& [psi, ref] : gone) {
        spdlog::info(
            "amf-ngap: SUPI {} no longer has PDU session {} ({}), releasing it", supi, psi, ref);
    }
    if (!gone.empty()) {
        std::vector<std::string> refs;
        for (const auto& [psi, ref] : gone) {
            refs.push_back(ref);
        }
        note_releases(peers, refs);
        ue_contexts.change(supi, [&gone](nlohmann::json& c) {
            for (const auto& [psi, ref] : gone) {
                c["smContextRefs"].erase(psi);
            }
        });
        for (const auto& [psi, ref] : gone) {
            release_sm_context(peers, smf_client, smf_oauth, ref);
        }
    }
    return active;
}

// The PDU Session Resource Setup Request Transfer in the SMF's answer, an SmContextUpdatedData or
// an SmContextCreatedData; else why there is none.
tl::expected<std::vector<std::uint8_t>, std::string>
setup_transfer_of(const sbi_core::http2::ClientResponse& resp) {
    const auto ct = resp.headers.find("content-type");
    const auto parts = ct == resp.headers.end()
                           ? tl::expected<std::vector<sbi_core::multipart::Part>, std::string>(
                                 tl::unexpect, "no content-type")
                           : sbi_core::multipart::parse_any(ct->second, resp.body);
    if (!parts.has_value() || parts->empty()) {
        return tl::make_unexpected("the answer is not a multipart body with the N2 SM information");
    }
    try {
        const auto data = nlohmann::json::parse(parts->front().body);
        if (!data.contains("n2SmInfo") ||
            data.value("n2SmInfoType", std::string{}) != sbi_gen::N2SmInfoType::PDU_RES_SETUP_REQ) {
            return tl::make_unexpected("the SMF returned no PDU_RES_SETUP_REQ N2 SM information");
        }
        const auto id = data.at("n2SmInfo").at("contentId").get<std::string>();
        for (const auto& part : *parts) {
            if (part.content_id == id && !part.body.empty()) {
                return std::vector<std::uint8_t>(part.body.begin(), part.body.end());
            }
        }
    } catch (const nlohmann::json::exception& e) {
        return tl::make_unexpected(std::string("malformed answer of the SMF: ") + e.what());
    }
    return tl::make_unexpected("the N2 SM information part is missing");
}

tl::expected<std::vector<std::uint8_t>, std::string>
ask_for_user_plane(const PeerEndpoints& peers,
                   sbi_core::http2::Client& smf_client,
                   sbi_core::OAuth2Client& smf_oauth,
                   const std::string& sm_context_ref,
                   amf::Access access) {
    sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
    update.upCnxState = sbi_gen::UpCnxState{};
    update.upCnxState->value = sbi_gen::UpCnxState::ACTIVATING;
    update.anType = sbi_gen::AccessType_CommonData{};
    update.anType->value = amf::sbi_name(access);
    const auto resp = post_sm_context_update(peers, smf_client, smf_oauth, sm_context_ref, update);
    if (!resp.has_value()) {
        return tl::make_unexpected(resp.error());
    }
    if (resp->status != 200) {
        return tl::make_unexpected(fmt::format("SMF answered {}", resp->status));
    }
    return setup_transfer_of(*resp);
}

// N38, TS 23.502 4.23.3 case e and 4.23.4.3: the UE came back in an area that a session's I-SMF
// does not serve. An I-SMF that serves it takes the session over from the old one, which then lets
// go of it. The answers of the new SMFs by PDU session ID; they have the N2 SM information for the
// sessions in `requested`. A session that no SMF takes over stays where it is.
using MovedSessions = std::map<std::uint8_t, sbi_core::http2::ClientResponse>;

MovedSessions move_sessions_to_area(const PeerEndpoints& peers,
                                    sbi_core::http2::Client& smf_client,
                                    sbi_core::OAuth2Client& smf_oauth,
                                    UeContextStore& ue_contexts,
                                    const std::string& supi,
                                    amf::Access access,
                                    const ConcreteProtocolIE_Container* container,
                                    std::uint16_t requested) {
    MovedSessions out;
    const auto ctx = ue_contexts.get(supi);
    if (peers.smf_selector == nullptr || !ctx.has_value() || !ctx->contains("smContextISmfs") ||
        container == nullptr) {
        return out;
    }
    const auto at = user_location_from_ies(container);
    if (!at.has_value() || !at->nr.has_value()) {
        return out;
    }
    const auto tai = tai_json(at->nr->tai);
    for (const auto& [psi, unused] : ctx->at("smContextISmfs").items()) {
        const auto refs = ctx->value("smContextRefs", nlohmann::json::object());
        if (!refs.contains(psi)) {
            continue;
        }
        const auto old_ref = refs.at(psi).get<std::string>();
        const auto snssai = ctx->at("smContextSnssais").at(psi);
        const auto dnn = ctx->at("smContextDnns").at(psi).get<std::string>();
        const auto selected = peers.smf_selector->select(snssai, dnn, tai);
        // Without `anchors` the SMF of the DNN serves this area itself. The I-SMF stays then
        // (disclosed in ADR-0923).
        if (!selected.has_value() || selected->anchors.empty() ||
            std::any_of(selected->smfs.begin(), selected->smfs.end(), [&](const auto& root) {
                return old_ref.compare(0, root.size() + 1, root + "/") == 0;
            })) {
            continue;
        }
        const auto id = static_cast<std::uint8_t>(std::stoul(psi));
        const auto token = smf_oauth.get_bearer_token();
        if (!token.has_value()) {
            spdlog::warn("amf-ngap: no SMF token to move PDU session {}: {}", psi, token.error());
            continue;
        }
        sbi_gen::SmContextCreateData_Nsmf_PDUSession create{};
        create.servingNfId = peers.smf_selector->amf_instance_id();
        create.servingNetwork.mcc = kMcc;
        create.servingNetwork.mnc = kMnc;
        create.anType.value = amf::sbi_name(access);
        create.ratType = amf::nr_rat_type(container);
        create.ueLocation = to_sbi_user_location(*at);
        create.smContextStatusUri =
            amf::peer_uris::sm_context_status_callback(peers.self_base, supi, id);
        create.supi = supi;
        create.pduSessionId = id;
        create.dnn = dnn;
        create.sNssai = snssai.get<sbi_gen::Snssai>();
        create.smContextRef = old_ref;
        create.smfUri = selected->anchors.front() + "/nsmf-pdusession/v1";
        if ((requested & (1U << id)) != 0) {
            create.upCnxState = sbi_gen::UpCnxState{};
            create.upCnxState->value = sbi_gen::UpCnxState::ACTIVATING;
        }
        sbi_core::multipart::Part part;
        part.content_type = "application/json";
        part.body = nlohmann::json(create).dump();
        const auto encoded = sbi_core::multipart::encode({part});
        sbi_core::http2::ClientRequest request;
        request.method = "POST";
        request.url = selected->smfs.front() + amf::ngap::kSmContextsPath;
        request.headers.emplace("content-type", encoded.content_type_header);
        request.headers.emplace("authorization", "Bearer " + *token);
        request.body = encoded.body;
        auto resp = smf_client.send(request);
        const auto location =
            resp.has_value() ? resp->headers.find("location") : decltype(resp->headers.end()){};
        if (!resp.has_value() || resp->status != 201 || location == resp->headers.end()) {
            spdlog::warn("amf-ngap: PDU session {} of SUPI {} stays at its I-SMF, {} did not take "
                         "it over: {}",
                         psi,
                         supi,
                         selected->smfs.front(),
                         resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                          : resp.error());
            if (!resp.has_value()) {
                peers.smf_selector->forget();
            }
            continue;
        }
        const auto slash = location->second.find_last_of('/');
        const auto new_ref = request.url + "/" + location->second.substr(slash + 1);
        ue_contexts.change(
            supi, [&, &psi = psi](nlohmann::json& c) { c["smContextRefs"][psi] = new_ref; });
        release_sm_context(peers, smf_client, smf_oauth, old_ref, /*i_smf_only=*/true);
        spdlog::info("amf-ngap: PDU session {} of SUPI {} moved from {} to {} (N38)",
                     psi,
                     supi,
                     old_ref,
                     new_ref);
        out.emplace(id, std::move(*resp));
    }
    return out;
}

UserPlaneActivation activate_user_planes(const PeerEndpoints& peers,
                                         sbi_core::http2::Client& smf_client,
                                         sbi_core::OAuth2Client& smf_oauth,
                                         UeContextStore& ue_contexts,
                                         const std::string& supi,
                                         amf::Access access,
                                         std::uint16_t requested,
                                         const MovedSessions& moved) {
    UserPlaneActivation out;
    const auto ctx = ue_contexts.get(supi);
    for (std::uint8_t psi = 1; psi <= 15; ++psi) {
        const auto bit = static_cast<std::uint16_t>(1U << psi);
        if ((requested & bit) == 0) {
            continue;
        }
        const auto psi_key = std::to_string(psi);
        if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
            !ctx->at("smContextRefs").contains(psi_key)) {
            spdlog::warn("amf-ngap: SUPI {} asks to re-activate PDU session {}, which has no SM "
                         "context here -- reported as not re-activated",
                         supi,
                         psi);
            out.not_reactivated |= bit;
            continue;
        }
        const auto sm_context_ref = ctx->at("smContextRefs").at(psi_key).get<std::string>();
        auto answer =
            moved.find(psi) != moved.end()
                ? setup_transfer_of(moved.at(psi))
                : ask_for_user_plane(peers, smf_client, smf_oauth, sm_context_ref, access);
        std::vector<std::uint8_t> transfer;
        std::string why;
        if (answer.has_value()) {
            transfer = std::move(*answer);
        } else {
            why = std::move(answer.error());
        }
        if (transfer.empty()) {
            spdlog::warn("amf-ngap: user plane of PDU session {} of SUPI {} not re-activated "
                         "(smContextRef {}): {}",
                         psi,
                         supi,
                         sm_context_ref,
                         why);
            out.not_reactivated |= bit;
            continue;
        }
        amf::ngap::InitialContextSetupInput::PduSession session;
        session.pdu_session_id = psi;
        session.s_nssai =
            recorded_session_slice(ctx, psi_key, peers.supported_slices->now()->front());
        session.setup_request_transfer = std::move(transfer);
        out.sessions.push_back(std::move(session));
        spdlog::info("amf-ngap: SMF returned the N2 SM information to re-activate PDU session {} "
                     "of SUPI {} (TS 23.502 4.2.3.2 step 11)",
                     psi,
                     supi);
    }
    return out;
}

// ADR-0755, TS 23.502 V19.9.0 4.2.6 step 5 (AN release): upCnxState DEACTIVATED for each PDU
// session of the UE. The SMF has the UPF buffer downlink data (steps 6a-7, ADR-0660). Disclosed:
// every PDU session the AMF holds an SM context for, not only those in the release complete's
// "PDU Session Resource List" (id 60), and no NGAP cause is passed on (SmContextUpdateData
// ngApCause).
void deactivate_user_planes(const PeerEndpoints& peers,
                            sbi_core::http2::Client& smf_client,
                            sbi_core::OAuth2Client& smf_oauth,
                            UeContextStore& ue_contexts,
                            const std::string& supi,
                            amf::Access access) {
    const auto ctx = ue_contexts.get(supi);
    if (!ctx.has_value() || !ctx->contains("smContextRefs")) {
        return;
    }
    for (const auto& [psi, ref] : ctx->at("smContextRefs").items()) {
        sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
        update.upCnxState = sbi_gen::UpCnxState{};
        update.upCnxState->value = sbi_gen::UpCnxState::DEACTIVATED;
        update.anType = sbi_gen::AccessType_CommonData{};
        update.anType->value = amf::sbi_name(access);
        const auto sm_context_ref = ref.get<std::string>();
        const auto resp =
            post_sm_context_update(peers, smf_client, smf_oauth, sm_context_ref, update);
        if (!resp.has_value() || resp->status != 200) {
            spdlog::warn("amf-ngap: upCnxState DEACTIVATED for PDU session {} of SUPI {} "
                         "(smContextRef {}) not accepted: {}",
                         psi,
                         supi,
                         sm_context_ref,
                         resp.has_value() ? fmt::format("SMF answered {}", resp->status)
                                          : resp.error());
            continue;
        }
        spdlog::info("amf-ngap: user plane of PDU session {} of SUPI {} deactivated on AN release "
                     "(TS 23.502 4.2.6 step 5)",
                     psi,
                     supi);
    }
}

// ADR-0884: what of the NAS answer goes into the INITIAL CONTEXT SETUP REQUEST: to a gNB all of
// it, to an N3IWF nothing; it is kept until the N3IWF has answered.
std::vector<std::uint8_t> nas_for_context_setup(UeAuthState& auth_state,
                                                const std::vector<std::uint8_t>& nas) {
    if (auth_state.access == amf::Access::ThreeGpp) {
        return nas;
    }
    auth_state.nas_after_context_setup = nas;
    return {};
}

// ADR-0909, TS 23.501 5.4.4.1a: the ID in place of the capabilities for gNBs that can use it. With
// neither, the gNB asks the UE.
void add_radio(amf::ngap::InitialContextSetupInput& ics,
               const PeerEndpoints& peers,
               const amf::UeRadio& radio) {
    if (peers.radio_capabilities != nullptr && peers.radio_capabilities->settings().id_to_gnb &&
        !radio.id.empty()) {
        ics.radio_capability_id = tbcd_core::radio_capability_id::pack(radio.id);
    } else {
        ics.radio_capability = radio.capability.all;
    }
}

amf::UeRadio stored_radio(UeContextStore& ue_contexts, const std::string& supi) {
    const auto context = ue_contexts.get(supi);
    return context.has_value() && context->contains("radio")
               ? amf::radio_from_json(context->at("radio"))
               : amf::UeRadio{};
}
// ADR-0917, ADR-0921: what the PCF says of the UE at the gNB.
struct RadioPolicy {
    std::optional<long> rfsp;
    std::optional<amf::AccessTime> time;
    amf::V2xForGnb v2x;
};
RadioPolicy stored_policy(UeContextStore& ue_contexts, const std::string& supi) {
    const auto context = ue_contexts.get(supi);
    return context.has_value() ? RadioPolicy{.rfsp = amf::rfsp_of(*context),
                                             .time = amf::access_time_of(*context),
                                             .v2x = amf::v2x_of(*context)}
                               : RadioPolicy{};
}
void store_radio(UeContextStore& ue_contexts, const UeAuthState& ue) {
    ue_contexts.change(ue.supi, [&](nlohmann::json& c) { c["radio"] = amf::to_json(ue.radio); });
}

// The Type Allocation Code, the first eight digits of an IMEI (TS 23.003 6.2); empty: not known.
std::string tac_of(const std::optional<std::string>& pei) {
    for (const std::string_view prefix : {"imeisv-", "imei-"}) {
        if (pei.has_value() && pei->starts_with(prefix) && pei->size() >= prefix.size() + 8) {
            return pei->substr(prefix.size(), 8);
        }
    }
    return {};
}

// TS 23.287 6.5.2: the V2xContext of a UE that can use PC5; empty when it is not authorized,
// nothing without an answer of the UDM.
std::optional<nlohmann::json>
v2x_subscribed(const PeerEndpoints& peers, const std::string& supi, const amf::Pc5Radio& radio) {
    if ((!radio.lte && !radio.nr) || peers.slice_subscriptions == nullptr) {
        return nlohmann::json::object();
    }
    const auto subscription = peers.slice_subscriptions->v2x(supi);
    if (!subscription.has_value()) {
        spdlog::warn("amf-ngap: no V2X subscription of SUPI {}: {}", supi, subscription.error());
        return std::nullopt;
    }
    auto out = amf::v2x_context(*subscription, radio);
    spdlog::info(
        "amf-ngap: SUPI {} is {}authorized for V2X over PC5", supi, out.empty() ? "not " : "");
    return out;
}

// What a REGISTRATION REQUEST changes, and what its Accept says of it.
struct RadioInRequest {
    bool initial = false, update_needed = false, racs = false;
    std::string id;
};
void radio_at_registration(const PeerEndpoints& peers,
                           UeContextStore& ue_contexts,
                           UeAuthState& ue,
                           const RadioInRequest& request,
                           amf::nas::RegistrationAcceptExtras& accept) {
    using Known = amf::RadioCapabilities::Known;
    ue.radio = request.initial || request.update_needed ? amf::UeRadio{}
                                                        : stored_radio(ue_contexts, ue.supi);
    ue.radio.racs = request.racs;
    auto* ucmf = request.racs ? peers.radio_capabilities.get() : nullptr;
    if (ucmf == nullptr) {
        ue.radio.id.clear();
    } else {
        const bool new_id = !request.id.empty() && request.id != ue.radio.id;
        auto& radio = ue.radio;
        if (new_id) {
            radio = {.capability = {}, .racs = true, .id = request.id, .id_told = true};
        }
        const bool by_network = tbcd_core::radio_capability_id::by_network(radio.id);
        if (by_network && ucmf->manufacturers_only(tac_of(ue.pei))) {
            accept.delete_radio_capability_ids = true;
        } else if (new_id) {
            const auto found = ucmf->resolve(radio.id);
            radio.capability = found.capability;
            if (found.known == Known::NobodySays) {
                radio.id.clear(); // the gNB asks the UE
            } else if (found.known == Known::No) {
                accept.delete_radio_capability_ids = by_network;
                radio.id.clear();
            }
        } else if (by_network && !radio.id_told) {
            accept.radio_capability_id = radio.id;
            radio.id_told = true; // or there is no REGISTRATION COMPLETE
        }
        if (accept.delete_radio_capability_ids) {
            radio = {.capability = {}, .racs = true, .id = {}, .id_told = false};
        }
    }
    store_radio(ue_contexts, ue);
}

// The CONFIGURATION UPDATE COMMAND with the ID, once the UE is registered. When the UE does not
// answer, the next REGISTRATION ACCEPT has the ID.
void tell_radio_id(NgapUeRegistry& ue_ngap_registry, UeAuthState& ue) {
    if (ue.radio_id_sent || ue.radio.id_told ||
        !tbcd_core::radio_capability_id::by_network(ue.radio.id)) {
        return;
    }
    ue.radio_id_sent =
        ue_ngap_registry.send_nas(ue.supi,
                                  static_cast<std::uint32_t>(ue.amf_ue_id),
                                  amf::nas::configuration_update_command(ue.radio.id));
}

// UE RADIO CAPABILITY INFO INDICATION.
void handle_radio_capability_info(const PeerEndpoints& peers,
                                  UeContextStore& ue_contexts,
                                  NgapUeRegistry& ue_ngap_registry,
                                  UeAuthState& ue,
                                  const std::vector<std::uint8_t>& pdu) {
    const auto info = amf::ngap::decode_radio_capability_info_indication(pdu);
    if (!info.has_value() || !ue_contexts.get(ue.supi).has_value()) {
        spdlog::warn("amf-ngap: a UE RADIO CAPABILITY INFO INDICATION without capabilities, or of "
                     "a UE that is not registered, ignoring");
        return;
    }
    const auto old_id = ue.radio.id;
    ue.radio.capability = *info;
    ue.radio.id.clear();
    const auto tac = tac_of(ue.pei);
    if (peers.radio_capabilities != nullptr && ue.radio.racs && !tac.empty() &&
        !peers.radio_capabilities->manufacturers_only(tac)) {
        ue.radio.id = peers.radio_capabilities->assign(tac, *info);
    }
    if (ue.radio.id != old_id) {
        ue.radio.id_told = false;
        ue.radio_id_sent = false;
    }
    store_radio(ue_contexts, ue);
    spdlog::info("amf-ngap: SUPI {} has radio capabilities of {} octets{}",
                 ue.supi,
                 info->all.size(),
                 ue.radio.id.empty() ? "" : ", ID " + ue.radio.id);
    tell_radio_id(ue_ngap_registry, ue);
}

// UE RADIO CAPABILITY ID MAPPING REQUEST. There is no message for "not known" (TS 38.413 8.14.3).
void handle_radio_capability_id_mapping(const PeerEndpoints& peers,
                                        ngap_core::SctpSocket& assoc,
                                        const std::vector<std::uint8_t>& pdu) {
    const auto id = amf::ngap::decode_radio_capability_id_mapping_request(pdu);
    if (peers.radio_capabilities == nullptr || !id.has_value() || id->empty()) {
        spdlog::warn("amf-ngap: a UE RADIO CAPABILITY ID MAPPING REQUEST without a usable ID, or "
                     "radio_capability_ids is off, ignoring");
        return;
    }
    const auto found = peers.radio_capabilities->resolve(*id);
    if (!found.capability.all.empty()) {
        assoc.send(
            amf::ngap::encode_radio_capability_id_mapping_response(*id, found.capability.all));
    }
}

// ADR-0754, ADR-0755: the INITIAL CONTEXT SETUP REQUEST that carries the NAS answer to a UE that
// reconnects with its stored security context (a SERVICE ACCEPT, or the REGISTRATION ACCEPT of a
// registration update), with the PDU sessions whose user plane is re-activated. KgNB from the
// KAMF and the uplink NAS COUNT of the message that made the UE CM-CONNECTED (TS 33.501 V19.7.0
// 6.8.1.2.2: no NAS SMC ran). Empty when the UE security capability does not map onto NGAP.
std::vector<std::uint8_t> encode_reconnect_initial_context_setup(
    std::uint32_t amf_ue_id,
    std::uint32_t ran_ue_id,
    std::uint8_t amf_region_id,
    std::uint16_t amf_set_id,
    std::uint8_t amf_pointer,
    const std::vector<std::uint8_t>& ue_security_capability,
    const aka_crypto::Kamf& kamf,
    amf::Access access,
    std::uint32_t uplink_count,
    std::vector<std::uint8_t> nas_pdu,
    std::vector<amf::ngap::InitialContextSetupInput::PduSession> pdu_sessions,
    const Nssai& allowed_nssai,
    const PeerEndpoints& peers,
    const amf::UeRadio& radio,
    const RadioPolicy& policy) {
    const auto security_caps = amf::ngap::ngap_security_capabilities(ue_security_capability);
    if (!security_caps.has_value() || allowed_nssai.empty()) { // TS 38.413 9.3.1.31: one to eight
        return {};
    }
    amf::ngap::InitialContextSetupInput ics;
    ics.amf_ue_id = amf_ue_id;
    ics.ran_ue_id = ran_ue_id;
    encode_plmn_identity(kMcc, kMnc, ics.plmn.data());
    ics.amf_region_id = amf_region_id;
    ics.amf_set_id = amf_set_id;
    ics.amf_pointer = amf_pointer;
    ics.allowed_nssai = allowed_nssai;
    ics.security_capabilities = *security_caps;
    ics.kgnb = aka_crypto::derive_kgnb(kamf, uplink_count, static_cast<std::uint8_t>(access));
    ics.nas_pdu = std::move(nas_pdu);
    ics.pdu_sessions = std::move(pdu_sessions);
    add_radio(ics, peers, radio);
    ics.rfsp = policy.rfsp;
    ics.time = policy.time;
    ics.v2x = policy.v2x;
    return amf::ngap::encode_initial_context_setup_request(ics);
}

} // namespace

// ADR-0665: TS 38.413 8.3.1.2 / 8.3.1.3, counted in amf_ngap_initial_context_setup_total{result}.
// A FAILURE leaves the UE registered (its NAS answer was in the same message, which the gNB may
// not have delivered) and is logged with its cause. ADR-0755: the PDU sessions the request set up
// go to their SMF -- PDU Session Resource Setup Response Transfer as PDU_RES_SETUP_RSP, an
// Unsuccessful Transfer as PDU_RES_SETUP_FAIL (TS 23.502 V19.9.0 4.2.3.2 step 15).
void handle_initial_context_setup_outcome(const PeerEndpoints& peers,
                                          ngap_core::SctpSocket& assoc,
                                          sbi_core::http2::Client& smf_client,
                                          sbi_core::OAuth2Client& smf_oauth,
                                          UeContextStore& ue_contexts,
                                          UeAuthState& auth_state,
                                          const std::vector<std::uint8_t>& bytes) {
    const auto outcome = amf::ngap::decode_initial_context_setup_outcome(bytes);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: undecodable InitialContextSetup outcome, ignoring");
        return;
    }
    if (g_ics_outcome_hook) {
        g_ics_outcome_hook(outcome->success);
    }
    if (outcome->success) {
        spdlog::info("amf-ngap: InitialContextSetupResponse, AMF-UE-NGAP-ID={} RAN-UE-NGAP-ID={}, "
                     "{} PDU session(s) set up, {} failed",
                     outcome->amf_ue_id,
                     outcome->ran_ue_id,
                     outcome->setup.size(),
                     outcome->failed.size());
    } else {
        spdlog::warn("amf-ngap: InitialContextSetupFailure, AMF-UE-NGAP-ID={} RAN-UE-NGAP-ID={}, "
                     "cause {} -- the UE stays registered with no UE context at the gNB",
                     outcome->amf_ue_id,
                     outcome->ran_ue_id,
                     outcome->cause);
    }
    if (const auto nas = std::exchange(auth_state.nas_after_context_setup, {});
        outcome->success && !nas.empty()) {
        send_downlink_nas_transport(assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, nas);
    }
    if (outcome->setup.empty() && outcome->failed.empty()) {
        return;
    }
    if (auth_state.supi.empty() ||
        static_cast<unsigned long>(outcome->amf_ue_id) != auth_state.amf_ue_id) {
        spdlog::warn("amf-ngap: InitialContextSetup outcome for AMF-UE-NGAP-ID={} does not match "
                     "this UE context, its PDU session results are not relayed",
                     outcome->amf_ue_id);
        return;
    }
    const auto ctx = ue_contexts.get(auth_state.supi);
    for (const auto& item : outcome->setup) {
        forward_n2_sm_info_to_smf(peers,
                                  smf_client,
                                  smf_oauth,
                                  ctx,
                                  auth_state.supi,
                                  item.pdu_session_id,
                                  item.transfer,
                                  sbi_gen::N2SmInfoType::PDU_RES_SETUP_RSP,
                                  "4.2.3.2 step 15");
    }
    for (const auto& item : outcome->failed) {
        forward_n2_sm_info_to_smf(peers,
                                  smf_client,
                                  smf_oauth,
                                  ctx,
                                  auth_state.supi,
                                  item.pdu_session_id,
                                  item.transfer,
                                  sbi_gen::N2SmInfoType::PDU_RES_SETUP_FAIL,
                                  "4.2.3.2 step 15");
    }
}

// TS 24.501 5.4.1.2.3A.1: a UE that named itself with its SUCI and is not authenticated.
void reject_authentication(ngap_core::SctpSocket& assoc,
                           UeAuthState& auth_state,
                           const std::vector<std::uint8_t>& eap_failure) {
    spdlog::warn("amf-ngap: AUTHENTICATION REJECT for {}", auth_state.supi);
    auth_state.confirmation_path.clear();
    send_downlink_nas_transport(assoc,
                                auth_state.amf_ue_id,
                                auth_state.ran_ue_id,
                                amf::nas::encode_authentication_reject(eap_failure));
}

// ADR-0908, TS 24.501 5.4.1.2.4.2. `eap`: base64, as the AUSF gave it.
bool send_eap_request(ngap_core::SctpSocket& assoc,
                      const UeAuthState& auth_state,
                      const std::string& eap) {
    const auto packet = aka_crypto::eap::base64_decode(eap);
    if (!packet.has_value() || packet->size() < 4 || packet->size() > 1500) {
        spdlog::error("amf-ngap: AUSF's EAP message for {} cannot be used", auth_state.supi);
        return false;
    }
    send_downlink_nas_transport(assoc,
                                auth_state.amf_ue_id,
                                auth_state.ran_ue_id,
                                amf::nas::encode_authentication_request(*packet, auth_state.ngksi));
    spdlog::info("amf-ngap: AUTHENTICATION REQUEST with an EAP message for {}, AMF-UE-NGAP-ID={}",
                 auth_state.supi,
                 auth_state.amf_ue_id);
    return true;
}

// Calls real AUSF's Nausf_UEAuthentication (POST .../ue-authentications), optionally carrying
// `resync_info` (TS 33.102 §6.3.3 SQN resynchronisation, ADR-0037 -- set when this call is a
// resync retry after an AuthenticationFailure, nullopt for a first attempt) and, on success,
// sends the resulting NAS AuthenticationRequest to the UE via DownlinkNASTransport. Shared by
// handle_initial_ue_message (the first attempt) and handle_uplink_nas_transport (the resync
// retry) -- the two call sites differ only in resync_info, everything else about initiating
// 5G-AKA is identical. Requires auth_state.supi/amf_ue_id/ran_ue_id already set. Returns false
// (having already logged why) on any failure; auth_state.confirmation_path/last_auth_rand are
// only updated on success.
bool initiate_authentication(
    const PeerEndpoints& peers,
    ngap_core::SctpSocket& assoc,
    sbi_core::http2::Client& ausf_client,
    sbi_core::OAuth2Client& ausf_oauth,
    UeAuthState& auth_state,
    const std::optional<sbi_gen::ResynchronizationInfo_Nudm_UEAU>& resync_info) {
    auto token = ausf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain AUSF bearer token: {}", token.error());
        return false;
    }

    sbi_gen::AuthenticationInfo req{};
    req.supiOrSuci = auth_state.supi;
    req.servingNetworkName = kServingNetworkName;
    req.resynchronizationInfo = resync_info;

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = peers.ausf_base + "/nausf-auth/v1/ue-authentications";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = nlohmann::json(req).dump();

    auto resp = ausf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::error("amf-ngap: AUSF call failed: {}", resp.error());
        return false;
    }
    if (resp->status != 201) {
        spdlog::error("amf-ngap: AUSF returned unexpected status {} for SUPI {}",
                      resp->status,
                      auth_state.supi);
        if (auth_state.supi.starts_with("suci-") && (resp->status == 403 || resp->status == 404)) {
            reject_authentication(assoc, auth_state, {});
        }
        return false;
    }

    sbi_gen::UEAuthenticationCtx ctx;
    try {
        ctx = nlohmann::json::parse(resp->body).get<sbi_gen::UEAuthenticationCtx>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: AUSF returned a malformed UEAuthenticationCtx: {}", e.what());
        return false;
    }
    auth_state.eap = ctx._links.is_object() && ctx._links.contains("eap-session");
    if (auth_state.eap) {
        try {
            auth_state.confirmation_path =
                ctx._links.at("eap-session").at("href").get<std::string>();
            return send_eap_request(assoc, auth_state, ctx.n5gAuthData.get<std::string>());
        } catch (const nlohmann::json::exception& e) {
            spdlog::error("amf-ngap: AUSF's EAP session cannot be read: {}", e.what());
            return false;
        }
    }

    // Stage 3 needs this to confirm the eventual AuthenticationResponse/Failure -- AUSF's own
    // response shape (_links["5g-aka"]["href"], nfs/ausf/src/main.cpp) is the source of truth for
    // the confirmation URL, not reconstructed from the auth context id ourselves.
    try {
        auth_state.confirmation_path = ctx._links.at("5g-aka").at("href").get<std::string>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: AUSF's _links is missing the 5g-aka confirmation href: {}",
                      e.what());
        return false;
    }

    sbi_gen::Av5gAka av;
    try {
        av = ctx.n5gAuthData.get<sbi_gen::Av5gAka>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: AUSF's n5gAuthData is not a valid Av5gAka: {}", e.what());
        return false;
    }
    const auto rand = aka_crypto::from_hex<16>(av.rand);
    const auto autn = aka_crypto::from_hex<16>(av.autn);
    if (!rand.has_value() || !autn.has_value()) {
        spdlog::error("amf-ngap: AUSF returned malformed hex RAND/AUTN");
        return false;
    }
    auth_state.last_auth_rand = *rand; // needed if THIS AuthenticationRequest itself later resyncs

    const std::vector<std::uint8_t> auth_req_nas =
        amf::nas::encode_authentication_request(*rand, *autn, auth_state.ngksi);
    send_downlink_nas_transport(assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, auth_req_nas);
    spdlog::info("amf-ngap: sent DownlinkNASTransport with AuthenticationRequest ({} bytes), "
                 "AMF-UE-NGAP-ID={}{}",
                 auth_req_nas.size(),
                 auth_state.amf_ue_id,
                 resync_info.has_value() ? " (SQN resync retry)" : "");
    return true;
}

// Stage 2 (see docs/DECISIONS.md's staged NGAP/NAS plan): decodes the NAS RegistrationRequest
// carried in InitialUEMessage's NAS-PDU, calls real AUSF's Nausf_UEAuthentication
// (POST .../ue-authentications) with the extracted SUPI, and sends back a real NAS
// AuthenticationRequest (RAND/AUTN from AUSF's 5G-AKA vector) wrapped in DownlinkNASTransport.
// Stage 3 picks up from there (decoding the UE's AuthenticationResponse, confirming with AUSF,
// deriving KAMF) -- not handled here.
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real ServiceRequest handling
// (TS 24.501 §5.6.1) -- a UE reconnecting on a FRESH NG association (this function is only ever
// reached from handle_initial_ue_message, i.e. a NEW association, exactly the real scenario
// ServiceRequest exists for), reusing an EXISTING, persisted NAS security context instead of
// running the full authentication procedure again.
//
// ADR-0755, TS 23.502 V19.9.0 4.2.3.2: the PDU sessions in the UE's Uplink data status get their
// user plane back -- step 4 (UpdateSMContext, upCnxState ACTIVATING), 11 (the SMF's N2 SM
// information), 12 (INITIAL CONTEXT SETUP REQUEST with the PDU Session Resource Setup List and the
// SERVICE ACCEPT, KgNB from this message's uplink NAS COUNT), 15 in
// handle_initial_context_setup_outcome. The SERVICE ACCEPT carries the PDU session reactivation
// result (TS 24.501 V19.8.0 8.2.17.3). Before ADR-0755 the Accept went in a DownlinkNASTransport,
// so the gNB got no UE context and the UE's PDU sessions had no user plane after a reconnect.
void handle_service_request(const PeerEndpoints& peers,
                            ngap_core::SctpSocket& assoc,
                            sbi_core::http2::Client& smf_client,
                            sbi_core::OAuth2Client& smf_oauth,
                            UeContextStore& ue_contexts,
                            UeSecurityContextStore& ue_security_contexts,
                            NgapUeRegistry& ue_ngap_registry,
                            UeAuthState& auth_state,
                            unsigned long ran_ue_id,
                            const std::vector<std::uint8_t>& nas_pdu_bytes,
                            const ConcreteProtocolIE_Container* container,
                            std::uint8_t amf_region_id,
                            std::uint16_t amf_set_id,
                            std::uint8_t amf_pointer) {
    const auto fresh_amf_ue_id = g_next_amf_ue_ngap_id.fetch_add(1);
    auth_state.amf_ue_id = fresh_amf_ue_id; // also for a registration after the reject
    const auto reject_service = [&](const char* why) {
        spdlog::warn("amf-ngap: ServiceRequest rejected with 5GMM cause #9 -- {}", why);
        send_downlink_nas_transport(
            assoc,
            fresh_amf_ue_id,
            ran_ue_id,
            amf::nas::encode_service_reject_plain(
                0x09 /* TS 24.501 9.11.3.2: UE identity cannot be derived by the network */));
    };
    const auto tmsi = amf::nas::peek_service_request_tmsi(nas_pdu_bytes);
    if (!tmsi.has_value()) {
        // TS 24.501 4.4.4.3: a SERVICE REQUEST without a MAC to check, from a UE that has no
        // security context any more, is answered like one that fails the check.
        if (amf::nas::is_plain_service_request(nas_pdu_bytes)) {
            reject_service("it is not integrity protected");
            return;
        }
        spdlog::warn("amf-ngap: InitialUEMessage's NAS-PDU is neither a supported "
                     "RegistrationRequest nor a ServiceRequest, ignoring");
        return;
    }

    const auto ctx = ue_security_contexts.get(*tmsi);
    if (!ctx.has_value()) {
        spdlog::warn("amf-ngap: ServiceRequest for unknown tmsi={:08x} (no persisted security "
                     "context -- unknown UE, or this AMF restarted since it was issued), "
                     "rejecting",
                     *tmsi);
        reject_service("no security context for its 5G-TMSI");
        return;
    }

    const auto knas_int = amf::nas_int_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto knas_enc = amf::nas_enc_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto uplink_count = ue_security_contexts.next_uplink_count(*tmsi);
    const auto info =
        amf::nas::decode_service_request(knas_int, knas_enc, uplink_count, nas_pdu_bytes);
    if (!info.has_value()) {
        spdlog::warn("amf-ngap: NAS-PDU matched ServiceRequest's own envelope shape but failed to "
                     "parse for tmsi={:08x} (SUPI {}), ignoring",
                     *tmsi,
                     ctx->supi);
        return;
    }
    if (!info->mac_valid) {
        spdlog::warn("amf-ngap: ServiceRequest MAC verification FAILED for SUPI {} -- wrong keys, "
                     "a tampered/replayed message, or a NAS COUNT desync",
                     ctx->supi);
        reject_service("the integrity check failed"); // TS 24.501 4.4.4.3; the context stays
        return;
    }
    const auto& service_request = sbi_gen::UeSignallingType::SERVICE_REQUEST;
    note_signalling(ctx->supi, service_request);
    if (ctx->access != auth_state.access) {
        note_signalling(ctx->supi, service_request, /*rejected=*/true);
        reject_service("the UE is registered over the other access");
        return;
    }
    if (info->ngksi != ctx->ngksi) {
        spdlog::warn("amf-ngap: ServiceRequest ngKSI mismatch for SUPI {} (got {}, persisted "
                     "context has {}) -- real TS 24.501 security-context-desync case, rejecting",
                     ctx->supi,
                     info->ngksi,
                     ctx->ngksi);
        note_signalling(ctx->supi, service_request, /*rejected=*/true);
        reject_service("its ngKSI is not that of the stored security context");
        return;
    }

    spdlog::info("amf-ngap: ServiceRequest verified OK for SUPI {} (serviceType={}), CM-IDLE -> "
                 "CM-CONNECTED",
                 ctx->supi,
                 info->service_type);

    auth_state.amf_ue_id = fresh_amf_ue_id;
    auth_state.ran_ue_id = ran_ue_id;
    auth_state.supi = ctx->supi;
    auth_state.allowed_nssai = allowed_nssai_of(*ctx, *peers.supported_slices->now());
    auth_state.pending_nssai = ctx->pending_nssai;
    auth_state.untold_nssai = ctx->untold_nssai;
    auth_state.kgnb_count = info->uplink_count;
    auth_state.sms_allowed = ctx->sms_allowed;
    auth_state.pei = ctx->pei;
    auth_state.radio = stored_radio(ue_contexts, ctx->supi);
    auth_state.knas_int = knas_int;
    auth_state.knas_enc = knas_enc;
    auth_state.kamf = ctx->kamf;
    auth_state.nas_algorithms = ctx->nas_algorithms;
    auth_state.ue_security_capability = ctx->ue_security_capability;

    // ADR-0754: a UE context the gNB has not released yet still counts its downlink messages in
    // the registry; continue from there.
    if (const auto live = ue_ngap_registry.next_downlink_count(ctx->supi)) {
        ue_security_contexts.settle_downlink_count(*tmsi, *live);
    }
    const auto downlink_count = ue_security_contexts.next_downlink_count(*tmsi);

    std::optional<std::uint16_t> active_sessions;
    if (info->pdu_session_status.has_value()) {
        active_sessions = synchronize_pdu_sessions(
            peers, smf_client, smf_oauth, ue_contexts, ctx->supi, *info->pdu_session_status);
    }
    const auto moved = move_sessions_to_area(peers,
                                             smf_client,
                                             smf_oauth,
                                             ue_contexts,
                                             ctx->supi,
                                             ctx->access,
                                             container,
                                             info->uplink_data_status.value_or(0));
    // ADR-0755, steps 4 and 11: the user plane of the PDU sessions with pending uplink data.
    UserPlaneActivation activation;
    if (info->uplink_data_status.has_value() && *info->uplink_data_status != 0) {
        activation = activate_user_planes(peers,
                                          smf_client,
                                          smf_oauth,
                                          ue_contexts,
                                          ctx->supi,
                                          ctx->access,
                                          *info->uplink_data_status,
                                          moved);
    }
    std::optional<std::uint16_t> reactivation_result;
    if (info->uplink_data_status.has_value()) {
        reactivation_result = activation.not_reactivated;
    }
    const auto session_count = activation.sessions.size();
    auto activated = activation.session_ids();
    const auto accept_nas = amf::nas::encode_service_accept(
        knas_int, knas_enc, downlink_count, active_sessions, reactivation_result);
    // Step 12.
    const auto ics_bytes =
        encode_reconnect_initial_context_setup(static_cast<std::uint32_t>(auth_state.amf_ue_id),
                                               static_cast<std::uint32_t>(auth_state.ran_ue_id),
                                               amf_region_id,
                                               amf_set_id,
                                               amf_pointer,
                                               ctx->ue_security_capability,
                                               ctx->kamf,
                                               ctx->access,
                                               info->uplink_count,
                                               nas_for_context_setup(auth_state, accept_nas),
                                               std::move(activation.sessions),
                                               auth_state.allowed_nssai,
                                               peers,
                                               auth_state.radio,
                                               stored_policy(ue_contexts, ctx->supi));
    if (!ics_bytes.empty()) {
        if (ctx->access == amf::Access::ThreeGpp) {
            ue_security_contexts.start_as_keys(*tmsi, ctx->kamf, info->uplink_count);
        }
        assoc.send(ics_bytes);
    } else {
        activated.clear();
        auth_state.context_setup_due = auth_state.allowed_nssai.empty();
        send_downlink_nas_transport(assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, accept_nas);
    }
    spdlog::info("amf-ngap: sent ServiceAccept ({} bytes) in {}, {} PDU session(s) to set up, "
                 "AMF-UE-NGAP-ID={}",
                 accept_nas.size(),
                 ics_bytes.empty() ? "DownlinkNASTransport" : "InitialContextSetupRequest",
                 ics_bytes.empty() ? 0 : session_count,
                 auth_state.amf_ue_id);

    // Re-register this UE's now-live (new) association -- the old one's own registry entry is
    // long gone (unregister_ue fires when an association's socket closes, see handle_association's
    // own disconnect path), so without this a UE that reconnects via ServiceRequest would be
    // silently invisible to any later Namf_Communication N1N2MessageTransfer call, same real
    // mechanism the original registration flow's own registry entry exists for (ADR-0038).
    ue_ngap_registry.register_ue(
        auth_state.supi,
        NgapUeRegistry::Entry{&assoc,
                              static_cast<std::uint32_t>(auth_state.amf_ue_id),
                              static_cast<std::uint32_t>(auth_state.ran_ue_id),
                              knas_int,
                              knas_enc,
                              downlink_count + 1,
                              *tmsi});

    auth_state.phase = UeAuthState::Phase::Done;
    // ADR-0656: a Service Request ends any paging of this UE (T3513 stopped, TS 24.501 5.6.2.2.1)
    // and the stored N1/N2 information goes out on the new association.
    deliver_paged_transfer(ue_ngap_registry, auth_state.supi, activated);
    // ADR-0393: tmsi, so a Deregistration on this reconnected association can still clean up the
    // persisted stores. next_uplink_count is this SAME store's pre-increment return -- the atomic
    // increment already happened, so the store's own current value is exactly uplink_count + 1,
    // the count this association's next secured uplink message (a Deregistration, if one comes)
    // must verify against. guti is deliberately NOT reconstructed here (UeSecurityContext does not
    // persist GUTI components) -- disclosed: a Deregistration immediately following a
    // ServiceRequest reconnect still runs its real NAS/NGAP/SMF-release procedure correctly, it
    // just reports no gUTI in its own LI xIRIs (SUPI is still present).
    auth_state.tmsi = *tmsi;
    // ADR-0749: the COUNT estimated from the message's sequence number (TS 24.501 4.4.3.1), which
    // is ahead of the store's when the UE sent uplink messages the store never counted.
    auth_state.next_uplink_count = info->uplink_count + 1;
    if (info->uplink_count != uplink_count) {
        ue_security_contexts.advance_uplink_count(*tmsi, info->uplink_count + 1);
    }
}

struct PeerClients {
    sbi_core::http2::Client& smf;
    sbi_core::OAuth2Client& smf_oauth;
    sbi_core::http2::Client& pcf;
    sbi_core::OAuth2Client& pcf_oauth;
    sbi_core::http2::Client& nsacf;
    sbi_core::OAuth2Client& nsacf_oauth;
    sbi_core::http2::Client& smsf;
    sbi_core::OAuth2Client& smsf_oauth;
};

// What a registration update needs of the SMSF and the NSACF.
struct SmsAtSmsf {
    // True when SMS over NAS may be allowed.
    std::function<bool(const std::string& supi, amf::Access access, const std::string& rat_type)>
        activate;
    std::function<void(const std::string& supi)> deactivate;
    // ADR-0903: a place in the slice at the NSACF; false when it has none left.
    std::function<bool(const std::string& supi, amf::Access access, const SNssaiBytes& slice)>
        admit;
};

// ADR-0895: TS 32.256 5.2.2.2, after the REGISTRATION ACCEPT and after a deregistration.
void charge_registration(const PeerEndpoints& peers,
                         const char* message_type,
                         const UeAuthState& ue,
                         const ConcreteProtocolIE_Container* container,
                         const std::optional<Nssai>& requested = std::nullopt) {
    if (peers.registration_charging == nullptr) {
        return;
    }
    amf::RegistrationEvent event;
    event.message_type = message_type;
    event.supi = ue.supi;
    event.pei = ue.pei;
    event.rat_type = ue.rat_type; // of the UE, once its cell is known
    event.ran_node_id = ue.ran_node_id;
    event.amf_ue_ngap_id = ue.amf_ue_id;
    event.ran_ue_ngap_id = ue.ran_ue_id;
    event.sms_allowed = ue.sms_allowed;
    for (const auto& slice : requested.value_or(Nssai{})) {
        event.requested_nssai.push_back(to_json(slice));
    }
    for (const auto& slice : ue.allowed_nssai) {
        event.allowed_nssai.push_back(to_json(slice));
    }
    if (const auto at = user_location_from_ies(container)) {
        if (at->nr.has_value()) {
            event.rat_type = ue.nr_rat;
            event.location = to_sbi_user_location(*at);
        } else if (at->eutra.has_value()) {
            event.rat_type = "EUTRA";
        }
    } else if (const auto n3ga = amf::n3ga_location_from_ies(container, ue.n3iwf_id)) {
        event.location = *n3ga;
    }
    peers.registration_charging->report(event);
}

nlohmann::json registration_nssai(const Nssai& slices) {
    auto out = nlohmann::json::array();
    for (const auto& slice : slices) {
        nlohmann::json entry{{"sst", slice.sst}};
        if (slice.sd.has_value()) {
            entry["sd"] = *slice.sd;
        }
        out.push_back(entry);
    }
    return out;
}

// ADR-0896: "registration" of a UE context, what is needed to end a registration when no
// connection knows of it any more.
nlohmann::json registration_json(const UeAuthState& ue, const std::string& registration_id) {
    nlohmann::json out{{"id", registration_id},
                       {"access", amf::sbi_name(ue.access)},
                       {"amfUeNgapId", ue.amf_ue_id},
                       {"nssai", registration_nssai(ue.allowed_nssai)},
                       {"smsAllowed", ue.sms_allowed},
                       {amf::kNrRatType, ue.nr_rat}};
    if (ue.tmsi.has_value()) {
        out["tmsi"] = *ue.tmsi;
    }
    return out;
}

void tell_old_amf(const PeerEndpoints& peers,
                  const std::string& ue_uri,
                  bool transferred,
                  const std::vector<std::uint8_t>& released) {
    if (peers.old_amf != nullptr) {
        peers.old_amf->update_status(ue_uri, transferred, released);
    }
}

// ADR-0903, TS 23.502 4.2.2.2.2 steps 10, 14a and 17: a UE that has proved itself is this AMF's
// now, with its PDU sessions. False when no slice of it has a place here, or the UDM refuses it.
// `context` keeps the slices it has a place in here.
bool take_over_from_old_amf(const PeerEndpoints& peers,
                            sbi_core::http2::Client& smf_client,
                            sbi_core::OAuth2Client& smf_oauth,
                            UeContextStore& ue_contexts,
                            const SmsAtSmsf& services,
                            const amf::OldAmf::Answer& from,
                            std::uint32_t tmsi,
                            unsigned long amf_ue_id,
                            const UeAuthState& connection,
                            const nlohmann::json& v2x,
                            amf::UeSecurityContext& context) {
    const auto& supi = context.supi;
    const auto supported = peers.supported_slices->now();
    std::erase_if(context.allowed_nssai, [&](const SNssaiBytes& slice) {
        return std::ranges::find(*supported, slice) == supported->end() ||
               !services.admit(supi, context.access, slice);
    });
    if (context.allowed_nssai.empty()) {
        tell_old_amf(peers, from.ue_uri, /*transferred=*/false, {});
        return false;
    }
    auto sessions = from.ue.sessions;
    std::vector<std::uint8_t> lost;
    const auto refs = sessions.value("smContextRefs", nlohmann::json::object());
    for (const auto& [psi, ref] : refs.items()) {
        const auto& slice = sessions.at("smContextSnssais").at(psi);
        if (std::ranges::none_of(context.allowed_nssai,
                                 [&](const auto& have) { return to_json(have) == slice; })) {
            lost.push_back(static_cast<std::uint8_t>(std::stoi(psi)));
            sessions["smContextRefs"].erase(psi);
        }
    }
    tell_old_amf(peers, from.ue_uri, /*transferred=*/true, lost);

    const auto registration_id = sbi_core::generate_uuid_v4();
    UeAuthState known;
    known.access = context.access;
    known.amf_ue_id = amf_ue_id;
    known.nr_rat = connection.nr_rat;
    known.allowed_nssai = context.allowed_nssai;
    known.tmsi = tmsi;
    ue_contexts.change(
        supi,
        [&](nlohmann::json& c) {
            c = sessions;
            c.update(v2x);
            c["registration"] = registration_json(known, registration_id);
        },
        /*create=*/true);
    if (peers.udm_registration != nullptr) {
        amf::UdmRegistrationRequest at_udm;
        at_udm.supi = supi;
        at_udm.access = context.access;
        at_udm.rat_type = connection.known_rat_type();
        at_udm.pei = context.pei;
        at_udm.initial = false;
        at_udm.dereg_callback_uri =
            amf::peer_uris::deregistration_callback(peers.self_base, supi, registration_id);
        if (peers.udm_registration->register_amf(std::move(at_udm)).has_value()) {
            ue_contexts.remove(supi);
            return false;
        }
    }
    const auto kept = sessions.value("smContextRefs", nlohmann::json::object());
    for (const auto& [psi, ref] : kept.items()) {
        sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
        update.smContextStatusUri = amf::peer_uris::sm_context_status_callback(
            peers.self_base, supi, static_cast<std::uint32_t>(std::stoul(psi)));
        const auto resp =
            post_sm_context_update(peers, smf_client, smf_oauth, ref.get<std::string>(), update);
        if (!resp.has_value() || resp->status / 100 != 2) {
            spdlog::warn("amf-ngap: the SMF of PDU session {} of SUPI {} does not know its new "
                         "AMF: {}",
                         psi,
                         supi,
                         resp.has_value() ? std::to_string(resp->status) : resp.error());
        }
    }
    spdlog::info("amf-ngap: SUPI {} comes from another AMF with {} PDU session(s), {} released",
                 supi,
                 kept.size(),
                 lost.size());
    return true;
}

// ADR-0754: the mobility and periodic registration update, same-AMF case (TS 23.502 V19.9.0
// 4.2.2.2.2; TS 24.501 V19.8.0 5.5.1.3). A registered UE sends it, not a SERVICE REQUEST, when its
// current TAI is not in its TAI list or when the lower layers report an RRC connection failure
// (5.5.1.3.2 a), f)) -- the radio link failure case. Before this the AMF decoded only a
// SUCI-identified REGISTRATION REQUEST, so this one fell through to handle_service_request, was
// logged "neither ... ignoring" and never answered, and the UE stayed unreachable.
//
// Steps: 1 (the request, identified by 5G-GUTI, integrity checked with the stored context); 2-5
// do not apply (one AMF, the GUTI is its own); 8 is skipped when the integrity check passes; 9c
// (INITIAL CONTEXT SETUP, KgNB from this message's uplink NAS COUNT, TS 33.501 V19.7.0
// 6.8.1.2.2); 21 (REGISTRATION ACCEPT with a new 5G-GUTI, mandatory for a mobility update and
// "should" for a periodic one, 5.5.1.3.4, plus the TAI list); 22 in
// handle_uplink_nas_transport_registration_update_complete.
//
// ADR-0755: step 17 -- PDU sessions the UE lists in its Uplink data status get their user plane
// back as in a SERVICE REQUEST (activate_user_planes), in the same INITIAL CONTEXT SETUP REQUEST;
// the PDU session reactivation result (9.11.3.42) reports the ones that could not be.
//
// Disclosed: the PDU session status is echoed from the UE, as handle_service_request does. An
// unknown 5G-GUTI or a failed integrity check gets REGISTRATION REJECT #9 (the UE then registers
// afresh with its SUCI) instead of the identification and authentication of 4.4.4.3. An INITIAL
// registration identified by a 5G-GUTI is not handled (it needs the identification procedure).
void handle_guti_registration_request(const PeerEndpoints& peers,
                                      ngap_core::SctpSocket& assoc,
                                      sbi_core::http2::Client& smf_client,
                                      sbi_core::OAuth2Client& smf_oauth,
                                      UeContextStore& ue_contexts,
                                      UeSecurityContextStore& ue_security_contexts,
                                      AmfUeIdIndexStore& amf_ue_id_index,
                                      NgapUeRegistry& ue_ngap_registry,
                                      UeAuthState& auth_state,
                                      unsigned long ran_ue_id,
                                      const std::vector<std::uint8_t>& nas_pdu_bytes,
                                      const amf::nas::GutiRegistrationPeek& peek,
                                      const ConcreteProtocolIE_Container* container,
                                      std::uint8_t amf_region_id,
                                      std::uint16_t amf_set_id,
                                      std::uint8_t amf_pointer,
                                      const SmsAtSmsf& sms_at_smsf,
                                      bool gnb_has_ue_context = false) {
    if (peek.registration_type != amf::nas::kRegistrationTypeMobilityUpdating &&
        peek.registration_type != amf::nas::kRegistrationTypePeriodicUpdating) {
        spdlog::warn("amf-ngap: REGISTRATION REQUEST with a 5G-GUTI and registration type {} -- "
                     "only mobility and periodic registration updating are handled (ADR-0754), "
                     "ignoring",
                     peek.registration_type);
        return;
    }
    // On an existing connection the UE keeps its AMF-UE-NGAP-ID.
    const auto fresh_amf_ue_id =
        auth_state.amf_ue_id != 0 ? auth_state.amf_ue_id : g_next_amf_ue_ngap_id.fetch_add(1);
    auth_state.amf_ue_id = fresh_amf_ue_id;
    const auto reject = [&](const char* why) {
        constexpr std::uint8_t kMmCauseUeIdentityCannotBeDerived = 0x09; // TS 24.501 9.11.3.2
        spdlog::warn("amf-ngap: registration update for 5G-TMSI {:08x} rejected with 5GMM cause "
                     "#9 -- {}",
                     peek.tmsi,
                     why);
        send_downlink_nas_transport(
            assoc,
            fresh_amf_ue_id,
            ran_ue_id,
            amf::nas::encode_registration_reject_plain(kMmCauseUeIdentityCannotBeDerived));
    };

    std::array<std::uint8_t, 3> own_plmn{};
    encode_plmn_identity(kMcc, kMnc, own_plmn.data());
    auto known_tmsi = peek.tmsi;
    std::optional<amf::OldAmf::Answer> from_old_amf;
    const bool own_guti = peek.plmn == own_plmn && peek.amf_region_id == amf_region_id &&
                          peek.amf_set_id == amf_set_id && peek.amf_pointer == amf_pointer;
    if (!own_guti || (peers.context_backup != nullptr && !ue_security_contexts.get(peek.tmsi))) {
        const amf::Guami old_guami{
            kMcc, kMnc, peek.amf_region_id, peek.amf_set_id, peek.amf_pointer};
        std::string why = "the 5G-GUTI was not assigned by this AMF";
        bool ask_udsf = peers.context_backup != nullptr && peek.plmn == own_plmn &&
                        peek.amf_region_id == amf_region_id && peek.amf_set_id == amf_set_id;
        if (!own_guti && peers.old_amf != nullptr && peek.plmn == own_plmn) {
            // ADR-0903, TS 23.502 4.2.2.2.2 steps 4 and 5.
            auto answer =
                peers.old_amf->transfer(old_guami, peek.tmsi, auth_state.access, nas_pdu_bytes);
            if (answer.has_value()) {
                from_old_amf = std::move(*answer);
            } else {
                why = answer.error().why;
                ask_udsf = ask_udsf && !answer.error().refused;
            }
        }
        // ADR-0905, TS 23.501 5.21.2.3: the UE's AMF, one of this set, is gone, or this one lost
        // the UE.
        if (!from_old_amf.has_value() && ask_udsf) {
            auto copy = peers.context_backup->find(amf::ue_context_id(old_guami, peek.tmsi));
            if (copy.has_value()) {
                spdlog::info("amf-ngap: the context of SUPI {} comes from the UDSF",
                             copy->security.supi);
                from_old_amf = amf::OldAmf::Answer{.ue_uri = {}, .ue = std::move(*copy)};
            } else {
                why += "; " + copy.error();
            }
        }
        if (!from_old_amf.has_value()) {
            reject(why.c_str());
            return;
        }
        known_tmsi = ue_security_contexts.allocate_tmsi();
        ue_security_contexts.put(known_tmsi, from_old_amf->ue.security);
    }
    // Until the UE has proved itself here too, its old AMF goes on as before (step 10).
    const auto reject_and_forget = [&](const char* why) {
        reject(why);
        if (from_old_amf.has_value()) {
            ue_security_contexts.remove(known_tmsi);
            tell_old_amf(peers, from_old_amf->ue_uri, /*transferred=*/false, {});
        }
    };
    auto ctx = ue_security_contexts.get(known_tmsi);
    if (!ctx.has_value()) {
        reject("no security context for this 5G-GUTI (unknown UE, or the AMF restarted)");
        return;
    }
    if (ctx->access != auth_state.access) {
        // ADR-0884: a UE has one registration here, over one access. Over the other one it
        // authenticates again, and that registration takes the place of this one.
        reject_and_forget("the UE is registered over the other access");
        return;
    }
    const auto knas_int = amf::nas_int_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto knas_enc = amf::nas_enc_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto uplink_count = ue_security_contexts.next_uplink_count(known_tmsi);
    const auto info =
        amf::nas::decode_guti_registration_request(knas_int, knas_enc, uplink_count, nas_pdu_bytes);
    if (!info.has_value() || !info->mac_valid) {
        reject_and_forget("the integrity check failed");
        return;
    }
    const auto& update = peek.registration_type == amf::nas::kRegistrationTypeMobilityUpdating
                             ? sbi_gen::UeSignallingType::MOBILITY_REGISTRATION
                             : sbi_gen::UeSignallingType::PERIODIC_REGISTRATION;
    note_signalling(ctx->supi, update);
    if (info->cleartext.ngksi != ctx->ngksi) {
        note_signalling(ctx->supi, update, /*rejected=*/true);
        reject_and_forget("its ngKSI does not match the stored security context");
        return;
    }
    if (info->uplink_count != uplink_count) {
        ue_security_contexts.advance_uplink_count(known_tmsi, info->uplink_count + 1);
    }
    spdlog::info("amf-ngap: {} registration update verified for SUPI {} (5G-TMSI {:08x}{})",
                 peek.registration_type == amf::nas::kRegistrationTypeMobilityUpdating ? "mobility"
                                                                                       : "periodic",
                 ctx->supi,
                 known_tmsi,
                 info->nas_message_container_present ? ", NAS message container deciphered" : "");

    // ADR-0998, TS 23.287 6.5.2: what the UE may do over PC5 comes from the UDM, or as the old AMF
    // had it; the PC5 QoS stays until the PCF of this AMF sends it again.
    auto v2x = nlohmann::json::object();
    if (from_old_amf.has_value()) {
        v2x = from_old_amf->ue.v2x;
        const auto had = v2x.value(amf::kV2xContext, nlohmann::json::object());
        // A periodic update has no 5GMM capability.
        auth_state.pc5.lte = info->pc5.lte || had.contains("lteV2xServicesAuth");
        auth_state.pc5.nr = info->pc5.nr || had.contains("nrV2xServicesAuth");
        if (const auto now = v2x_subscribed(peers, ctx->supi, auth_state.pc5)) {
            v2x[amf::kV2xContext] = *now;
        }
        auth_state.v2x = v2x.value(amf::kV2xContext, nlohmann::json::object());
        if (auth_state.v2x.empty()) {
            v2x.clear();
        }
    }
    if (from_old_amf.has_value() && !take_over_from_old_amf(peers,
                                                            smf_client,
                                                            smf_oauth,
                                                            ue_contexts,
                                                            sms_at_smsf,
                                                            *from_old_amf,
                                                            known_tmsi,
                                                            fresh_amf_ue_id,
                                                            auth_state,
                                                            v2x,
                                                            *ctx)) {
        ue_security_contexts.remove(known_tmsi);
        note_signalling(ctx->supi, update, /*rejected=*/true);
        reject("this AMF cannot take it over");
        return;
    }

    // A new 5G-GUTI (5.5.1.3.4). The stored context is copied to it with the next COUNTs; the
    // old one stays until REGISTRATION COMPLETE, so a UE that misses the Accept can retry.
    const auto new_tmsi = ue_security_contexts.allocate_tmsi();
    auth_state.reached_by(new_tmsi);
    if (const auto live = ue_ngap_registry.next_downlink_count(ctx->supi)) {
        ue_security_contexts.settle_downlink_count(known_tmsi, *live);
    }
    const auto downlink_count = ue_security_contexts.next_downlink_count(known_tmsi);
    amf::UeSecurityContext new_ctx = *ctx;
    new_ctx.uplink_count = info->uplink_count + 1;
    new_ctx.downlink_count = downlink_count + 1;
    amf::nas::RegistrationAcceptExtras extras;
    // ADR-0871: the slices the UE has stay allowed, so no session of it loses its slice; those it
    // now asks for are added when it may have them.
    auto& allowed = new_ctx.allowed_nssai;
    allowed = allowed_nssai_of(*ctx, *peers.supported_slices->now());
    auto& pending = new_ctx.pending_nssai;
    const auto has = [](const Nssai& slices, const SNssaiBytes& slice) {
        return std::find(slices.begin(), slices.end(), slice) != slices.end();
    };
    if (info->requested_nssai.has_value()) {
        if (const auto decision = decide_slices_for(
                peers, ctx->supi, info->requested_nssai, info->slice_authentication)) {
            for (const auto& slice : decision->allowed) {
                if (allowed.size() < kMaxAllowedNssai && !has(allowed, slice)) {
                    allowed.push_back(slice);
                }
            }
            for (const auto& slice : decision->pending) {
                if (pending.size() < kMaxAllowedNssai && !has(allowed, slice) &&
                    !has(pending, slice)) {
                    pending.push_back(slice);
                }
            }
            for (const auto& slice : decision->rejected) {
                if (!has(allowed, slice) && !has(pending, slice)) {
                    extras.rejected_nssai.push_back(slice);
                }
            }
            if (!extras.rejected_nssai.empty()) {
                extras.configured_nssai = decision->configured;
            }
        }
        extras.allowed_nssai = allowed;
    }
    // Disclosed: an update of a UE without an aerial subscription is accepted, without UAS
    // services, and not rejected with cause #79 (TS 24.501 5.5.1.3.5).
    if (const auto uuaa = uuaa_at_registration(peers,
                                               ue_contexts,
                                               ctx->supi,
                                               ctx->access,
                                               info->service_level_aa,
                                               allowed,
                                               /*initial=*/false)) {
        extras.service_level_aa = uuaa->for_accept;
    }
    auth_state.look_at_uuaa = true;
    // ADR-0907: this Accept tells the UE what has changed since it was here.
    if (!pending.empty() || !ctx->untold_nssai.empty()) {
        extras.allowed_nssai = allowed;
        std::copy_if(pending.begin(),
                     pending.end(),
                     std::back_inserter(extras.pending_nssai),
                     [&](const auto& slice) { return !has(allowed, slice); });
        extras.not_authorized_nssai = ctx->untold_nssai;
        new_ctx.untold_nssai.clear();
    }
    auth_state.allowed_nssai = allowed;
    auth_state.pending_nssai = pending;
    auth_state.untold_nssai.clear();
    auth_state.ask_slices_after = {};
    if (!gnb_has_ue_context) {
        auth_state.kgnb_count = info->uplink_count;
        auth_state.context_setup_due = allowed.empty();
    }
    // ADR-0890, TS 24.501 5.5.1.3.4: an update that does not ask for SMS ends it.
    new_ctx.sms_allowed =
        info->sms_requested &&
        (ctx->sms_allowed ||
         sms_at_smsf.activate(ctx->supi, ctx->access, auth_state.known_rat_type()));
    if (ctx->sms_allowed && !new_ctx.sms_allowed) {
        sms_at_smsf.deactivate(ctx->supi); // TS 23.502 4.13.3.2
    }
    auth_state.sms_allowed = new_ctx.sms_allowed;
    auth_state.pei = new_ctx.pei;
    ue_security_contexts.put(new_tmsi, new_ctx);
    ue_contexts.change(ctx->supi, [&](nlohmann::json& c) { // ADR-0896
        if (c.contains("registration")) {
            c["registration"]["tmsi"] = new_tmsi;
            c["registration"]["smsAllowed"] = new_ctx.sms_allowed;
            c["registration"][amf::kNrRatType] = auth_state.nr_rat;
            c["registration"]["nssai"] = registration_nssai(allowed);
        }
    });

    const auto tai = paging::nr_tai_from_ies(container);
    if (tai.has_value()) {
        extras.tai = amf::nas::TrackingAreaIdentity{tai->plmn, tai->tac};
    }
    if (info->pdu_session_status.has_value()) {
        extras.pdu_session_status = synchronize_pdu_sessions(
            peers, smf_client, smf_oauth, ue_contexts, ctx->supi, *info->pdu_session_status);
    }
    // Not for a UE that is connected: its user plane runs over the old I-SMF's UPF.
    const auto moved = gnb_has_ue_context
                           ? MovedSessions{}
                           : move_sessions_to_area(peers,
                                                   smf_client,
                                                   smf_oauth,
                                                   ue_contexts,
                                                   ctx->supi,
                                                   ctx->access,
                                                   container,
                                                   info->uplink_data_status.value_or(0));
    // ADR-0755, step 17.
    UserPlaneActivation activation;
    if (gnb_has_ue_context) {
        // ADR-0873: no user plane is set up here on an existing connection; the UE is told so.
        activation.not_reactivated = info->uplink_data_status.value_or(0);
    } else if (info->uplink_data_status.has_value() && *info->uplink_data_status != 0) {
        activation = activate_user_planes(peers,
                                          smf_client,
                                          smf_oauth,
                                          ue_contexts,
                                          ctx->supi,
                                          ctx->access,
                                          *info->uplink_data_status,
                                          moved);
    }
    if (info->uplink_data_status.has_value()) {
        extras.pdu_session_reactivation_result = activation.not_reactivated;
    }
    extras.ims_vops_3gpp = peers.ims_voice_over_ps_3gpp;
    if (ctx->access == amf::Access::ThreeGpp) {
        extras.t3512 = peers.t3512;
    }
    auth_state.supi = ctx->supi;
    radio_at_registration(peers,
                          ue_contexts,
                          auth_state,
                          {.initial = false,
                           .update_needed = info->radio_update_needed,
                           // A periodic update has no 5GMM capability (TS 24.501 8.2.6.3).
                           .racs = info->racs || (peek.registration_type !=
                                                      amf::nas::kRegistrationTypeMobilityUpdating &&
                                                  stored_radio(ue_contexts, ctx->supi).racs),
                           .id = info->radio_capability_id},
                          extras);
    const auto accept_nas = amf::nas::encode_registration_accept(knas_int,
                                                                 knas_enc,
                                                                 downlink_count,
                                                                 new_tmsi,
                                                                 amf_region_id,
                                                                 amf_set_id,
                                                                 amf_pointer,
                                                                 new_ctx.sms_allowed,
                                                                 extras);

    // Step 9c / 21: the Accept in INITIAL CONTEXT SETUP REQUEST, as for an initial registration
    // (ADR-0665), so the gNB gets the UE context and KgNB, with the re-activated PDU sessions
    // (ADR-0755). KgNB from this message's uplink NAS COUNT and the current KAMF (TS 33.501
    // V19.7.0 6.8.1.2.2: no NAS SMC ran).
    auto activated = activation.session_ids();
    // A gNB that already has the UE's context gets the Accept in a DOWNLINK NAS TRANSPORT.
    const auto ics_bytes =
        gnb_has_ue_context
            ? std::vector<std::uint8_t>{}
            : encode_reconnect_initial_context_setup(static_cast<std::uint32_t>(fresh_amf_ue_id),
                                                     static_cast<std::uint32_t>(ran_ue_id),
                                                     amf_region_id,
                                                     amf_set_id,
                                                     amf_pointer,
                                                     ctx->ue_security_capability,
                                                     ctx->kamf,
                                                     ctx->access,
                                                     info->uplink_count,
                                                     nas_for_context_setup(auth_state, accept_nas),
                                                     std::move(activation.sessions),
                                                     auth_state.allowed_nssai,
                                                     peers,
                                                     auth_state.radio,
                                                     stored_policy(ue_contexts, ctx->supi));
    if (!ics_bytes.empty()) {
        if (ctx->access == amf::Access::ThreeGpp) {
            ue_security_contexts.start_as_keys(new_tmsi, ctx->kamf, info->uplink_count);
        }
        assoc.send(ics_bytes);
    } else {
        activated.clear();
        send_downlink_nas_transport(assoc, fresh_amf_ue_id, ran_ue_id, accept_nas);
    }
    spdlog::info("amf-ngap: sent RegistrationAccept for the registration update of SUPI {} in {} "
                 "(new 5G-TMSI {:08x}{}), AMF-UE-NGAP-ID={}",
                 ctx->supi,
                 ics_bytes.empty() ? "DownlinkNASTransport" : "InitialContextSetupRequest",
                 new_tmsi,
                 extras.tai.has_value() ? ", TAI list"
                                        : ", no TAI (no NR User Location Information)",
                 fresh_amf_ue_id);

    auth_state.amf_ue_id = fresh_amf_ue_id;
    auth_state.ran_ue_id = ran_ue_id;
    auth_state.supi = ctx->supi;
    auth_state.knas_int = knas_int;
    auth_state.knas_enc = knas_enc;
    auth_state.kamf = ctx->kamf;
    auth_state.nas_algorithms = ctx->nas_algorithms;
    auth_state.ue_security_capability = ctx->ue_security_capability;
    auth_state.previous_tmsi = known_tmsi;
    auth_state.from_other_amf = from_old_amf.has_value();
    auth_state.tmsi = new_tmsi;
    GutiParts guti;
    guti.mcc = kMcc;
    guti.mnc = kMnc;
    guti.amf_region_id = amf_region_id;
    guti.amf_set_id = amf_set_id;
    guti.amf_pointer = amf_pointer;
    guti.five_g_tmsi = new_tmsi;
    auth_state.guti = guti;
    auth_state.next_uplink_count = info->uplink_count + 1;
    auth_state.phase = UeAuthState::Phase::AwaitingRegistrationUpdateComplete;
    charge_registration(peers,
                        peek.registration_type == amf::nas::kRegistrationTypeMobilityUpdating
                            ? "MOBILITY"
                            : "PERIODIC",
                        auth_state,
                        container,
                        info->requested_nssai);

    ue_ngap_registry.register_ue(auth_state.supi,
                                 NgapUeRegistry::Entry{&assoc,
                                                       static_cast<std::uint32_t>(fresh_amf_ue_id),
                                                       static_cast<std::uint32_t>(ran_ue_id),
                                                       knas_int,
                                                       knas_enc,
                                                       downlink_count + 1,
                                                       new_tmsi});
    amf_ue_id_index.put(fresh_amf_ue_id, new_tmsi);
    if (g_paging != nullptr) {
        g_paging->note_registered(
            auth_state.supi,
            paging::PagingTarget{.s_tmsi = paging::FiveGSTmsi{amf_set_id, amf_pointer, new_tmsi},
                                 .last_tai = tai});
    }
    // A UE being paged may answer with this registration update (5.5.1.3.4 stops T3513); the
    // stored N1/N2 information goes out on the new association, as after a SERVICE REQUEST.
    deliver_paged_transfer(ue_ngap_registry, auth_state.supi, activated);
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075, part 2/ADR-0078): NGAP
// UEContextRelease{Request,Command,Complete} (TS 38.413 §8.3.3/§9.2.1.9-11) -- found blocking a
// live-interop attempt to trigger a real ServiceRequest via UERANSIM's own
// `nr-cli <gnb> --exec 'ue-release <id>'`, which sends a real, previously entirely undecoded
// UEContextReleaseRequest ("failed to decode NGAP PDU ... ignoring"). RAN-initiated: the gNB
// sends UEContextReleaseRequest (a real cause -- O&M intervention, radio-link failure, etc.);
// this AMF replies with UEContextReleaseCommand (Cause=nas/normal-release, this lab's own
// network-triggered-release choice, not a value taken from the request's own cause); the gNB
// then confirms with UEContextReleaseComplete, decoded by handle_ue_context_release_complete
// below to actually clean up. UPDATE (ADR-0393): the AMF-INITIATED direction this comment used to
// say had no trigger now does -- a UE-originating Deregistration
// (handle_uplink_nas_transport_deregistration) sends UEContextReleaseCommand unprompted, with
// Cause=nas/deregister via the same send_ue_context_release_command helper this function now
// also calls. The gNB's own UEContextReleaseComplete confirms that release exactly the same way,
// through the same handle_ue_context_release_complete below -- no second confirmation path was
// needed.
// Real UEContextReleaseCommand (TS 38.413 §9.2.1.9), shared by both directions this AMF sends it
// from: the RAN-initiated round trip below (cause=nas/normal-release, unconditionally, matching
// this function's own long-standing choice) and, since ADR-0393, the genuinely AMF-INITIATED case
// a UE-originating Deregistration produces (cause=nas/deregister) -- the direction this file's own
// header comment used to say this lab had no trigger for.
// Both of the UE's numbers (TS 38.413 8.3.3.2: "shall contain both ... if available"): until
// ADR-0884 it was the AMF's alone, which an N3IWF did not find its UE by.
void send_ue_context_release_command(ngap_core::SctpSocket& assoc,
                                     unsigned long amf_ue_id,
                                     unsigned long ran_ue_id,
                                     long nas_cause) {
    Cause_t cause{};
    cause.present = Cause_PR_nas;
    cause.choice.nas = nas_cause;
    const auto bytes =
        amf::ngap::encode_ue_context_release(amf_ue_id,
                                             static_cast<std::uint32_t>(ran_ue_id),
                                             ::ngap::encode_value(&asn_DEF_Cause, &cause));
    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode UEContextReleaseCommand");
        return;
    }
    assoc.send(bytes);
    spdlog::info("amf-ngap: sent UEContextReleaseCommand ({} bytes), AMF-UE-NGAP-ID={}, cause "
                 "group=nas, cause value={}",
                 bytes.size(),
                 amf_ue_id,
                 nas_cause);
}

void handle_ue_context_release_request(ngap_core::SctpSocket& assoc,
                                       UeAuthState& auth_state,
                                       const InitiatingMessage_t& msg) {
    const auto& container = msg.value.choice.UEContextReleaseRequest.protocolIEs;

    const auto* amf_ue_id_ie = ::ngap::find_ie(container, 10 /* id-AMF-UE-NGAP-ID */);
    const auto* ran_ue_id_ie = ::ngap::find_ie(container, 85 /* id-RAN-UE-NGAP-ID */);
    const auto* cause_ie = ::ngap::find_ie(container, 15 /* id-Cause */);
    if (amf_ue_id_ie == nullptr || ran_ue_id_ie == nullptr) {
        spdlog::warn("amf-ngap: UEContextReleaseRequest missing mandatory AMF-UE-NGAP-ID/"
                     "RAN-UE-NGAP-ID IE, ignoring");
        return;
    }

    auto* amf_ue_id = static_cast<AMF_UE_NGAP_ID_t*>(
        ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *amf_ue_id_ie));
    auto* ran_ue_id = static_cast<RAN_UE_NGAP_ID_t*>(
        ::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ran_ue_id_ie));
    if (amf_ue_id == nullptr || ran_ue_id == nullptr) {
        spdlog::warn("amf-ngap: UEContextReleaseRequest's AMF-UE-NGAP-ID/RAN-UE-NGAP-ID failed to "
                     "PER-decode, ignoring");
        if (amf_ue_id != nullptr)
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, amf_ue_id);
        if (ran_ue_id != nullptr)
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, ran_ue_id);
        return;
    }
    long amf_ue_id_value = 0;
    asn_INTEGER2long(amf_ue_id, &amf_ue_id_value);

    // Cause is real and mandatory per spec, but this build only logs it -- a full real
    // cause-driven response (e.g. skipping the release for a transport-only cause) is out of
    // scope. Best-effort decode, not fatal if it fails to parse.
    if (cause_ie != nullptr) {
        auto* cause = static_cast<Cause_t*>(::ngap::decode_ie_value(&asn_DEF_Cause, *cause_ie));
        if (cause != nullptr) {
            spdlog::info("amf-ngap: UEContextReleaseRequest for AMF-UE-NGAP-ID={}, "
                         "RAN-UE-NGAP-ID={}, cause group={}",
                         amf_ue_id_value,
                         *ran_ue_id,
                         static_cast<int>(cause->present));
            ASN_STRUCT_FREE(asn_DEF_Cause, cause);
        }
    } else {
        spdlog::info("amf-ngap: UEContextReleaseRequest for AMF-UE-NGAP-ID={}, RAN-UE-NGAP-ID={} "
                     "(no Cause IE)",
                     amf_ue_id_value,
                     *ran_ue_id);
    }
    ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, amf_ue_id);
    ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, ran_ue_id);

    send_ue_context_release_command(
        assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, CauseNas_normal_release);
}

// SuccessfulOutcome for id-UEContextRelease (TS 38.413 §9.2.1.11) -- confirms the release this
// AMF itself requested via UEContextReleaseCommand above. Real, disclosed behavior: resets
// auth_state to its default value so this same SCTP association can serve a brand-new UE context
// afterward, matching a real gNB's own behavior of keeping one association open across many UE
// contexts rather than tearing down the whole association per release -- this lab's "one UE at a
// time per association" scope (ADR-0031) becomes "one at a time, but the association itself now
// survives a release" as of this fix.
void handle_ue_context_release_complete(const ngap_core::SctpSocket& assoc,
                                        const PeerEndpoints& peers,
                                        sbi_core::http2::Client& smf_client,
                                        sbi_core::OAuth2Client& smf_oauth,
                                        UeContextStore& ue_contexts,
                                        NgapUeRegistry& ue_ngap_registry,
                                        UeSecurityContextStore& ue_security_contexts,
                                        AmfUeIdIndexStore& amf_ue_id_index,
                                        UeAuthState& auth_state,
                                        const SuccessfulOutcome_t& msg) {
    const auto& container = msg.value.choice.UEContextReleaseComplete.protocolIEs;
    const auto* amf_ue_id_ie = ::ngap::find_ie(container, 10 /* id-AMF-UE-NGAP-ID */);
    long amf_ue_id_value = static_cast<long>(auth_state.amf_ue_id);
    if (amf_ue_id_ie != nullptr) {
        auto* amf_ue_id = static_cast<AMF_UE_NGAP_ID_t*>(
            ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *amf_ue_id_ie));
        if (amf_ue_id != nullptr) {
            asn_INTEGER2long(amf_ue_id, &amf_ue_id_value);
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, amf_ue_id);
        }
    }

    spdlog::info("amf-ngap: UEContextReleaseComplete received for AMF-UE-NGAP-ID={}, SUPI={} -- "
                 "UE context released, association ready for a new UE context",
                 amf_ue_id_value,
                 auth_state.supi.empty() ? "(none)" : auth_state.supi);

    if (!auth_state.supi.empty()) {
        // ADR-0754: only this UE context's entry, and its downlink COUNT goes back to the stored
        // security context for the UE's next reconnect.
        const auto next_downlink = ue_ngap_registry.unregister_ue(
            auth_state.supi, static_cast<std::uint32_t>(auth_state.amf_ue_id), &assoc);
        if (next_downlink.has_value() && auth_state.tmsi.has_value() && !auth_state.deregistered) {
            ue_security_contexts.settle_downlink_count(*auth_state.tmsi, *next_downlink);
            if (peers.context_backup != nullptr) {
                peers.context_backup->changed(auth_state.supi);
            }
        }
        // ADR-0755, TS 23.502 V19.9.0 4.2.6 step 5: the UE goes CM-IDLE, so its PDU sessions'
        // user plane is deactivated. Only when this context still owned the UE's registry entry:
        // a release that arrives after the UE has reconnected (its entry is the new context's)
        // must not deactivate the user plane the reconnect just re-activated.
        if (next_downlink.has_value() && !auth_state.deregistered) {
            deactivate_user_planes(
                peers, smf_client, smf_oauth, ue_contexts, auth_state.supi, auth_state.access);
        }
    }
    // ADR-0393: only remove the persisted security context when THIS release is a real
    // Deregistration completing (auth_state.deregistered, set by
    // handle_uplink_nas_transport_deregistration before it triggers the release that reaches
    // here). The pre-existing RAN-initiated round trip (radio-link failure, O&M intervention, ...)
    // also ends here and must NOT remove it: that UE is still registered, and a real ServiceRequest
    // reconnect still needs UeSecurityContextStore/AmfUeIdIndexStore to have its entry.
    if (auth_state.deregistered && auth_state.tmsi.has_value()) {
        ue_security_contexts.remove(*auth_state.tmsi);
        amf_ue_id_index.remove(auth_state.amf_ue_id);
    }
    auto queue = auth_state.queue;
    auth_state = UeAuthState{};
    auth_state.queue = std::move(queue);
}

// ADR-0882: a UE has come to this association from another gNB. What its old association knew of it
// goes on here; after a restart of the AMF nothing did, and the stored context has to do.
void take_over(const std::shared_ptr<UeAuthState>& state,
               const ArrivedUe& ue,
               std::uint8_t amf_region_id,
               std::uint16_t amf_set_id,
               std::uint8_t amf_pointer) {
    const auto queue = state->queue;
    const auto left = state->left;
    if (const auto source = std::static_pointer_cast<UeAuthState>(queue->ue_state.lock());
        source != nullptr && source != state && source->amf_ue_id == ue.amf_ue_id) {
        *state = *source;
        *source->left = true;
    } else {
        const auto& context = ue.context;
        state->supi = context.supi;
        state->ue_security_capability = context.ue_security_capability;
        state->nas_algorithms = context.nas_algorithms;
        state->allowed_nssai = context.allowed_nssai;
        state->pending_nssai = context.pending_nssai;
        state->untold_nssai = context.untold_nssai;
        state->sms_allowed = context.sms_allowed;
        state->pei = context.pei;
        state->kamf = context.kamf;
        state->knas_int =
            aka_crypto::derive_knas_int(context.kamf, context.nas_algorithms.integrity);
        state->knas_enc =
            aka_crypto::derive_knas_enc(context.kamf, context.nas_algorithms.ciphering);
        state->next_uplink_count = context.uplink_count;
        GutiParts guti;
        guti.mcc = kMcc;
        guti.mnc = kMnc;
        guti.amf_region_id = amf_region_id;
        guti.amf_set_id = amf_set_id;
        guti.amf_pointer = amf_pointer;
        guti.five_g_tmsi = ue.tmsi;
        state->guti = guti;
        state->phase = UeAuthState::Phase::Done;
    }
    state->queue = queue;
    state->left = left;
    state->amf_ue_id = static_cast<unsigned long>(ue.amf_ue_id);
    state->ran_ue_id = ue.ran_ue_id;
    state->tmsi = ue.tmsi;
}

// The initial registration of a UE that names itself with a SUCI, in its first message or, after a
// reject, in a later one on the same connection (ADR-0873).
void begin_registration(const PeerEndpoints& peers,
                        ngap_core::SctpSocket& assoc,
                        sbi_core::http2::Client& ausf_client,
                        sbi_core::OAuth2Client& ausf_oauth,
                        UeAuthState& auth_state,
                        unsigned long ran_ue_id,
                        const amf::nas::RegistrationRequestInfo& reg_info) {
    spdlog::info(
        "amf-ngap: registration of SUPI {} on RAN-UE-NGAP-ID={}", reg_info.supi, ran_ue_id);

    auth_state.slice_authentication = reg_info.slice_authentication;
    auth_state.first_request = reg_info.message;
    // Another ngKSI than that of the keys the UE still has, or it refuses the new ones (TS 24.501
    // 5.4.1.3.7 e). 7: it has none.
    constexpr std::uint8_t kNoKey = 7;
    const auto had = static_cast<std::uint8_t>(reg_info.message.at(3) >> 4 & 7);
    auth_state.ngksi = had == kNoKey ? 0 : static_cast<std::uint8_t>((had + 1) % kNoKey);
    auth_state.radio = {.capability = {}, .racs = reg_info.racs, .id = {}, .id_told = false};
    auth_state.pc5 = reg_info.pc5;
    // Stage 4 reuses both IDs to send SecurityModeCommand on this same association once
    // authentication succeeds -- see UeAuthState's own comment.
    if (auth_state.amf_ue_id == 0) {
        auth_state.amf_ue_id = g_next_amf_ue_ngap_id.fetch_add(1);
    }
    auth_state.ran_ue_id = ran_ue_id;
    auth_state.ue_security_capability = reg_info.ue_security_capability;
    auth_state.sms_requested = reg_info.sms_requested;
    auth_state.supi = reg_info.supi;
    auth_state.claimed = reg_info.supi;

    // ADR-0864, TS 33.501 6.7.1.1: the operator's highest-priority algorithms the UE supports too.
    const auto algorithms =
        amf::select_nas_algorithms(auth_state.ue_security_capability, peers.nas_algorithm_priority);
    if (!algorithms.has_value()) {
        // TS 24.501 5.5.1.2.8: invalid or unacceptable UE security capabilities -> REGISTRATION
        // REJECT. The clause names no cause; #111 "Protocol error, unspecified" (9.11.3.2).
        spdlog::warn("amf-ngap: SUPI {} supports none of the allowed NAS algorithms, rejecting the "
                     "registration",
                     auth_state.supi);
        send_downlink_nas_transport(
            assoc,
            auth_state.amf_ue_id,
            auth_state.ran_ue_id,
            amf::nas::encode_registration_reject_plain(kMmCauseProtocolErrorUnspecified));
        return;
    }
    auth_state.nas_algorithms = *algorithms;

    initiate_authentication(peers, assoc, ausf_client, ausf_oauth, auth_state, std::nullopt);
}

bool begin_registration_from_eps(const PeerEndpoints& peers,
                                 ngap_core::SctpSocket& assoc,
                                 UeAuthState& auth_state,
                                 unsigned long ran_ue_id,
                                 const std::vector<std::uint8_t>& nas_pdu,
                                 std::uint8_t amf_region_id,
                                 std::uint16_t amf_set_id,
                                 std::uint8_t amf_pointer);

// ADR-0960: a registration that no security context can vouch for. A UE that deregistered keeps its
// 5G-GUTI and registers with it, so it is asked for its SUCI (TS 23.502 4.2.2.2.2 step 6, TS 24.501
// 5.4.3); an update is refused, and the UE then registers anew. False: it is another message.
bool ask_who_registers(ngap_core::SctpSocket& assoc,
                       UeAuthState& auth_state,
                       unsigned long ran_ue_id,
                       const std::vector<std::uint8_t>& nas) {
    auto request = amf::nas::peek_unnamed_registration(nas);
    if (!request.has_value()) {
        return false;
    }
    UeAuthState again;
    again.queue = auth_state.queue;
    again.access = auth_state.access;
    again.nr_rat = auth_state.nr_rat;
    again.amf_ue_id =
        auth_state.amf_ue_id != 0 ? auth_state.amf_ue_id : g_next_amf_ue_ngap_id.fetch_add(1);
    again.ran_ue_id = ran_ue_id;
    again.supi = auth_state.supi; // its entry in the registry goes with this connection
    auth_state = std::move(again);
    if (request->cleartext.registration_type != amf::nas::kRegistrationTypeInitial) {
        spdlog::warn("amf-ngap: registration of type {} without a security context, rejected with "
                     "5GMM cause #9",
                     request->cleartext.registration_type);
        send_downlink_nas_transport(
            assoc,
            auth_state.amf_ue_id,
            ran_ue_id,
            amf::nas::encode_registration_reject_plain(
                0x09 /* TS 24.501 9.11.3.2: UE identity cannot be derived by the network */));
        return true;
    }
    spdlog::info("amf-ngap: initial registration with 5G-TMSI {:08x}, asking for the SUCI",
                 request->cleartext.tmsi);
    auth_state.unnamed_request = std::move(request->message);
    auth_state.request_again = request->was_protected;
    send_downlink_nas_transport(
        assoc, auth_state.amf_ue_id, ran_ue_id, amf::nas::encode_identity_request());
    return true;
}

void handle_initial_deregistration(const PeerEndpoints& peers,
                                   const PeerClients& clients,
                                   ngap_core::SctpSocket& assoc,
                                   UeContextStore& ue_contexts,
                                   UeSecurityContextStore& ue_security_contexts,
                                   NgapUeRegistry& ue_ngap_registry,
                                   UeAuthState& auth_state,
                                   const amf::nas::InitialDeregistration& request,
                                   unsigned long ran_ue_id,
                                   const std::vector<std::uint8_t>& nas,
                                   const ConcreteProtocolIE_Container* container);

void handle_initial_ue_message(const PeerEndpoints& peers,
                               ngap_core::SctpSocket& assoc,
                               sbi_core::http2::Client& ausf_client,
                               sbi_core::OAuth2Client& ausf_oauth,
                               sbi_core::http2::Client& smf_client,
                               sbi_core::OAuth2Client& smf_oauth,
                               UeContextStore& ue_contexts,
                               UeSecurityContextStore& ue_security_contexts,
                               AmfUeIdIndexStore& amf_ue_id_index,
                               NgapUeRegistry& ue_ngap_registry,
                               UeAuthState& auth_state,
                               std::uint8_t amf_region_id,
                               std::uint16_t amf_set_id,
                               std::uint8_t amf_pointer,
                               const SmsAtSmsf& sms_at_smsf,
                               const PeerClients& clients,
                               const InitiatingMessage_t& msg) {
    const auto& container = msg.value.choice.InitialUEMessage.protocolIEs;
    auth_state.nr_rat = amf::nr_rat_type(container);

    const auto* nas_pdu_ie = ::ngap::find_ie(container, 38 /* id-NAS-PDU */);
    const auto* ran_ue_ngap_id_ie = ::ngap::find_ie(container, 85 /* id-RAN-UE-NGAP-ID */);
    if (nas_pdu_ie == nullptr || ran_ue_ngap_id_ie == nullptr) {
        spdlog::warn("amf-ngap: InitialUEMessage missing mandatory NAS-PDU/RAN-UE-NGAP-ID IE, "
                     "ignoring");
        return;
    }

    auto* nas_pdu = static_cast<NAS_PDU_t*>(::ngap::decode_ie_value(&asn_DEF_NAS_PDU, *nas_pdu_ie));
    auto* ran_ue_ngap_id = static_cast<RAN_UE_NGAP_ID_t*>(
        ::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ran_ue_ngap_id_ie));
    if (nas_pdu == nullptr || ran_ue_ngap_id == nullptr) {
        spdlog::warn("amf-ngap: InitialUEMessage's NAS-PDU/RAN-UE-NGAP-ID failed to PER-decode, "
                     "ignoring");
        if (nas_pdu != nullptr)
            ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas_pdu);
        if (ran_ue_ngap_id != nullptr)
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, ran_ue_ngap_id);
        return;
    }
    spdlog::info("amf-ngap: InitialUEMessage decoded OK: RAN-UE-NGAP-ID={}, NAS-PDU {} bytes",
                 *ran_ue_ngap_id,
                 nas_pdu->size);

    const std::vector<std::uint8_t> nas_pdu_bytes(nas_pdu->buf, nas_pdu->buf + nas_pdu->size);
    const unsigned long ran_ue_id = *ran_ue_ngap_id;
    ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas_pdu);
    ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, ran_ue_ngap_id);

    const auto reg_info = amf::nas::decode_registration_request(nas_pdu_bytes);
    if (!reg_info.has_value()) {
        if (begin_registration_from_eps(peers,
                                        assoc,
                                        auth_state,
                                        ran_ue_id,
                                        nas_pdu_bytes,
                                        amf_region_id,
                                        amf_set_id,
                                        amf_pointer)) {
            return;
        }
        if (ask_who_registers(assoc, auth_state, ran_ue_id, nas_pdu_bytes)) {
            return;
        }
        // ADR-0754: a REGISTRATION REQUEST identified by 5G-GUTI -- the mobility or periodic
        // registration update of a UE already registered here.
        if (const auto peek = amf::nas::peek_guti_registration_request(nas_pdu_bytes)) {
            handle_guti_registration_request(peers,
                                             assoc,
                                             smf_client,
                                             smf_oauth,
                                             ue_contexts,
                                             ue_security_contexts,
                                             amf_ue_id_index,
                                             ue_ngap_registry,
                                             auth_state,
                                             ran_ue_id,
                                             nas_pdu_bytes,
                                             *peek,
                                             container,
                                             amf_region_id,
                                             amf_set_id,
                                             amf_pointer,
                                             sms_at_smsf);
            return;
        }
        if (const auto leaving = amf::nas::peek_deregistration_request(nas_pdu_bytes)) {
            handle_initial_deregistration(peers,
                                          clients,
                                          assoc,
                                          ue_contexts,
                                          ue_security_contexts,
                                          ue_ngap_registry,
                                          auth_state,
                                          *leaving,
                                          ran_ue_id,
                                          nas_pdu_bytes,
                                          container);
            return;
        }
        // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): not every
        // InitialUEMessage is a RegistrationRequest -- a UE resuming from CM-IDLE on a fresh
        // association sends ServiceRequest instead, real, dominant, previously entirely
        // unhandled traffic this project's own gap-analysis sweep found missing.
        handle_service_request(peers,
                               assoc,
                               smf_client,
                               smf_oauth,
                               ue_contexts,
                               ue_security_contexts,
                               ue_ngap_registry,
                               auth_state,
                               ran_ue_id,
                               nas_pdu_bytes,
                               container,
                               amf_region_id,
                               amf_set_id,
                               amf_pointer);
        return;
    }
    begin_registration(peers, assoc, ausf_client, ausf_oauth, auth_state, ran_ue_id, *reg_info);
}

// ADR-0873: a REGISTRATION REQUEST on a NAS connection the UE already has: after a reject, a
// changed request while a registration runs (TS 24.501 5.5.1.2.8 d, e), a new registration in the
// registered state (f), or a registration update (5.5.1.3). Returns false for any other message.
bool try_registration_on_connection(const PeerEndpoints& peers,
                                    ngap_core::SctpSocket& assoc,
                                    sbi_core::http2::Client& ausf_client,
                                    sbi_core::OAuth2Client& ausf_oauth,
                                    sbi_core::http2::Client& smf_client,
                                    sbi_core::OAuth2Client& smf_oauth,
                                    UeContextStore& ue_contexts,
                                    UeSecurityContextStore& ue_security_contexts,
                                    AmfUeIdIndexStore& amf_ue_id_index,
                                    NgapUeRegistry& ue_ngap_registry,
                                    UeAuthState& auth_state,
                                    std::uint8_t amf_region_id,
                                    std::uint16_t amf_set_id,
                                    std::uint8_t amf_pointer,
                                    const SmsAtSmsf& sms_at_smsf,
                                    const InitiatingMessage_t& msg) {
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value()) {
        return false;
    }
    using Phase = UeAuthState::Phase;
    if (const auto reg_info = amf::nas::decode_registration_request(*nas)) {
        auth_state.queue->starting.wait_all();
        const bool authenticating = !auth_state.confirmation_path.empty() &&
                                    (auth_state.phase == Phase::AwaitingAuthenticationResponse ||
                                     auth_state.phase == Phase::AwaitingSecurityModeComplete);
        if (authenticating && auth_state.claimed == reg_info->supi &&
            auth_state.ue_security_capability == reg_info->ue_security_capability &&
            auth_state.sms_requested == reg_info->sms_requested) {
            spdlog::info("amf-ngap: SUPI {} repeats its REGISTRATION REQUEST, going on",
                         auth_state.supi);
            return true;
        }
        UeAuthState again;
        again.queue = auth_state.queue;
        again.amf_ue_id = auth_state.amf_ue_id;
        again.nr_rat = auth_state.nr_rat;
        const auto ran_ue_id = auth_state.ran_ue_id;
        auth_state = std::move(again);
        begin_registration(peers, assoc, ausf_client, ausf_oauth, auth_state, ran_ue_id, *reg_info);
        return true;
    }
    if (!auth_state.unnamed_request.empty()) {
        if (const auto named = amf::nas::name_registration(auth_state.unnamed_request, *nas)) {
            const auto request = amf::nas::decode_registration_request(*named);
            if (!request.has_value()) {
                spdlog::warn("amf-ngap: the IDENTITY RESPONSE has no SUCI that can be used");
                return true;
            }
            auth_state.unnamed_request.clear();
            begin_registration(
                peers, assoc, ausf_client, ausf_oauth, auth_state, auth_state.ran_ue_id, *request);
            return true;
        }
    }
    if (amf::nas::peek_unnamed_registration(*nas).has_value()) {
        auth_state.queue->starting.wait_all();
        return ask_who_registers(assoc, auth_state, auth_state.ran_ue_id, *nas);
    }
    const auto peek = amf::nas::peek_guti_registration_request(*nas);
    if (!peek.has_value()) {
        return false;
    }
    auth_state.queue->starting.wait_all();
    if (auth_state.tmsi == peek->tmsi) {
        ue_security_contexts.advance_uplink_count(peek->tmsi, auth_state.next_uplink_count);
    }
    handle_guti_registration_request(peers,
                                     assoc,
                                     smf_client,
                                     smf_oauth,
                                     ue_contexts,
                                     ue_security_contexts,
                                     amf_ue_id_index,
                                     ue_ngap_registry,
                                     auth_state,
                                     auth_state.ran_ue_id,
                                     *nas,
                                     *peek,
                                     msg.value.choice.UplinkNASTransport.protocolIEs,
                                     amf_region_id,
                                     amf_set_id,
                                     amf_pointer,
                                     sms_at_smsf,
                                     auth_state.phase != Phase::AwaitingAuthenticationResponse);
    return true;
}

std::uint8_t eps_algorithms_octet(const amf::NasAlgorithms& algorithms) { // TS 24.301 9.9.3.23
    return static_cast<std::uint8_t>(algorithms.ciphering << 4 | algorithms.integrity);
}

// ADR-0930, TS 23.502 4.11.1.3.3 and TS 33.501 8.2: a UE comes from 4G. Its MME knows who it is and
// has verified its TRACKING AREA UPDATE REQUEST; the keys come from the MME's. From the SECURITY
// MODE COMPLETE on it is a registration like others, without PDU sessions. False: it is none of
// these.
bool begin_registration_from_eps(const PeerEndpoints& peers,
                                 ngap_core::SctpSocket& assoc,
                                 UeAuthState& auth_state,
                                 unsigned long ran_ue_id,
                                 const std::vector<std::uint8_t>& nas_pdu,
                                 std::uint8_t amf_region_id,
                                 std::uint16_t amf_set_id,
                                 std::uint8_t amf_pointer) {
    if (peers.n26 == nullptr || auth_state.access != amf::Access::ThreeGpp) {
        return false;
    }
    const auto request = amf::nas::read_registration_from_eps(nas_pdu);
    if (!request.has_value()) {
        return false;
    }
    const auto& id = request->cleartext;
    if (id.amf_region_id == amf_region_id && id.amf_set_id == amf_set_id &&
        id.amf_pointer == amf_pointer) {
        return false; // it never got as far as an MME
    }
    if (auth_state.amf_ue_id == 0) {
        auth_state.amf_ue_id = g_next_amf_ue_ngap_id.fetch_add(1);
    }
    auth_state.ran_ue_id = ran_ue_id;
    const auto reject = [&](std::uint8_t cause, const std::string& why) {
        spdlog::warn("amf-ngap: a UE from 4G is rejected with 5GMM cause #{}: {}", cause, why);
        send_downlink_nas_transport(assoc,
                                    auth_state.amf_ue_id,
                                    ran_ue_id,
                                    amf::nas::encode_registration_reject_plain(cause));
        return true;
    };
    constexpr std::uint8_t kUeIdentityCannotBeDerived = 0x09; // the UE registers with its SUCI then
    const auto mme = amf::mme_id_of(id.amf_region_id, id.amf_set_id, id.amf_pointer);
    if (request->eps_nas.empty()) {
        return reject(kUeIdentityCannotBeDerived, "it has no TRACKING AREA UPDATE REQUEST");
    }
    const auto answer = peers.n26->ask(
        {.plmn = id.plmn, .mme_group_id = mme.group_id, .mme_code = mme.code, .m_tmsi = id.tmsi},
        request->eps_nas);
    if (!answer.has_value()) {
        return reject(kUeIdentityCannotBeDerived, answer.error());
    }
    auto mapped = amf::mapped_from_eps(answer->phone.context);
    if (request->ue_security_capability.size() >= 2) {
        mapped.ue_security_capability = request->ue_security_capability;
    }
    const auto algorithms =
        amf::select_nas_algorithms(mapped.ue_security_capability, peers.nas_algorithm_priority);
    peers.n26->acknowledge(*answer, algorithms.has_value());
    if (!algorithms.has_value()) {
        return reject(kMmCauseProtocolErrorUnspecified,
                      "it has none of the allowed NAS algorithms");
    }
    auth_state.supi = "imsi-" + answer->phone.imsi;
    auth_state.claimed = auth_state.supi;
    auth_state.from_eps = true;
    auth_state.ngksi = mapped.ngksi;
    auth_state.kamf = mapped.kamf;
    auth_state.ue_security_capability = mapped.ue_security_capability;
    auth_state.nas_algorithms = *algorithms;
    auth_state.knas_int = amf::nas_int_key(mapped.kamf, *algorithms, auth_state.access);
    auth_state.knas_enc = amf::nas_enc_key(mapped.kamf, *algorithms, auth_state.access);
    auth_state.s1_ue_network_capability = answer->phone.context.ue_network_capability;
    auth_state.eps_algorithms = amf::select_nas_algorithms(auth_state.s1_ue_network_capability,
                                                           peers.n26->eps_algorithms());
    amf::nas::SecurityModeExtras extras{.ngksi = mapped.ngksi,
                                        .eps_algorithms = {},
                                        .s1_ue_network_capability =
                                            auth_state.s1_ue_network_capability,
                                        .whole_request = true};
    if (auth_state.eps_algorithms.has_value()) {
        extras.eps_algorithms = eps_algorithms_octet(*auth_state.eps_algorithms);
    }
    send_downlink_nas_transport(
        assoc,
        auth_state.amf_ue_id,
        ran_ue_id,
        amf::nas::encode_security_mode_command(*auth_state.knas_int,
                                               *auth_state.knas_enc,
                                               auth_state.ue_security_capability,
                                               /*downlink_count=*/0,
                                               peers.equipment_check != nullptr ||
                                                   peers.radio_capabilities != nullptr,
                                               {},
                                               extras));
    auth_state.phase = UeAuthState::Phase::AwaitingSecurityModeComplete;
    spdlog::info("amf-ngap: SUPI {} comes from 4G, its MME gave the keys", auth_state.supi);
    return true;
}

// The UE is authenticated: KAMF from KSEAF, and the SECURITY MODE COMMAND, with the EAP success
// when there was an EAP authentication (TS 24.501 5.4.1.2.1).
void begin_security_mode(const PeerEndpoints& peers,
                         ngap_core::SctpSocket& assoc,
                         UeAuthState& auth_state,
                         const aka_crypto::Kseaf& kseaf,
                         const std::vector<std::uint8_t>& eap_success) {
    // Same fixed ABBA=0x0000 this AMF sent in Stage 2's AuthenticationRequest -- KAMF only
    // converges with the UE's own derivation if both sides used the same ABBA value.
    const aka_crypto::Abba abba{0x00, 0x00};
    const auto kamf = aka_crypto::derive_kamf(kseaf, bare_identity(auth_state.supi), abba);
    spdlog::info("amf-ngap: authentication SUCCESSFUL for SUPI {}, KAMF derived", auth_state.supi);
    auth_state.kamf = kamf;

    // Stage 4: activate NAS security. KNASenc/KNASint (TS 33.501 Annex A.8) for the algorithms
    // selected at registration (ADR-0864).
    auth_state.knas_int = amf::nas_int_key(kamf, auth_state.nas_algorithms, auth_state.access);
    auth_state.knas_enc = amf::nas_enc_key(kamf, auth_state.nas_algorithms, auth_state.access);

    const auto smc_nas = amf::nas::encode_security_mode_command(
        *auth_state.knas_int,
        *auth_state.knas_enc,
        auth_state.ue_security_capability,
        /*downlink_count=*/0,
        peers.equipment_check != nullptr || peers.radio_capabilities != nullptr,
        eap_success,
        {.ngksi = auth_state.ngksi,
         .eps_algorithms = {},
         .s1_ue_network_capability = {},
         .whole_request = auth_state.request_again});
    send_downlink_nas_transport(assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, smc_nas);
    auth_state.phase = UeAuthState::Phase::AwaitingSecurityModeComplete;
    spdlog::info("amf-ngap: sent DownlinkNASTransport with SecurityModeCommand ({} bytes, "
                 "NEA{}/NIA{}), AMF-UE-NGAP-ID={}",
                 smc_nas.size(),
                 auth_state.nas_algorithms.ciphering,
                 auth_state.nas_algorithms.integrity,
                 auth_state.amf_ue_id);
}

// ADR-0908: the UE's EAP response goes to the AUSF, and what the AUSF says back to the UE
// (TS 33.501 6.1.3.1 and I.2.2.2.2, TS 29.509 5.2.2.2.3).
void handle_eap_response(const PeerEndpoints& peers,
                         ngap_core::SctpSocket& assoc,
                         sbi_core::http2::Client& ausf_client,
                         sbi_core::OAuth2Client& ausf_oauth,
                         UeAuthState& auth_state,
                         const std::vector<std::uint8_t>& eap) {
    auto token = ausf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain AUSF bearer token: {}", token.error());
        return;
    }
    sbi_gen::EapSession body{};
    body.eapPayload = aka_crypto::eap::base64_encode(eap);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = peers.ausf_base + auth_state.confirmation_path;
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    req.body = nlohmann::json(body).dump();
    const auto resp = ausf_client.send(req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::error("amf-ngap: AUSF's EAP session of {} ended: {}",
                      auth_state.supi,
                      resp ? std::to_string(resp->status) : resp.error());
        if (resp.has_value() && (resp->status == 403 || resp->status == 404)) {
            reject_authentication(assoc, auth_state, {});
        }
        return;
    }
    sbi_gen::EapSession answer;
    try {
        answer = nlohmann::json::parse(resp->body).get<sbi_gen::EapSession>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: AUSF returned a malformed EapSession: {}", e.what());
        return;
    }
    using Result = sbi_gen::AuthResult_Nausf_UEAuthentication;
    if (!answer.authResult.has_value() ||
        answer.authResult->value == Result::AUTHENTICATION_ONGOING) {
        send_eap_request(assoc, auth_state, answer.eapPayload);
        return;
    }
    const auto packet =
        aka_crypto::eap::base64_decode(answer.eapPayload).value_or(std::vector<std::uint8_t>{});
    if (answer.authResult->value != Result::AUTHENTICATION_SUCCESS) {
        reject_authentication(assoc, auth_state, packet);
        return;
    }
    const auto kseaf = answer.kSeaf ? aka_crypto::from_hex<32>(*answer.kSeaf) : std::nullopt;
    const auto supi = answer.supi.value_or("");
    const bool named = supi.starts_with("imsi-") || supi.starts_with("nai-");
    if (!kseaf.has_value() || packet.empty() || !named) {
        spdlog::error("amf-ngap: AUSF's EAP success for {} lacks the key or the right SUPI",
                      auth_state.supi);
        return;
    }
    auth_state.supi = supi; // step 15: who the UE is, when its SUCI did not say
    begin_security_mode(peers, assoc, auth_state, *kseaf, packet);
}

// Stage 3: decodes the NAS-PDU carried in UplinkNASTransport (the UE's response to Stage 2's
// AuthenticationRequest), and for a real AuthenticationResponse, confirms RES* with real AUSF
// (PUT .../5g-aka-confirmation) and derives KAMF from the returned KSEAF. A real
// AuthenticationFailure (the outcome this project's currently-seeded test subscriber's fixed TS
// 35.207 SQN actually produces against a fresh UE -- see docs/DECISIONS.md ADR-0032) is decoded
// and, for a real SYNCH_FAILURE with AUTS, drives one real SQN resynchronisation retry (TS 33.102
// §6.3.3, ADR-0037): AUTS is forwarded to AUSF/UDM via resynchronizationInfo, and on success a
// fresh AuthenticationRequest is sent using the corrected vector, staying in
// AwaitingAuthenticationResponse to receive its response. Capped at one retry per association --
// see UeAuthState::sqn_resync_attempted's own comment.
void handle_uplink_nas_transport(const PeerEndpoints& peers,
                                 ngap_core::SctpSocket& assoc,
                                 sbi_core::http2::Client& ausf_client,
                                 sbi_core::OAuth2Client& ausf_oauth,
                                 UeAuthState& auth_state,
                                 const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value()) {
        return;
    }
    const auto& nas_pdu_bytes = *nas_pdu_bytes_opt;

    const auto outcome = amf::nas::decode_authentication_outcome(nas_pdu_bytes);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: UplinkNASTransport's NAS-PDU is not a supported "
                     "AuthenticationResponse/AuthenticationFailure, ignoring");
        return;
    }

    if (!outcome->success) {
        if (auth_state.sqn_resync_attempted || !outcome->auts.has_value() ||
            !auth_state.last_auth_rand.has_value()) {
            spdlog::warn("amf-ngap: UE sent AuthenticationFailure (mmCause=0x{:02x}{}) for SUPI "
                         "{} -- giving up ({})",
                         outcome->mm_cause,
                         outcome->auts.has_value() ? ", with AUTS" : "",
                         auth_state.supi,
                         auth_state.sqn_resync_attempted
                             ? "resync already attempted once this association"
                         : !outcome->auts.has_value() ? "no AUTS to resync with"
                                                      : "no stored RAND to resync against");
            return;
        }

        spdlog::info("amf-ngap: UE sent AuthenticationFailure (mmCause=0x{:02x}, with AUTS) for "
                     "SUPI {} -- attempting SQN resynchronisation",
                     outcome->mm_cause,
                     auth_state.supi);
        auth_state.sqn_resync_attempted = true;

        sbi_gen::ResynchronizationInfo_Nudm_UEAU resync_info{};
        resync_info.rand = aka_crypto::to_hex(*auth_state.last_auth_rand);
        resync_info.auts = aka_crypto::to_hex(*outcome->auts);

        initiate_authentication(peers, assoc, ausf_client, ausf_oauth, auth_state, resync_info);
        return; // stay in AwaitingAuthenticationResponse either way -- success just sent a fresh
                // AuthenticationRequest; failure was already logged by
                // initiate_authentication itself
    }

    if (auth_state.confirmation_path.empty()) {
        spdlog::warn("amf-ngap: received AuthenticationResponse with no pending authentication "
                     "context (out-of-order message or lost association state), ignoring");
        return;
    }
    if (auth_state.eap == outcome->eap.empty()) {
        spdlog::warn("amf-ngap: AUTHENTICATION RESPONSE of {} is not for the method in use",
                     auth_state.supi);
        return;
    }
    if (auth_state.eap) {
        handle_eap_response(peers, assoc, ausf_client, ausf_oauth, auth_state, outcome->eap);
        return;
    }

    auto token = ausf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain AUSF bearer token: {}", token.error());
        return;
    }

    sbi_gen::ConfirmationData creq{};
    creq.resStar = aka_crypto::to_hex(outcome->res_star);

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "PUT";
    http_req.url = peers.ausf_base + auth_state.confirmation_path;
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = nlohmann::json(creq).dump();

    auto resp = ausf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::error("amf-ngap: AUSF confirmation call failed: {}", resp.error());
        return;
    }
    if (resp->status != 200) {
        spdlog::error("amf-ngap: AUSF confirmation returned unexpected status {} for SUPI {}",
                      resp->status,
                      auth_state.supi);
        return;
    }

    sbi_gen::ConfirmationDataResponse cresp;
    try {
        cresp = nlohmann::json::parse(resp->body).get<sbi_gen::ConfirmationDataResponse>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: AUSF returned a malformed ConfirmationDataResponse: {}", e.what());
        return;
    }
    if (cresp.authResult.value !=
        sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS) {
        spdlog::warn("amf-ngap: AUSF confirmation reports authentication FAILURE for SUPI {} "
                     "(claimed RES* did not match XRES*)",
                     auth_state.supi);
        return;
    }
    if (!cresp.kseaf.has_value()) {
        spdlog::error("amf-ngap: AUSF confirmed success but returned no kseaf for SUPI {}",
                      auth_state.supi);
        return;
    }
    const auto kseaf = aka_crypto::from_hex<32>(*cresp.kseaf);
    if (!kseaf.has_value()) {
        spdlog::error("amf-ngap: AUSF returned malformed hex kseaf for SUPI {}", auth_state.supi);
        return;
    }
    // ADR-1017, TS 33.501 6.1.3.2 step 11: who the UE is comes with the success, not from the UE.
    if (cresp.supi.has_value()) {
        auth_state.supi = *cresp.supi;
    }
    if (auth_state.supi.starts_with("suci-")) {
        spdlog::error("amf-ngap: AUSF confirmed {} without its SUPI", auth_state.supi);
        return;
    }

    begin_security_mode(peers, assoc, auth_state, *kseaf, {});
}

// Stage 4 continued: decodes+verifies the NAS-PDU carried in the UplinkNASTransport that follows
// a sent SecurityModeCommand, expected to be a SecurityModeComplete (TS 24.501 §8.2.26). This is
// this project's first NAS message secured end-to-end (128-NIA2 MAC verified, 128-NEA2
// deciphered). On success, immediately continues into Stage 5: allocates a real 5G-TMSI, persists
// this UE's NAS security context (UeSecurityContextStore -- gap-closure,
// docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075, the real prerequisite a later ServiceRequest
// needs), and sends RegistrationAccept carrying the real 5G-GUTI (the first message secured with
// the now-confirmed normal context, downlink_count=1). Real, load-bearing consequence of sending a
// GUTI (see UeAuthState::Phase's own updated comment): a real UE now sends RegistrationComplete in
// response, handled by handle_uplink_nas_transport_registration_complete below, NOT here anymore.

// ADR-0279: distinguishes "this slice is full" from "this slice is not mine".
//
// TS 29.536's AcuFailureReason carries both: EXCEED_MAX_* means the quota is exhausted, while
// SLICE_NOT_FOUND means NSACF holds no admission configuration for that S-NSSAI at all. Only the
// first is a refusal. Treating the second as one would let an NSACF that simply does not manage a
// slice block every session on it -- the same reasoning as the fail-open on an unreachable NSACF,
// applied to an answer rather than a failure to answer.
//
// Found by a test regression, not by review: the Sx-association gate creates sessions on
// sst=1 with no SD, which is a different S-NSSAI from the configured sst=1/sd=000001, so NSACF
// correctly answered SLICE_NOT_FOUND and a blanket refusal turned that into a 403.
bool acu_failure_is_a_real_refusal(const std::string& body) {
    try {
        const auto parsed = nlohmann::json::parse(body);
        // A map: SUPI -> AcuFailureItem array (TS29536_Nnsacf_NSAC.yaml).
        for (const auto& [supi, failures] :
             parsed.value("acuFailureList", nlohmann::json::object()).items()) {
            for (const auto& item : failures) {
                if (item.value("reason", std::string{}).starts_with("EXCEED_MAX")) {
                    return true;
                }
            }
        }
    } catch (const nlohmann::json::exception&) {
        // An unparseable failure list is not evidence of a refusal.
        return false;
    }
    return false;
}

// ADR-0278: returns false ONLY when NSACF really refused the slice. Every other outcome -- NSACF
// unreachable, no token, an unexpected status -- returns true, because a UE must not be denied
// service by an admission controller that failed to answer. A deliberate fail-open, named here
// rather than left implicit in the control flow: NSAC is an operator quota mechanism, not an
// authentication step, and TS 23.501 §5.15.11 gives it no authority over a registration it could
// not evaluate.
bool report_ue_to_nsacf(const PeerEndpoints& peers,
                        sbi_core::http2::Client& nsacf_client,
                        sbi_core::OAuth2Client& nsacf_oauth,
                        const std::string& supi,
                        amf::Access access,
                        const SNssaiBytes& slice,
                        bool increase) {
    if (peers.nsacf_base.empty()) {
        return true;
    }
    const auto token = nsacf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain an NSACF token for slice admission control: {}",
                      token.error());
        return true;
    }

    nlohmann::json request;
    request["ueACRequestInfo"] = nlohmann::json::array({nlohmann::json{
        {"supi", supi},
        {"anType", amf::sbi_name(access)},
        {"acuOperationList",
         nlohmann::json::array({nlohmann::json{{"updateFlag", increase ? "INCREASE" : "DECREASE"},
                                               {"snssai", to_json(slice)}}})}}});
    request["nfId"] = "00000000-0000-4000-8000-0000000000aa";

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = peers.nsacf_base + "/nnsacf-nsac/v1/slices/ues";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = request.dump();

    auto resp = nsacf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::warn("amf-ngap: NSACF NumOfUEsUpdate call failed for SUPI {}: {} -- admitting, see "
                     "this function's own fail-open note",
                     supi,
                     resp.error());
        return true;
    }
    if (resp->status == 204) {
        spdlog::info("amf-ngap: NSACF admitted SUPI {} onto slice sst={} ({})",
                     supi,
                     static_cast<int>(slice.sst),
                     increase ? "INCREASE" : "DECREASE");
        return true;
    }
    if (resp->status == 200) {
        // 200 is the YAML's "Partial successful ACU operation": the body carries the real
        // AcuFailureList. Only an EXCEED_MAX_* reason is a refusal -- see
        // acu_failure_is_a_real_refusal.
        if (acu_failure_is_a_real_refusal(resp->body)) {
            spdlog::warn("amf-ngap: NSACF REFUSED SUPI {} for its slice: {}", supi, resp->body);
            return false;
        }
        spdlog::info("amf-ngap: NSACF reported a non-quota ACU failure for SUPI {} ({}) -- "
                     "admitting, it holds no quota for this slice",
                     supi,
                     resp->body);
        return true;
    }
    spdlog::warn("amf-ngap: NSACF NumOfUEsUpdate returned unexpected status {} for SUPI {} -- "
                 "admitting, see this function's own fail-open note",
                 resp->status,
                 supi);
    return true;
}

// ADR-0486: TS 23.502 §4.13.3.1 step 5, Nsmsf_SMService_Activate (TS29540_Nsmsf_SMService.yaml
// PUT /ue-contexts/{supi}, UeSmsContextData: supi, amfId, accessType are the YAML's required
// members). Returns true only on the SMSF's positive answer (201/204) -- the "SMS allowed" bit
// may only be set "after the SMSF has confirmed that the activation of the SMS service was
// successful" (TS 24.501 §5.5.1.2.4). Every failure returns false: unlike NSAC's fail-open, a
// failed activation genuinely means SMS is not available, and §5.5.1.2.4 then says "SMS over NAS
// not allowed" while the registration itself proceeds.
//
// Disclosed: the SMSF is this config's smsf_base_url (single-SMSF lab), not TS 23.501 §6.3.10
// SMSF selection from the UDM's UE-context-in-SMSF data or NRF discovery; the SMS Subscription
// data check of step 3 is not made (no Nudm_SDM_Get of sms-data from the AMF yet).
bool activate_sms_at_smsf(const PeerEndpoints& peers,
                          sbi_core::http2::Client& smsf_client,
                          sbi_core::OAuth2Client& smsf_oauth,
                          const std::string& amf_instance_id,
                          const std::string& supi,
                          amf::Access access,
                          const std::string& rat_type) {
    if (peers.smsf_base.empty()) {
        return false;
    }
    const auto token = smsf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no SMSF token, SMS over NAS not activated for SUPI {}: {}",
                     supi,
                     token.error());
        return false;
    }
    sbi_core::http2::ClientRequest http_req;
    http_req.method = "PUT";
    // ADR-0605: the SUPI is encoded as one path segment (peer_uris.hpp).
    http_req.url = amf::peer_uris::smsf_ue_context(peers.smsf_base, supi);
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = nlohmann::json{
        {"supi", supi},
        {"amfId", amf_instance_id},
        {"accessType", amf::sbi_name(access)},
        {"ratType",
         rat_type}}.dump();
    const auto resp = smsf_client.send(http_req);
    if (!resp.has_value() || (resp->status != 201 && resp->status != 204)) {
        spdlog::warn("amf-ngap: Nsmsf_SMService_Activate failed for SUPI {} ({}) -- SMS over NAS "
                     "not allowed",
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return false;
    }
    spdlog::info("amf-ngap: SMSF activated SMS over NAS for SUPI {}", supi);
    return true;
}

// TS 23.502 4.13.3.2, Nsmsf_SMService_Deactivate.
void deactivate_sms_at_smsf(const PeerEndpoints& peers,
                            sbi_core::http2::Client& smsf_client,
                            sbi_core::OAuth2Client& smsf_oauth,
                            const std::string& supi) {
    if (peers.smsf_base.empty()) {
        return;
    }
    const auto token = smsf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn(
            "amf-ngap: no SMSF token, SMS of SUPI {} not deactivated: {}", supi, token.error());
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = amf::peer_uris::smsf_ue_context(peers.smsf_base, supi);
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = smsf_client.send(req);
    if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
        spdlog::warn("amf-ngap: Nsmsf_SMService_Deactivate failed for SUPI {}: {}",
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

// The peers that hold something of a registered UE.
Nssai nssai_of(const nlohmann::json& registration) {
    Nssai out;
    for (const auto& entry : registration.value("nssai", nlohmann::json::array())) {
        SNssaiBytes slice{.sst = entry.at("sst").get<std::uint8_t>(), .sd = std::nullopt};
        if (entry.contains("sd")) {
            slice.sd = entry.at("sd").get<std::array<std::uint8_t, 3>>();
        }
        out.push_back(slice);
    }
    return out;
}

// Npcf_AMPolicyControl_Delete, Npcf_UEPolicyControl_Delete. Best effort, as all of the end of a
// registration: it must not hang on a peer.
void delete_policy_association(const PeerEndpoints& peers,
                               const char* service,
                               sbi_core::http2::Client& pcf_client,
                               sbi_core::OAuth2Client& pcf_oauth,
                               const std::string& supi,
                               const std::string& pol_asso_id) {
    const auto token = pcf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no PCF token, association {} of {} of SUPI {} not deleted: {}",
                     pol_asso_id,
                     service,
                     supi,
                     token.error());
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = peers.pcf_base + "/" + service + "/v1/policies/" + pol_asso_id;
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = pcf_client.send(req);
    if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
        spdlog::warn("amf-ngap: association {} of {} of SUPI {} not deleted: {}",
                     pol_asso_id,
                     service,
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

// TS 23.502 4.2.2.3.2 steps 2 to 6: what the SMFs and the PCF have of the UE.
void end_sessions_and_policy(const PeerEndpoints& peers,
                             const PeerClients& clients,
                             const std::string& supi,
                             const nlohmann::json& ue_context,
                             bool sessions) {
    if (sessions && ue_context.contains("smContextRefs")) {
        std::vector<std::string> refs;
        for (const auto& ref : ue_context.at("smContextRefs")) {
            refs.push_back(ref.get<std::string>());
        }
        note_releases(peers, refs);
        for (const auto& ref : refs) {
            release_sm_context(peers, clients.smf, clients.smf_oauth, ref);
        }
    }
    const auto registration = ue_context.value("registration", nlohmann::json::object());
    if (registration.contains("polAssoId")) {
        delete_policy_association(peers,
                                  kAmPolicy,
                                  clients.pcf,
                                  clients.pcf_oauth,
                                  supi,
                                  registration.at("polAssoId").get<std::string>());
    } else {
        spdlog::warn("amf-ngap: no AM Policy Association is known for SUPI {}", supi);
    }
    if (registration.contains("uePolAssoId")) {
        delete_policy_association(peers,
                                  kUePolicy,
                                  clients.pcf,
                                  clients.pcf_oauth,
                                  supi,
                                  registration.at("uePolAssoId").get<std::string>());
    }
}

// The places in the slices (TS 23.502 4.2.11.2) and the SMS (4.13.3.2).
void end_admission_and_sms(const PeerEndpoints& peers,
                           const PeerClients& clients,
                           const std::string& supi,
                           amf::Access access,
                           const nlohmann::json& registration) {
    for (const auto& slice : nssai_of(registration)) {
        report_ue_to_nsacf(peers,
                           clients.nsacf,
                           clients.nsacf_oauth,
                           supi,
                           access,
                           slice,
                           /*increase=*/false);
    }
    if (registration.value("smsAllowed", false)) {
        deactivate_sms_at_smsf(peers, clients.smsf, clients.smsf_oauth, supi);
    }
}

void finish_registration(const PeerEndpoints& peers,
                         sbi_core::http2::Client& nsacf_client,
                         sbi_core::OAuth2Client& nsacf_oauth,
                         sbi_core::http2::Client& smsf_client,
                         sbi_core::OAuth2Client& smsf_oauth,
                         sbi_core::http2::Client& smf_client,
                         sbi_core::OAuth2Client& smf_oauth,
                         sbi_core::http2::Client& pcf_client,
                         sbi_core::OAuth2Client& pcf_oauth,
                         UeContextStore& ue_contexts,
                         NgapUeRegistry& ue_ngap_registry,
                         const std::string& amf_instance_id,
                         ngap_core::SctpSocket& assoc,
                         UeSecurityContextStore& ue_security_contexts,
                         AmfUeIdIndexStore& amf_ue_id_index,
                         std::uint8_t amf_region_id,
                         std::uint16_t amf_set_id,
                         std::uint8_t amf_pointer,
                         UeAuthState& auth_state,
                         amf::nas::SecurityModeCompleteOutcome outcome,
                         std::optional<SubscribedNssai> subscribed,
                         const ConcreteProtocolIE_Container* location) {
    // The COUNTs of the last SECURITY MODE COMMAND and its answer; 0, but for a second one.
    const auto smc_count = auth_state.security_mode_commands - 1;

    // ADR-0278: Network Slice Admission Control, BEFORE the UE is told it is registered.
    //
    // Placement is the whole point. ADR-0277 called NSACF after RegistrationAccept, which counts
    // the UE correctly but can only ever report a refusal -- by then the UE has been told it is
    // registered. TS 23.501 §5.15.11 makes NSAC a control on how many UEs may BE registered, so
    // the decision has to precede the Accept. The count is still taken here (the UE is admitted
    // the moment AMF decides to accept it), so a refusal consumes nothing.
    //
    // ADR-0871: first which slices the UE may have, then a place in each of them. One without a
    // place is told to the UE as rejected; the registration fails only when none is left.
    const auto& registration = auth_state.from_eps
                                   ? sbi_gen::UeSignallingType::MOBILITY_REGISTRATION
                                   : sbi_gen::UeSignallingType::INITIAL_REGISTRATION;
    note_signalling(auth_state.supi, registration);
    const auto reject = [&](std::uint8_t cause, const Nssai& rejected) {
        note_signalling(auth_state.supi, registration, /*rejected=*/true);
        send_downlink_nas_transport(
            assoc,
            auth_state.amf_ue_id,
            auth_state.ran_ue_id,
            amf::nas::encode_registration_reject(
                *auth_state.knas_int, *auth_state.knas_enc, smc_count + 1, cause, rejected),
            {},
            std::exchange(auth_state.old_amf, {}));
        spdlog::warn(
            "amf-ngap: REGISTRATION REJECTED for SUPI {}, 5GMM cause #{}", auth_state.supi, cause);
    };
    // ADR-0884, TS 24.501 5.5.1.2.8 f): a UE that was registered and registers anew, now known to
    // be the genuine one, has nothing left of before. The SMF ends its sessions, and their
    // charging.
    ue_ngap_registry.release_old_connection(auth_state.supi,
                                            static_cast<std::uint32_t>(auth_state.amf_ue_id));
    synchronize_pdu_sessions(
        peers, smf_client, smf_oauth, ue_contexts, auth_state.supi, /*ue_status=*/0);
    // ADR-0894: TS 23.502 4.2.2.2.2 step 12, before the UE takes a place in a slice.
    auth_state.pei = outcome.pei;
    if (peers.equipment_check != nullptr &&
        !peers.equipment_check->may_register(auth_state.pei, auth_state.supi)) {
        reject(kMmCauseIllegalMe, {});
        return;
    }
    // ADR-0896: TS 23.502 4.2.2.2.2 step 14a. The new registration has its own callback URI, and
    // is known here before the UDM hears of it: a notice for the one before does not end it.
    const auto registration_id = sbi_core::generate_uuid_v4();
    std::optional<std::string> old_policy;
    std::optional<std::string> old_ue_policy;
    ue_contexts.change(
        auth_state.supi,
        [&](nlohmann::json& c) {
            if (c.contains("registration") && c.at("registration").contains("polAssoId")) {
                old_policy = c.at("registration").at("polAssoId").get<std::string>();
            }
            if (c.contains("registration") && c.at("registration").contains("uePolAssoId")) {
                old_ue_policy = c.at("registration").at("uePolAssoId").get<std::string>();
            }
            c["registration"] = registration_json(auth_state, registration_id);
        },
        /*create=*/true);
    if (old_policy.has_value()) {
        delete_policy_association(
            peers, kAmPolicy, pcf_client, pcf_oauth, auth_state.supi, *old_policy);
    }
    if (old_ue_policy.has_value()) {
        delete_policy_association(
            peers, kUePolicy, pcf_client, pcf_oauth, auth_state.supi, *old_ue_policy);
    }
    const auto reject_known = [&](std::uint8_t cause, const Nssai& rejected) {
        reject(cause, rejected);
        ue_contexts.remove(auth_state.supi);
        if (peers.udm_registration != nullptr) {
            peers.udm_registration->purge(auth_state.supi, auth_state.access);
        }
    };
    if (peers.udm_registration != nullptr) {
        amf::UdmRegistrationRequest at_udm;
        at_udm.supi = auth_state.supi;
        at_udm.access = auth_state.access;
        at_udm.rat_type = auth_state.known_rat_type();
        at_udm.pei = auth_state.pei;
        at_udm.initial = !auth_state.from_eps;
        at_udm.dereg_callback_uri = amf::peer_uris::deregistration_callback(
            peers.self_base, auth_state.supi, registration_id);
        if (const auto cause = peers.udm_registration->register_amf(std::move(at_udm))) {
            reject(*cause, {});
            ue_contexts.remove(auth_state.supi);
            return;
        }
    }
    auto slices = decide_slices_for(peers,
                                    auth_state.supi,
                                    outcome.requested_nssai,
                                    outcome.slice_authentication || auth_state.slice_authentication,
                                    std::move(subscribed));
    if (!slices.has_value()) {
        reject_known(kMmCauseProtocolErrorUnspecified, {});
        return;
    }
    // ADR-0907: a UE whose slices all wait is registered and has none for now. Behind an N3IWF or
    // TNGF it gets its Accept only with the context setup, which needs an allowed slice.
    const auto none_left = [&] {
        return slices->allowed.empty() &&
               (slices->pending.empty() || auth_state.access != amf::Access::ThreeGpp);
    };
    if (none_left()) {
        reject_known(kMmCauseNoNetworkSlicesAvailable, outcome.requested_nssai.value_or(Nssai{}));
        return;
    }
    std::erase_if(slices->allowed, [&](const SNssaiBytes& slice) {
        if (report_ue_to_nsacf(peers,
                               nsacf_client,
                               nsacf_oauth,
                               auth_state.supi,
                               auth_state.access,
                               slice,
                               /*increase=*/true)) {
            return false;
        }
        if (outcome.requested_nssai.has_value() && slices->rejected.size() < kMaxAllowedNssai) {
            slices->rejected.push_back(slice);
        }
        return true;
    });
    if (none_left()) {
        // TS 24.501 §8.2.8 RegistrationReject with 5GMM cause 0x45
        // (INSUFFICIENT_RESOURCES_FOR_SLICE). Secured, because SecurityModeComplete just
        // succeeded and a NAS context exists -- see encode_registration_reject.
        constexpr std::uint8_t kMmCauseInsufficientResourcesForSlice = 0x45;
        reject_known(kMmCauseInsufficientResourcesForSlice, {});
        // No security context is persisted and no PCF association is created: this UE is not
        // registered, so leaving either behind would make it look like it was.
        //
        // The phase is deliberately NOT rewound. This association's UeAuthState has no
        // "awaiting a fresh RegistrationRequest" phase to go back to (the machine starts at
        // AwaitingAuthenticationResponse), and inventing one would be a state-machine change
        // dressed as an error path. A retrying UE arrives as a new InitialUEMessage, which gets a
        // fresh UeAuthState of its own -- so the real retry path already works, and this
        // association is simply finished.
        return;
    }

    const auto uuaa = uuaa_at_registration(peers,
                                           ue_contexts,
                                           auth_state.supi,
                                           auth_state.access,
                                           outcome.service_level_aa,
                                           slices->allowed,
                                           /*initial=*/true);
    if (!uuaa.has_value() || uuaa->rejected) {
        for (const auto& slice : slices->allowed) { // their places
            report_ue_to_nsacf(peers,
                               nsacf_client,
                               nsacf_oauth,
                               auth_state.supi,
                               auth_state.access,
                               slice,
                               /*increase=*/false);
        }
        constexpr std::uint8_t kMmCauseUasServicesNotAllowed = 79;
        reject_known(uuaa.has_value() ? kMmCauseUasServicesNotAllowed
                                      : kMmCauseProtocolErrorUnspecified,
                     {});
        return;
    }
    auth_state.look_at_uuaa = true;

    auth_state.allowed_nssai = slices->allowed;
    auth_state.pending_nssai = slices->pending;

    // ADR-0486: TS 23.502 §4.13.3.1 steps 5-9 -- activate at the SMSF before the Accept, and set
    // "SMS over NAS allowed" only on its positive answer.
    // ADR-0890: the whole request in the NAS message container counts, not the cleartext one.
    auth_state.sms_requested = outcome.sms_requested.value_or(auth_state.sms_requested);
    if (auth_state.sms_requested) {
        auth_state.sms_allowed = activate_sms_at_smsf(peers,
                                                      smsf_client,
                                                      smsf_oauth,
                                                      amf_instance_id,
                                                      auth_state.supi,
                                                      auth_state.access,
                                                      auth_state.known_rat_type());
    }

    const auto tmsi = ue_security_contexts.allocate_tmsi();
    auth_state.reached_by(tmsi);
    // ADR-0754: the TAI list (TS 24.501 V19.8.0 table 8.2.7.1.1, 9.11.3.9) -- the TAI of this
    // message's NR User Location Information. Without one the UE's TAI list is empty, so TS 24.501
    // 5.5.1.3.2 a) makes every later RRC connection a mobility registration update.
    amf::nas::RegistrationAcceptExtras accept_extras;
    if (const auto tai = paging::nr_tai_from_ies(location)) {
        accept_extras.tai = amf::nas::TrackingAreaIdentity{tai->plmn, tai->tac};
    }
    accept_extras.ims_vops_3gpp = peers.ims_voice_over_ps_3gpp;
    if (auth_state.access == amf::Access::ThreeGpp) {
        accept_extras.t3512 = peers.t3512;
    }
    accept_extras.allowed_nssai = slices->allowed;
    accept_extras.rejected_nssai = slices->rejected;
    accept_extras.configured_nssai = slices->configured;
    accept_extras.pending_nssai = slices->pending;
    accept_extras.service_level_aa = uuaa->for_accept;
    radio_at_registration(peers,
                          ue_contexts,
                          auth_state,
                          {.initial = true,
                           .racs = outcome.racs || auth_state.radio.racs,
                           .id = outcome.radio_capability_id},
                          accept_extras);
    auth_state.pc5.lte = auth_state.pc5.lte || outcome.pc5.lte;
    auth_state.pc5.nr = auth_state.pc5.nr || outcome.pc5.nr;
    // Without an answer of the UDM the UE is registered and not authorized.
    auth_state.v2x =
        v2x_subscribed(peers, auth_state.supi, auth_state.pc5).value_or(nlohmann::json::object());
    const auto reg_accept_nas = amf::nas::encode_registration_accept(*auth_state.knas_int,
                                                                     *auth_state.knas_enc,
                                                                     smc_count + 1,
                                                                     tmsi,
                                                                     amf_region_id,
                                                                     amf_set_id,
                                                                     amf_pointer,
                                                                     auth_state.sms_allowed,
                                                                     accept_extras);
    // ADR-0665: TS 23.502 4.2.2.2.2 step 21 / TS 38.413 8.3.1 -- the Registration Accept goes in an
    // INITIAL CONTEXT SETUP REQUEST, so the gNB sets up the UE context (and the AS security context
    // from KgNB) that a later PDU Session Resource Setup needs. KgNB per TS 33.501 Annex A.9 from
    // the fresh KAMF and "the uplink NAS COUNT corresponding to the most recent NAS Security Mode
    // Complete" (TS 33.501 V19.7.0 6.8.1.2.2, 6.8.1.3), which this AMF verified at uplink COUNT 0.
    const auto security_caps =
        amf::ngap::ngap_security_capabilities(auth_state.ue_security_capability);
    std::vector<std::uint8_t> ics_bytes;
    auth_state.kgnb_count = smc_count;
    auth_state.context_setup_due = auth_state.allowed_nssai.empty();
    if (security_caps.has_value() && !auth_state.context_setup_due) {
        amf::ngap::InitialContextSetupInput ics;
        ics.amf_ue_id = static_cast<std::uint32_t>(auth_state.amf_ue_id);
        ics.ran_ue_id = static_cast<std::uint32_t>(auth_state.ran_ue_id);
        encode_plmn_identity(kMcc, kMnc, ics.plmn.data());
        ics.amf_region_id = amf_region_id;
        ics.amf_set_id = amf_set_id;
        ics.amf_pointer = amf_pointer;
        ics.allowed_nssai = auth_state.allowed_nssai;
        ics.security_capabilities = *security_caps;
        ics.kgnb = aka_crypto::derive_kgnb(
            *auth_state.kamf, smc_count, static_cast<std::uint8_t>(auth_state.access));
        ics.nas_pdu = nas_for_context_setup(auth_state, reg_accept_nas);
        add_radio(ics, peers, auth_state.radio);
        const auto policy = stored_policy(ue_contexts, auth_state.supi);
        ics.rfsp = policy.rfsp;
        ics.time = policy.time;
        ics.v2x.context = auth_state.v2x;
        ics.old_amf = auth_state.old_amf;
        ics_bytes = amf::ngap::encode_initial_context_setup_request(ics);
    }
    if (!ics_bytes.empty()) {
        assoc.send(ics_bytes);
        auth_state.old_amf.clear();
        spdlog::info("amf-ngap: sent InitialContextSetupRequest with RegistrationAccept ({} bytes, "
                     "tmsi={:08x}), AMF-UE-NGAP-ID={}",
                     reg_accept_nas.size(),
                     tmsi,
                     auth_state.amf_ue_id);
    } else if (auth_state.context_setup_due) {
        spdlog::info("amf-ngap: SUPI {} is registered, its slices {} wait for their own "
                     "authentication",
                     auth_state.supi,
                     to_string(auth_state.pending_nssai));
        send_downlink_nas_transport(assoc,
                                    auth_state.amf_ue_id,
                                    auth_state.ran_ue_id,
                                    reg_accept_nas,
                                    {},
                                    std::exchange(auth_state.old_amf, {}));
    } else {
        // Disclosed fallback: without the UE security capability (mandatory in the
        // RegistrationRequest, so only a malformed one) or on an encoding failure, the UE still
        // gets its Registration Accept, but the gNB gets no UE context and no user plane can be set
        // up for this UE.
        spdlog::error("amf-ngap: no InitialContextSetupRequest for AMF-UE-NGAP-ID={} ({}) -- "
                      "sending the RegistrationAccept in DownlinkNASTransport instead",
                      auth_state.amf_ue_id,
                      security_caps.has_value() ? "PER encoding failed"
                                                : "no usable UE security capability");
        send_downlink_nas_transport(assoc,
                                    auth_state.amf_ue_id,
                                    auth_state.ran_ue_id,
                                    reg_accept_nas,
                                    {},
                                    std::exchange(auth_state.old_amf, {}));
    }

    // ADR-0393: this UE's own 5G-GUTI, kept on the association's auth_state (not just a local
    // built conditionally for the LI hook below) so a later Deregistration on this SAME
    // association can report a real gUTI in its own xIRIs, and so the persisted tmsi is available
    // to clean up UeSecurityContextStore/AmfUeIdIndexStore when this UE deregisters.
    GutiParts guti;
    guti.mcc = kMcc;
    guti.mnc = kMnc;
    guti.amf_region_id = amf_region_id;
    guti.amf_set_id = amf_set_id;
    guti.amf_pointer = amf_pointer;
    guti.five_g_tmsi = tmsi;
    auth_state.guti = guti;
    auth_state.tmsi = tmsi;
    ue_contexts.change(auth_state.supi, [&](nlohmann::json& c) {
        c["registration"] = registration_json(auth_state, registration_id);
    });

    // LI IRI-POI hooks at REGISTRATION ACCEPT. No-op unless LI is enabled and this SUPI is a
    // provisioned target; the POI applies each task's X1 IdentifierAssociationExtensions gating
    // (TS 33.128 6.2.2.2.1) itself. Delivery is best-effort (never breaks the registration).
    //  - Registration (TS 33.127 6.2.2.4, ADR-0378): the AMF has admitted the UE and assigned its
    //    5G-GUTI. Disclosed: a stricter POI would wait for RegistrationComplete and carry the UE's
    //    actual registration type.
    //  - IdentifierAssociation (TS 33.128 6.2.2.2.7, ADR-0440): "a REGISTRATION ACCEPT message ...
    //    has been sent by the AMF towards a target UE" -> generate immediately, "regardless of
    //    whether the REGISTRATION ACCEPT ... procedure is subsequently successfully completed".
    //    The mandatory location is this UplinkNASTransport's own UserLocationInformation (TS
    //    38.413 makes it mandatory there): the UE's location as of the message the Accept answers.
    //  - ADR-0461: the POI is told this UE is now 5GMM-REGISTERED (GUTI, location, accept time)
    //    BEFORE the is_target check below, for every UE: a warrant activated later needs it for
    //    AMFStartOfInterceptionWithRegisteredUE (6.2.2.2.5), and ordering it first means a warrant
    //    activated concurrently is caught by at least one of the two paths.
    const auto registration_location = g_li_poi != nullptr || g_event_notifier != nullptr
                                           ? user_location_from_ies(location)
                                           : std::nullopt;
    // ADR-0651: Namf_EventExposure REGISTRATION_STATE_REPORT (REGISTERED) and LOCATION_REPORT, at
    // the same point as the LI Registration hook (REGISTRATION ACCEPT sent).
    notify_ue_event(
        UeEvent::Kind::Registered, auth_state.supi, registration_location, auth_state.access);
    charge_registration(peers,
                        auth_state.from_eps ? "MOBILITY" : "INITIAL",
                        auth_state,
                        location,
                        outcome.requested_nssai);
    // ADR-0656: what paging needs once the UE is CM-IDLE: the 5G-S-TMSI of the 5G-GUTI just
    // assigned, and the TAI of this message's User Location Information.
    if (g_paging != nullptr) {
        g_paging->note_registered(
            auth_state.supi,
            paging::PagingTarget{.s_tmsi = paging::FiveGSTmsi{amf_set_id, amf_pointer, tmsi},
                                 .last_tai = paging::nr_tai_from_ies(location)});
    }
    if (g_li_poi != nullptr) {
        g_li_poi->note_registered(auth_state.supi, guti, registration_location, auth_state.access);
    }
    if (g_li_poi != nullptr && g_li_poi->is_target(auth_state.supi)) {
        g_li_poi->report_registration(auth_state.supi, guti, auth_state.access);
        if (registration_location) {
            g_li_poi->report_identifier_association(auth_state.supi, guti, *registration_location);
        } else {
            spdlog::warn("amf-li-poi: UplinkNASTransport UserLocationInformation is absent or an "
                         "unmodelled branch -- AMFIdentifierAssociation (location M) not emitted");
        }
    }

    // Real, persistent security context (gap-closure task #100/ADR-0075) -- uplink_count=1 and
    // downlink_count=2 (one more each after a second SECURITY MODE COMMAND) are the NEXT expected
    // values (SecurityModeComplete already consumed uplink_count=0; RegistrationAccept just
    // consumed downlink_count=1), matching
    // UeSecurityContextStore::next_uplink_count/next_downlink_count's own "allocate then use"
    // pre-increment convention -- the value stored here is what the NEXT real message on either
    // side will use.
    amf::UeSecurityContext ctx;
    ctx.supi = auth_state.supi;
    ctx.kamf = *auth_state.kamf;
    ctx.ngksi = auth_state.ngksi;
    ctx.uplink_count = smc_count + 1;
    ctx.downlink_count = smc_count + 2;
    ctx.eps_algorithms = auth_state.eps_algorithms;
    ctx.s1_ue_network_capability = auth_state.s1_ue_network_capability;
    ctx.ue_security_capability = auth_state.ue_security_capability;
    ctx.nas_algorithms = auth_state.nas_algorithms;
    ctx.allowed_nssai = auth_state.allowed_nssai;
    ctx.pending_nssai = auth_state.pending_nssai;
    ctx.sms_allowed = auth_state.sms_allowed;
    ctx.pei = auth_state.pei;
    ctx.access = auth_state.access;
    ue_security_contexts.put(tmsi, ctx);
    if (ctx.access == amf::Access::ThreeGpp) { // the key chain is for handovers between gNBs
        ue_security_contexts.start_as_keys(tmsi, ctx.kamf, smc_count);
    }

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0090): real cross-association
    // index -- see amf_ue_id_index_store.hpp's own comment for why PathSwitchRequest (arriving on
    // a brand new association, from a different gNB) needs this to find this UE's persisted
    // security context by AMF-UE-NGAP-ID alone.
    amf_ue_id_index.put(auth_state.amf_ue_id, tmsi);

    auth_state.phase = UeAuthState::Phase::AwaitingRegistrationComplete;
}

// ADR-0933: true when another AMF goes on with the registration, since it serves a slice the UE may
// have and this AMF does not. Nothing of the UE is kept here then.
bool other_amf_takes(const PeerEndpoints& peers,
                     const amf::nas::SecurityModeCompleteOutcome& outcome,
                     const SubscribedNssai& subscribed,
                     const ConcreteProtocolIE_Container* message,
                     UeAuthState& ue) {
    if (peers.reallocation == nullptr || ue.access != amf::Access::ThreeGpp || ue.from_eps ||
        ue.ran_node_id.is_null() ||
        !amf::needs_other_amf(
            outcome.requested_nssai, subscribed, *peers.supported_slices->now())) {
        return false;
    }
    const auto at = user_location_from_ies(message);
    const auto location = at.has_value() ? to_sbi_user_location(*at) : std::nullopt;
    amf::ReallocatedUe moved;
    moved.registration = outcome.request.empty() ? ue.first_request : outcome.request;
    if (!location.has_value() || moved.registration.empty()) {
        return false;
    }
    auto& security = moved.ue.security;
    security.supi = ue.supi;
    security.kamf = *ue.kamf;
    security.ngksi = ue.ngksi;
    security.uplink_count = security.downlink_count = ue.security_mode_commands;
    security.nas_algorithms = ue.nas_algorithms;
    security.ue_security_capability = ue.ue_security_capability;
    security.eps_algorithms = ue.eps_algorithms;
    security.s1_ue_network_capability = ue.s1_ue_network_capability;
    security.pei = outcome.pei;
    security.access = ue.access;
    moved.ran_ue_id = static_cast<std::uint32_t>(ue.ran_ue_id);
    moved.ran_node_id = ue.ran_node_id;
    moved.initial_amf_name = peers.amf_name;
    moved.location = *location;
    return peers.reallocation->hand_over(
        outcome.requested_nssai, subscribed, tai_json(at->nr->tai), std::move(moved));
}

void handle_uplink_nas_transport_smc_complete(const PeerEndpoints& peers,
                                              sbi_core::http2::Client& nsacf_client,
                                              sbi_core::OAuth2Client& nsacf_oauth,
                                              sbi_core::http2::Client& smsf_client,
                                              sbi_core::OAuth2Client& smsf_oauth,
                                              sbi_core::http2::Client& smf_client,
                                              sbi_core::OAuth2Client& smf_oauth,
                                              sbi_core::http2::Client& pcf_client,
                                              sbi_core::OAuth2Client& pcf_oauth,
                                              UeContextStore& ue_contexts,
                                              NgapUeRegistry& ue_ngap_registry,
                                              const std::string& amf_instance_id,
                                              ngap_core::SctpSocket& assoc,
                                              UeSecurityContextStore& ue_security_contexts,
                                              AmfUeIdIndexStore& amf_ue_id_index,
                                              std::uint8_t amf_region_id,
                                              std::uint16_t amf_set_id,
                                              std::uint8_t amf_pointer,
                                              UeAuthState& auth_state,
                                              const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value()) {
        return;
    }

    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        spdlog::warn("amf-ngap: received a post-SecurityModeCommand UplinkNASTransport with no "
                     "NAS security context (out-of-order message or lost association state), "
                     "ignoring");
        return;
    }

    // The COUNTs of the last SECURITY MODE COMMAND and its answer; 0, but for a second one.
    const auto smc_count = auth_state.security_mode_commands - 1;
    auto outcome = amf::nas::decode_security_mode_complete(
        *auth_state.knas_int, *auth_state.knas_enc, smc_count, *nas_pdu_bytes_opt);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: UplinkNASTransport's NAS-PDU is not shaped like a "
                     "SecurityModeComplete, ignoring");
        return;
    }
    if (!outcome->mac_valid) {
        spdlog::warn("amf-ngap: SecurityModeComplete MAC verification FAILED for SUPI {} -- wrong "
                     "keys, a tampered/replayed message, or a NAS COUNT desync",
                     auth_state.supi);
        return;
    }

    spdlog::info("amf-ngap: SecurityModeComplete verified OK for SUPI {} -- NAS security context "
                 "active",
                 auth_state.supi);
    // ADR-0930, TS 24.501 5.4.2.2: a UE that can go to 4G is told its algorithms there. That it can
    // is no cleartext IE, so it takes a second SECURITY MODE COMMAND.
    if (auth_state.whole_request.has_value()) {
        outcome = std::move(auth_state.whole_request);
        auth_state.whole_request.reset();
    } else if (peers.n26 != nullptr && !auth_state.eps_algorithms.has_value() &&
               auth_state.access == amf::Access::ThreeGpp &&
               !outcome->s1_ue_network_capability.empty()) {
        auth_state.eps_algorithms = amf::select_nas_algorithms(outcome->s1_ue_network_capability,
                                                               peers.n26->eps_algorithms());
        if (auth_state.eps_algorithms.has_value()) {
            auth_state.s1_ue_network_capability = outcome->s1_ue_network_capability;
            auth_state.whole_request = std::move(outcome);
            send_downlink_nas_transport(
                assoc,
                auth_state.amf_ue_id,
                auth_state.ran_ue_id,
                amf::nas::encode_security_mode_command(
                    *auth_state.knas_int,
                    *auth_state.knas_enc,
                    auth_state.ue_security_capability,
                    /*downlink_count=*/auth_state.security_mode_commands++,
                    /*request_imeisv=*/false,
                    {},
                    {.ngksi = auth_state.ngksi,
                     .eps_algorithms = eps_algorithms_octet(*auth_state.eps_algorithms),
                     .s1_ue_network_capability = auth_state.s1_ue_network_capability}));
            return;
        }
    }

    const auto* location = msg.value.choice.UplinkNASTransport.protocolIEs;
    auto subscribed = subscribed_slices(peers, auth_state.supi);
    if (subscribed.has_value() &&
        other_amf_takes(peers, *outcome, *subscribed, location, auth_state)) {
        *auth_state.left = true;
        auth_state.supi.clear();
        return;
    }
    finish_registration(peers,
                        nsacf_client,
                        nsacf_oauth,
                        smsf_client,
                        smsf_oauth,
                        smf_client,
                        smf_oauth,
                        pcf_client,
                        pcf_oauth,
                        ue_contexts,
                        ue_ngap_registry,
                        amf_instance_id,
                        assoc,
                        ue_security_contexts,
                        amf_ue_id_index,
                        amf_region_id,
                        amf_set_id,
                        amf_pointer,
                        auth_state,
                        std::move(*outcome),
                        std::move(subscribed),
                        location);
}

// ADR-0754, TS 23.502 V19.9.0 4.2.2.2.2 step 22 / TS 24.501 V19.8.0 5.5.1.3.4: REGISTRATION
// COMPLETE acknowledging the new 5G-GUTI of a registration update. The UE is then registered under
// it: the old 5G-GUTI's security context is removed, and the association serves the procedures of
// a registered UE (Phase::Done). Unlike the initial registration's handler there is nothing to set
// up at the PCF, SMSF or NSACF -- the UE never left this AMF.
void handle_uplink_nas_transport_registration_update_complete(
    UeSecurityContextStore& ue_security_contexts,
    UeAuthState& auth_state,
    const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value() || !auth_state.knas_int.has_value() ||
        !auth_state.knas_enc.has_value() || !auth_state.tmsi.has_value()) {
        return;
    }
    const auto outcome = amf::nas::decode_registration_complete(*auth_state.knas_int,
                                                                *auth_state.knas_enc,
                                                                auth_state.next_uplink_count,
                                                                *nas_pdu_bytes_opt);
    if (!outcome.has_value() || !outcome->mac_valid) {
        spdlog::warn(
            "amf-ngap: expected the RegistrationComplete of SUPI {}'s registration update, "
            "got a message that is not one or does not verify -- ignoring",
            auth_state.supi);
        return;
    }
    auth_state.next_uplink_count = outcome->uplink_count + 1;
    ue_security_contexts.advance_uplink_count(*auth_state.tmsi, auth_state.next_uplink_count);
    if (auth_state.previous_tmsi.has_value()) {
        ue_security_contexts.remove(*auth_state.previous_tmsi);
        auth_state.previous_tmsi.reset();
    }
    auth_state.phase = UeAuthState::Phase::Done;
    spdlog::info("amf-ngap: RegistrationComplete verified for SUPI {} -- registration update done, "
                 "5G-TMSI {:08x}",
                 auth_state.supi,
                 *auth_state.tmsi);
}

// The AM Policy Association of a registered UE (TS 23.502 4.2.2.2.2 step 16).
void establish_am_policy(const PeerEndpoints& peers,
                         sbi_core::http2::Client& pcf_client,
                         sbi_core::OAuth2Client& pcf_oauth,
                         UeContextStore& ue_contexts,
                         UeAuthState& auth_state) {
    auto token = pcf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain PCF bearer token: {}", token.error());
        return;
    }

    sbi_gen::PolicyAssociationRequest_Npcf_AMPolicyControl preq{};
    preq.supi = auth_state.supi;
    preq.pei = auth_state.pei; // TS 23.502 4.2.2.2.1: the AMF passes the PEI to the PCF and the SMF
    preq.notificationUri = amf::peer_uris::am_policy_callback(peers.self_base, auth_state.supi);
    // TS 29.507 5.8: features 10, AMInfluence (ADR-0917), and 13, 5GAccessStratumTime (ADR-0921).
    preq.suppFeat = "1200";
    preq.accessType = sbi_gen::AccessType_CommonData{};
    preq.accessType->value = amf::sbi_name(auth_state.access);
    preq.ratType = auth_state.known_rat_type();

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = peers.pcf_base + "/npcf-am-policy-control/v1/policies";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = nlohmann::json(preq).dump();

    auto resp = pcf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::error("amf-ngap: PCF CreateIndividualAMPolicyAssociation call failed: {}",
                      resp.error());
        return;
    }
    if (resp->status != 201) {
        spdlog::error("amf-ngap: PCF CreateIndividualAMPolicyAssociation returned unexpected "
                      "status {} for SUPI {}",
                      resp->status,
                      auth_state.supi);
        return;
    }

    nlohmann::json association_json;
    try {
        association_json = nlohmann::json::parse(resp->body);
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("amf-ngap: PCF returned a malformed PolicyAssociation: {}", e.what());
        return;
    }

    // ADR-0393: capture the real AM Policy Association id, the same ADR-0249 Location-header
    // pattern SMF's smContextRef capture already established. Without this AMF has no handle to
    // terminate the association with (TS 29.507's DELETE .../policies/{polAssoId}) when the UE
    // later deregisters -- see handle_uplink_nas_transport_deregistration's own header comment.
    for (const auto& [name, value] : resp->headers) {
        std::string lower_name;
        lower_name.reserve(name.size());
        for (const char c : name) {
            lower_name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        if (lower_name == "location") {
            const auto slash = value.find_last_of('/');
            auth_state.pol_asso_id = slash == std::string::npos ? value : value.substr(slash + 1);
            break;
        }
    }
    ue_contexts.change(
        auth_state.supi,
        [&](nlohmann::json& c) {
            auto registration = c.value("registration", nlohmann::json::object());
            if (auth_state.pol_asso_id.has_value()) {
                registration["polAssoId"] = *auth_state.pol_asso_id;
            }
            // ADR-0903: a UE from another AMF has sessions already.
            auto sessions = nlohmann::json::object();
            for (const char* key : {"smContextRefs", "smContextSnssais", "smContextDnns", "uuaa"}) {
                if (c.contains(key)) {
                    sessions[key] = c.at(key);
                }
            }
            c = std::move(association_json);
            c.update(sessions);
            c["registration"] = std::move(registration);
            if (!auth_state.v2x.empty()) { // a new registration: the PCF sends its part again
                c[amf::kV2xContext] = auth_state.v2x;
            }
        },
        /*create=*/true);
    if (!auth_state.pol_asso_id.has_value()) {
        spdlog::warn("amf-ngap: PCF CreateIndividualAMPolicyAssociation's 201 carried no Location "
                     "header -- no polAssoId stored for SUPI {}; this UE's later deregistration "
                     "cannot terminate the AM Policy Association (it will be left orphaned on "
                     "PCF)",
                     auth_state.supi);
    }

    spdlog::info("amf-ngap: AM Policy Association established with PCF for SUPI {} -- UE "
                 "registration procedure fully complete",
                 auth_state.supi);
}

// ADR-0976, TS 23.287 6.2.2: the UE Policy Association of a UE that may use V2X over PC5. The PCF
// then sends the PC5 QoS parameters for its gNB (6.5.7).
void establish_ue_policy(const PeerEndpoints& peers,
                         sbi_core::http2::Client& pcf_client,
                         sbi_core::OAuth2Client& pcf_oauth,
                         UeContextStore& ue_contexts,
                         const UeAuthState& auth_state) {
    if (auth_state.v2x.empty()) {
        return;
    }
    const auto token = pcf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no PCF token for the UE policy: {}", token.error());
        return;
    }
    const auto& pc5 = auth_state.pc5;
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = peers.pcf_base + "/" + kUePolicy + "/v1/policies";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    // TS 29.525 5.8: feature 4, V2X.
    nlohmann::json asked{
        {"notificationUri", amf::peer_uris::ue_policy_callback(peers.self_base, auth_state.supi)},
        {"supi", auth_state.supi},
        {"accessType", amf::sbi_name(auth_state.access)},
        {"pc5Capab", pc5.lte && pc5.nr ? "LTE_NR_PC5" : (pc5.lte ? "LTE_PC5" : "NR_PC5")},
        {"suppFeat", "8"}};
    if (!peers.amf_instance_id.empty()) { // the PCF sends the UE's messages to this AMF
        asked["servingNfId"] = peers.amf_instance_id;
    }
    req.body = asked.dump();
    const auto resp = pcf_client.send(req);
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("amf-ngap: no UE Policy Association for SUPI {}: {}",
                     auth_state.supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return;
    }
    const auto location = resp->headers.find("location");
    if (location == resp->headers.end()) {
        spdlog::warn("amf-ngap: the PCF gave a UE Policy Association without a Location");
        return;
    }
    const auto id = location->second.substr(location->second.rfind('/') + 1);
    const bool wanted =
        amf::wants_connection_state(nlohmann::json::parse(resp->body, nullptr, false), false);
    ue_contexts.change(auth_state.supi, [&](nlohmann::json& c) {
        c["registration"]["uePolAssoId"] = id;
        c["registration"][amf::kWantsConnectionState] = wanted;
    });
    if (peers.ue_policy_reports != nullptr) {
        peers.ue_policy_reports->set(auth_state.supi, id, wanted);
    }
    spdlog::info("amf-ngap: UE Policy Association with the PCF for SUPI {}", auth_state.supi);
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real RegistrationComplete
// handling -- see UeAuthState::Phase's own comment for why this now genuinely fires (a real UE
// acknowledging the 5G-GUTI RegistrationAccept just assigned). uplink_count=1: the first secured
// uplink message after SecurityModeComplete's own uplink_count=0.
// ADR-0277: Network Slice Admission Control during Registration.
//
// TS 23.501 §5.15.11 makes NSAC the operator's control on how many UEs may be REGISTERED on a
// slice; TS 23.502 §4.2.2.2.2 puts the invocation in the Registration procedure, with AMF as the
// requesting NF. NSACF has existed in this project since ADR-0276 and nothing called it -- this is
// that call.
//
// Real, disclosed scope, stated here rather than left to be discovered: this AMF admits the UE
// and then reports it. It does not yet REFUSE a registration whose slice NSACF rejected -- doing
// that means failing the registration back to the UE with the right 5GMM cause and unwinding the
// PCF association already created, which is a behaviour change to the registration procedure
// itself rather than a call. So a rejection is logged loudly and the count is left accurate; the
// enforcement step is named as the next increment, not implied to exist.
void handle_uplink_nas_transport_registration_complete(const PeerEndpoints& peers,
                                                       sbi_core::http2::Client& pcf_client,
                                                       sbi_core::OAuth2Client& pcf_oauth,
                                                       UeContextStore& ue_contexts,
                                                       NgapUeRegistry& ue_ngap_registry,
                                                       ngap_core::SctpSocket& assoc,
                                                       UeAuthState& auth_state,
                                                       const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value()) {
        return;
    }
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        spdlog::warn("amf-ngap: received a post-RegistrationAccept UplinkNASTransport with no NAS "
                     "security context, ignoring");
        return;
    }
    const auto outcome = amf::nas::decode_registration_complete(*auth_state.knas_int,
                                                                *auth_state.knas_enc,
                                                                auth_state.security_mode_commands,
                                                                *nas_pdu_bytes_opt);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: UplinkNASTransport's NAS-PDU is not shaped like a "
                     "RegistrationComplete, ignoring");
        return;
    }
    if (!outcome->mac_valid) {
        spdlog::warn("amf-ngap: RegistrationComplete MAC verification FAILED for SUPI {} -- wrong "
                     "keys, a tampered/replayed message, or a NAS COUNT desync",
                     auth_state.supi);
        return;
    }

    spdlog::info("amf-ngap: RegistrationComplete verified OK for SUPI {}", auth_state.supi);
    auth_state.phase = UeAuthState::Phase::AwaitingPduSessionEstablishmentRequest;
    // ADR-0486: SecurityModeComplete=0 and RegistrationComplete=1 are consumed; from here the
    // uplink COUNT is tracked rather than fixed, because an SMS (any number of them) may now
    // precede the PDU Session Establishment Request.
    auth_state.next_uplink_count = outcome->uplink_count + 1; // ADR-0749: 2 unless the UE skipped

    // Register this UE's live association so a later Namf_Communication N1N2MessageTransfer call
    // (arriving on the SBI HTTP/2 server's thread, from SMF once it has a real PDU Session
    // Establishment Accept to deliver) can reach it -- ADR-0038. downlink_count=2:
    // RegistrationAccept just used 1, so the next secured downlink message (the eventual Accept) is
    // genuinely 2.
    ue_ngap_registry.register_ue(
        auth_state.supi,
        NgapUeRegistry::Entry{&assoc,
                              static_cast<std::uint32_t>(auth_state.amf_ue_id),
                              static_cast<std::uint32_t>(auth_state.ran_ue_id),
                              *auth_state.knas_int,
                              *auth_state.knas_enc,
                              /*next_downlink_count=*/auth_state.security_mode_commands + 1,
                              auth_state.tmsi.value_or(0)});

    if (!ue_contexts.get(auth_state.supi).has_value()) { // ADR-0896
        spdlog::info("amf-ngap: the registration of SUPI {} was ended before it was complete",
                     auth_state.supi);
        auth_state.deregistered = true;
        ue_ngap_registry.release_deregistered(auth_state.supi,
                                              static_cast<std::uint32_t>(auth_state.amf_ue_id));
        return;
    }

    establish_am_policy(peers, pcf_client, pcf_oauth, ue_contexts, auth_state);
    establish_ue_policy(peers, pcf_client, pcf_oauth, ue_contexts, auth_state);
    tell_radio_id(ue_ngap_registry, auth_state); // the gNB may have been faster than the UE
}

// PDU Session Establishment (TS 23.502 §4.3.2.2.1), AMF's side of it: decodes+verifies the
// UlNasTransport carrying the UE's PDU Session Establishment Request, then makes the real call
// this project's SMF turn stood its API up for but never had a live trigger for until now:
// Nsmf_PDUSession's CreateSMContext (TS 29.502), multipart/related per SMF's own handler
// (nfs/smf/src/main.cpp requires it, matching TS 29.502's schema).
//
// Deliberately does NOT decode the actual 5GSM PDU Session Establishment Request payload
// container itself (see amf::nas::decode_ul_nas_transport's own comment) -- it forwards the
// captured container bytes to SMF opaquely as n1SmMsg, and SMF is the one that decodes it. This
// function also does NOT send anything back to the UE directly: the real TS 23.502 mechanism for
// that is asynchronous (Namf_Communication N1N2MessageTransfer, called BY SMF once it has built a
// real PDU Session Establishment Accept, handled by the N1N2MessageTransfer route in main.cpp, not
// here) -- see ADR-0038, which closed the "no N1 SM Accept to forward" gap this comment used to
// describe.
// ADR-0486: TS 23.502 §4.13.3.3 steps 2a-2b -- an UL NAS TRANSPORT whose payload container type
// is SMS (TS 24.501 §9.11.3.40) is forwarded to the SMSF as Nsmsf_SMService_UplinkSMS (this
// API's `sendsms`, multipart: SmsRecordData + the SMS payload, content type
// application/vnd.3gpp.sms per TS29540_Nsmsf_SMService.yaml). Returns true iff the message WAS such
// an UL NAS TRANSPORT (its uplink COUNT is then consumed whether or not the relay succeeds); false
// leaves it for the phase's own handler. The SMSF answers the UE (CP-ACK, RP reply) asynchronously
// over N1N2MessageTransfer, which main.cpp's n1-n2-messages route turns into DL NAS TRANSPORT.
//
// Disclosed: only for a UE whose Registration got "SMS over NAS allowed" (otherwise dropped and
// logged -- TS 24.501 gives the UE no SMS to send then); SmsRecordData carries smsRecordId,
// smsPayload and accessType, not the optional gpsi/pei/ueLocation/ueTimeZone (step 2b's IMEISV,
// ULI and time zone are not added yet).
bool try_relay_uplink_sms(const PeerEndpoints& peers,
                          sbi_core::http2::Client& smsf_client,
                          sbi_core::OAuth2Client& smsf_oauth,
                          UeAuthState& auth_state,
                          const InitiatingMessage_t& msg) {
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        return false;
    }
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value()) {
        return false;
    }
    const auto ul = amf::nas::decode_ul_nas_transport(
        *auth_state.knas_int, *auth_state.knas_enc, auth_state.next_uplink_count, *nas);
    if (!ul.has_value() || !ul->mac_valid || ul->payload_container_type != 0x02) {
        return false;
    }
    auth_state.next_uplink_count = ul->uplink_count + 1; // ADR-0749: the estimated COUNT
    note_signalling(auth_state.supi, sbi_gen::UeSignallingType::UL_NAS_TRANSPORT);
    if (!auth_state.sms_allowed || peers.smsf_base.empty()) {
        spdlog::warn("amf-ngap: UL NAS TRANSPORT (SMS) from SUPI {} but SMS over NAS was not "
                     "allowed at registration -- dropped",
                     auth_state.supi);
        return true;
    }
    const auto token = smsf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no SMSF token, uplink SMS from SUPI {} not relayed: {}",
                     auth_state.supi,
                     token.error());
        return true;
    }
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = nlohmann::json{{"smsRecordId", sbi_core::generate_uuid_v4()},
                                    {"smsPayload", {{"contentId", "sms"}}},
                                    {"accessType", amf::sbi_name(auth_state.access)}}
                         .dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.sms";
    bin_part.content_id = "sms";
    bin_part.body.assign(ul->payload_container.begin(), ul->payload_container.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    // ADR-0605: the SUPI is encoded as one path segment (peer_uris.hpp).
    http_req.url = amf::peer_uris::smsf_send_sms(peers.smsf_base, auth_state.supi);
    http_req.headers.emplace("content-type", encoded.content_type_header);
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = encoded.body;
    const auto resp = smsf_client.send(http_req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("amf-ngap: Nsmsf_SMService_UplinkSMS failed for SUPI {} ({})",
                     auth_state.supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return true;
    }
    spdlog::info("amf-ngap: uplink SMS ({} octets) from SUPI {} relayed to the SMSF",
                 ul->payload_container.size(),
                 auth_state.supi);
    return true;
}

// ADR-0976, TS 24.501 5.4.5.2.3 e): the UE policy container of the UE goes to the PCF that
// subscribed to the class UPDP (TS 29.518 N1MessageNotify). True iff the message was one.
bool try_relay_ue_policy(const PeerEndpoints& peers,
                         sbi_core::http2::Client& pcf_client,
                         UeAuthState& auth_state,
                         const InitiatingMessage_t& msg) {
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        return false;
    }
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value()) {
        return false;
    }
    const auto ul = amf::nas::decode_ul_nas_transport(
        *auth_state.knas_int, *auth_state.knas_enc, auth_state.next_uplink_count, *nas);
    if (!ul.has_value() || !ul->mac_valid || ul->payload_container_type != 0x05) {
        return false;
    }
    auth_state.next_uplink_count = ul->uplink_count + 1;
    const auto subscription = peers.n1n2_subscriptions->find([&](const auto& s) {
        return s.ue_context_id == auth_state.supi && s.data.n1MessageClass.has_value() &&
               s.data.n1MessageClass->value == sbi_gen::N1MessageClass::UPDP &&
               s.data.n1NotifyCallbackUri.has_value();
    });
    if (!subscription.has_value()) { // 5.4.5.2.5 d): the procedure is aborted
        spdlog::warn("amf-ngap: no PCF takes the UE policy container of SUPI {}", auth_state.supi);
        return true;
    }
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = nlohmann::json{{"n1NotifySubscriptionId", subscription->first},
                                    {"n1MessageContainer",
                                     {{"n1MessageClass", "UPDP"},
                                      {"n1MessageContent", {{"contentId", "n1UePol"}}}}}}
                         .dump();
    sbi_core::multipart::Part policy;
    policy.content_type = "application/vnd.3gpp.5gnas";
    policy.content_id = "n1UePol";
    policy.body.assign(ul->payload_container.begin(), ul->payload_container.end());
    const auto encoded = sbi_core::multipart::encode({json_part, policy});
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = *subscription->second.data.n1NotifyCallbackUri;
    req.headers.emplace("content-type", encoded.content_type_header);
    req.body = encoded.body;
    const auto resp = pcf_client.send(req);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("amf-ngap: the UE policy container of SUPI {} did not reach the PCF: {}",
                     auth_state.supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
    return true;
}

// ADR-0523: TS 24.501 5.4.5.2.2 / TS 23.502 4.3.4.2 steps 1a, 3a and 8-10a. An UL NAS TRANSPORT
// carrying N1 SM information with no Request type, for a PDU session this UE holds, goes to the SMF
// of that session as Nsmf_PDUSession_UpdateSMContext (n1SmMsg); an N1 SM message in the SMF's
// answer (the PDU SESSION RELEASE COMMAND of step 3a) goes back to the UE as DL NAS TRANSPORT.
// Returns true iff the message was such an UL NAS TRANSPORT (its uplink COUNT is then consumed).
// Disclosed: no User Location Information in the update (step 1a/10a list it); the AMF does not
// interpret the 5GSM content.
bool try_relay_uplink_sm(const PeerEndpoints& peers,
                         sbi_core::http2::Client& smf_client,
                         sbi_core::OAuth2Client& smf_oauth,
                         UeAuthState& auth_state,
                         UeContextStore& ue_contexts,
                         NgapUeRegistry& ue_ngap_registry,
                         const InitiatingMessage_t& msg) {
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        return false;
    }
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value()) {
        return false;
    }
    const auto ul = amf::nas::decode_ul_nas_transport(
        *auth_state.knas_int, *auth_state.knas_enc, auth_state.next_uplink_count, *nas);
    if (!ul.has_value() || !ul->mac_valid || ul->payload_container_type != 0x01 ||
        ul->request_type.has_value()) {
        return false;
    }
    auth_state.queue->starting.wait(ul->pdu_session_id);
    const auto ctx = ue_contexts.get(auth_state.supi);
    const auto psi = std::to_string(ul->pdu_session_id);
    if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
        !ctx->at("smContextRefs").contains(psi)) {
        return false;
    }
    auth_state.next_uplink_count = ul->uplink_count + 1; // ADR-0749: the estimated COUNT
    note_signalling(auth_state.supi, sbi_gen::UeSignallingType::UL_NAS_TRANSPORT);
    const auto sm_context_ref = ctx->at("smContextRefs").at(psi).get<std::string>();

    const auto token = smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no SMF token, N1 SM message for SUPI {} pduSessionId {} not "
                     "relayed: {}",
                     auth_state.supi,
                     psi,
                     token.error());
        return true;
    }
    sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
    sbi_gen::RefToBinaryData n1_ref{};
    n1_ref.contentId = "n1SmMsg";
    update.n1SmMsg = n1_ref;
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = nlohmann::json(update).dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.5gnas";
    bin_part.content_id = "n1SmMsg";
    bin_part.body.assign(ul->payload_container.begin(), ul->payload_container.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = sm_context_uri(peers, sm_context_ref) + "/modify";
    http_req.headers.emplace("content-type", encoded.content_type_header);
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = encoded.body;
    const auto resp = smf_client.send(http_req);
    if (!resp.has_value() || (resp->status != 200 && resp->status != 204)) {
        spdlog::warn("amf-ngap: UpdateSMContext (n1SmMsg) failed for SUPI {} pduSessionId {} ({})",
                     auth_state.supi,
                     psi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return true;
    }
    if (resp->status == 200) {
        const auto ct = resp->headers.find("content-type");
        if (ct != resp->headers.end() && sbi_core::multipart::is_multipart_related(ct->second)) {
            if (const auto parts = sbi_core::multipart::parse(ct->second, resp->body);
                parts.has_value() && !parts->empty()) {
                std::string n1_id;
                std::string release_id; // ADR-0872: PDU_RES_REL_CMD, 4.3.4.2 step 3a
                try {
                    const auto root = nlohmann::json::parse((*parts)[0].body);
                    if (root.contains("n1SmMsg")) {
                        n1_id = root.at("n1SmMsg").value("contentId", std::string{});
                    }
                    if (root.contains("n2SmInfo") && root.value("n2SmInfoType", std::string{}) ==
                                                         sbi_gen::N2SmInfoType::PDU_RES_REL_CMD) {
                        release_id = root.at("n2SmInfo").value("contentId", std::string{});
                    }
                } catch (const nlohmann::json::exception&) {
                }
                std::vector<std::uint8_t> n1;
                std::vector<std::uint8_t> release;
                for (const auto& part : *parts) {
                    if (!part.content_id.has_value() || part.content_id->empty()) {
                        continue;
                    }
                    if (*part.content_id == n1_id) {
                        n1.assign(part.body.begin(), part.body.end());
                    } else if (*part.content_id == release_id) {
                        release.assign(part.body.begin(), part.body.end());
                    }
                }
                const bool sent = !release.empty()
                                      ? ue_ngap_registry.send_pdu_session_resource_release_command(
                                            auth_state.supi, ul->pdu_session_id, n1, release)
                                  : !n1.empty() ? ue_ngap_registry.send_dl_nas_transport(
                                                      auth_state.supi, ul->pdu_session_id, n1)
                                                : true;
                if (!sent) {
                    spdlog::warn("amf-ngap: no live association for SUPI {} -- the SMF's N1 SM "
                                 "answer could not be delivered",
                                 auth_state.supi);
                }
            }
        }
    }
    spdlog::info("amf-ngap: N1 SM message for SUPI {} pduSessionId {} relayed to the SMF "
                 "(smContextRef {})",
                 auth_state.supi,
                 psi,
                 sm_context_ref);
    return true;
}

// ADR-0749: TS 24.501 V19.8.0 5.4.5.2.3 a) 1) iii) -- an UL NAS TRANSPORT carrying N1 SM
// information with Request type "initial request" (9.11.3.47, value 1) for a PDU session ID the
// AMF holds no routing context for starts a further PDU session: the AMF selects an SMF and
// forwards it (TS 23.502 V19.9.0 4.3.2.2.1, a UE-requested PDU Session Establishment in
// RM-REGISTERED, the same procedure as the first session). Until ADR-0749 only the first session
// after registration was handled, so a UE with a data and an IMS session never got the second.
// Not handled, disclosed: the other request types (existing PDU session, emergency, MA PDU).
// ADR-0872: for a PDU session ID the AMF still holds, the old session is first released here, at
// the SMF and at the gNB (5.4.5.2.5 item 12).
bool is_additional_pdu_session_request(const PeerEndpoints& peers,
                                       sbi_core::http2::Client& smf_client,
                                       sbi_core::OAuth2Client& smf_oauth,
                                       const UeAuthState& auth_state,
                                       UeContextStore& ue_contexts,
                                       NgapUeRegistry& ue_ngap_registry,
                                       const InitiatingMessage_t& msg) {
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        return false;
    }
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value()) {
        return false;
    }
    constexpr std::uint8_t kRequestTypeInitialRequest = 0x01;
    const auto ul = amf::nas::decode_ul_nas_transport(
        *auth_state.knas_int, *auth_state.knas_enc, auth_state.next_uplink_count, *nas);
    if (!ul.has_value() || !ul->mac_valid || ul->payload_container_type != 0x01 ||
        ul->request_type != kRequestTypeInitialRequest) {
        return false;
    }
    auth_state.queue->starting.wait(ul->pdu_session_id);
    const auto ctx = ue_contexts.get(auth_state.supi);
    const auto psi = std::to_string(ul->pdu_session_id);
    if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
        !ctx->at("smContextRefs").contains(psi)) {
        return true;
    }
    const auto old_ref = ctx->at("smContextRefs").at(psi).get<std::string>();
    spdlog::warn("amf-ngap: SUPI {} asks for PDU session {} which it still has ({}), releasing the "
                 "old one",
                 auth_state.supi,
                 psi,
                 old_ref);
    note_releases(peers, {old_ref});
    ue_contexts.change(auth_state.supi,
                       [&psi](nlohmann::json& c) { c["smContextRefs"].erase(psi); });
    release_sm_context(peers, smf_client, smf_oauth, old_ref);
    ue_ngap_registry.send_pdu_session_resource_release_command(
        auth_state.supi, ul->pdu_session_id, {}, normal_release_transfer());
    return true;
}

// Runs work of this association beside the queues of its UEs.
using Beside = std::function<void(std::function<void()>)>;

void send_back_unserved(NgapUeRegistry& ue_ngap_registry,
                        const std::string& supi,
                        std::uint8_t pdu_session_id,
                        const std::vector<std::uint8_t>& payload,
                        amf::SmfSelector::Refusal why) {
    const auto cause = static_cast<std::uint8_t>(why);
    spdlog::warn("amf-ngap: PDU session {} of SUPI {} reached no SMF, 5GMM cause #{}",
                 pdu_session_id,
                 supi,
                 cause);
    if (!ue_ngap_registry.send_dl_nas_transport(supi, pdu_session_id, payload, cause)) {
        spdlog::warn("amf-ngap: no live association for SUPI {}", supi);
    }
}

void handle_uplink_nas_transport_pdu_session_establishment(const PeerEndpoints& peers,
                                                           sbi_core::http2::Client& smf_client,
                                                           sbi_core::OAuth2Client& smf_oauth,
                                                           const std::string& amf_instance_id,
                                                           UeAuthState& auth_state,
                                                           UeContextStore& ue_contexts,
                                                           NgapUeRegistry& ue_ngap_registry,
                                                           const Beside& beside,
                                                           const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value()) {
        return;
    }

    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        spdlog::warn("amf-ngap: received a post-registration UplinkNASTransport with no NAS "
                     "security context (out-of-order message or lost association state), ignoring");
        return;
    }

    // UPDATE (gap-closure task #100/ADR-0075): uplink_count=2, not 1 -- SecurityModeComplete was
    // uplink_count=0, and RegistrationComplete (now genuinely sent by a real UE, see
    // UeAuthState::Phase's own updated comment) consumed uplink_count=1, so this UlNasTransport is
    // genuinely the THIRD secured uplink message now, not the second. ADR-0486: 2 is where
    // next_uplink_count starts in this phase; each SMS relayed before this request advances it.
    const std::uint32_t uplink_count = auth_state.next_uplink_count;
    auto outcome = amf::nas::decode_ul_nas_transport(
        *auth_state.knas_int, *auth_state.knas_enc, uplink_count, *nas_pdu_bytes_opt);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: UplinkNASTransport's NAS-PDU is not shaped like a UlNasTransport "
                     "carrying N1 SM information, ignoring");
        return;
    }
    if (!outcome->mac_valid) {
        spdlog::warn("amf-ngap: UlNasTransport MAC verification FAILED for SUPI {} -- wrong keys, "
                     "a tampered/replayed message, or a NAS COUNT desync",
                     auth_state.supi);
        return;
    }
    if (outcome->payload_container_type != 0x01) {
        spdlog::warn("amf-ngap: UlNasTransport for SUPI {} is not N1 SM information, ignoring",
                     auth_state.supi);
        return;
    }
    auth_state.phase = UeAuthState::Phase::Done;
    // ADR-0393: this UlNasTransport just consumed its uplink COUNT, so this association's next
    // secured uplink message (a Deregistration or, ADR-0486, an SMS) verifies against the next one.
    auth_state.next_uplink_count = outcome->uplink_count + 1; // ADR-0749: the estimated COUNT
    note_signalling(auth_state.supi, sbi_gen::UeSignallingType::UL_NAS_TRANSPORT);

    if (!outcome->dnn.has_value()) {
        // TS 23.501 5.6.1: the default DNN of the subscription, which this AMF does not read, or a
        // locally configured one.
        if (peers.default_dnn.empty()) {
            spdlog::error("amf-ngap: SUPI {} asks for a PDU session without a DNN and default_dnn "
                          "is not set, ignoring",
                          auth_state.supi);
            return;
        }
        outcome->dnn = peers.default_dnn;
    }

    spdlog::info("amf-ngap: PDU Session Establishment Request verified OK for SUPI {}, "
                 "pduSessionId={}, dnn={} -- requesting SM context from SMF",
                 auth_state.supi,
                 outcome->pdu_session_id,
                 *outcome->dnn);

    // TS 24.501 5.4.5.2.4 and 5.4.5.3.1 case e: a request that reaches no SMF goes back to the UE
    // with the reason, so that the UE does not wait for an answer that never comes (ADR-0870).
    const auto send_back = [&](amf::SmfSelector::Refusal why) {
        note_signalling(
            auth_state.supi, sbi_gen::UeSignallingType::UL_NAS_TRANSPORT, /*rejected=*/true);
        send_back_unserved(ue_ngap_registry,
                           auth_state.supi,
                           outcome->pdu_session_id,
                           outcome->payload_container,
                           why);
    };

    // TS 24.501 5.4.5.2.4: a session without an S-NSSAI gets one of the allowed ones.
    std::optional<SNssaiBytes> asked;
    if (outcome->snssai_sst.has_value()) {
        asked = SNssaiBytes{.sst = *outcome->snssai_sst, .sd = outcome->snssai_sd};
    }
    const auto slice = session_slice(asked, auth_state.allowed_nssai);
    if (!slice.has_value()) {
        spdlog::warn("amf-ngap: SUPI {} asks for a session on a slice it may not use, allowed: {}",
                     auth_state.supi,
                     to_string(auth_state.allowed_nssai));
        send_back(amf::SmfSelector::Refusal::PayloadNotForwarded);
        return;
    }
    if (peers.uav_authentication != nullptr &&
        is_aerial_service(peers.uuaa, *outcome->dnn, *slice) &&
        !may_use_aerial_services(ue_contexts.get(auth_state.supi), auth_state.access)) {
        spdlog::warn("amf-ngap: SUPI {} asks for the UAS services of {} without the authorization "
                     "of a USS",
                     auth_state.supi,
                     *outcome->dnn);
        send_back(amf::SmfSelector::Refusal::UasServicesNotAllowed);
        return;
    }

    auto token = smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: could not obtain SMF bearer token: {}", token.error());
        send_back(amf::SmfSelector::Refusal::PayloadNotForwarded);
        return;
    }

    nlohmann::json tai; // of the cell the UE sent this message from
    sbi_gen::SmContextCreateData_Nsmf_PDUSession create_data{};
    create_data.servingNfId = amf_instance_id;
    create_data.servingNetwork.mcc = kMcc;
    create_data.servingNetwork.mnc = kMnc;
    create_data.anType.value = amf::sbi_name(auth_state.access);
    if (!auth_state.rat_type.empty()) {
        create_data.ratType = auth_state.rat_type;
    }
    // ADR-0851: the cell the UE sent this message from says which radio it is on.
    if (msg.value.present == InitiatingMessage__value_PR_UplinkNASTransport) {
        if (const auto at =
                user_location_from_ies(msg.value.choice.UplinkNASTransport.protocolIEs)) {
            if (at->nr.has_value()) {
                create_data.ratType = auth_state.nr_rat;
                create_data.ueLocation = to_sbi_user_location(*at);
                tai = tai_json(at->nr->tai);
            } else if (at->eutra.has_value()) {
                create_data.ratType = "EUTRA";
                tai = tai_json(at->eutra->tai);
            }
        } else if (auto n3ga = amf::n3ga_location_from_ies(
                       msg.value.choice.UplinkNASTransport.protocolIEs, auth_state.n3iwf_id)) {
            create_data.ueLocation = std::move(*n3ga); // ADR-0884
        }
    }
    // Mandatory per TS 29.502's schema even though nothing here implements a receiver yet -- same
    // disclosed-deferred-callback shape as peers.self_base's other use (PCF's notificationUri).
    // ADR-0523: one URI per PDU session -- TS 29.502's SmContextStatusNotification names no SM
    // context, so the URI is what tells the AMF which session the SMF released (step 11).
    // ADR-0605: the SUPI is encoded as one path segment, so the SMF's notification reaches this
    // UE's own session on the callback route however the SUPI is spelled.
    create_data.smContextStatusUri = amf::peer_uris::sm_context_status_callback(
        peers.self_base, auth_state.supi, outcome->pdu_session_id);
    create_data.supi = auth_state.supi;
    create_data.pei = auth_state.pei;
    // TS 23.502 4.3.2.2.1 step 3: the GPSI if it is known. By it the USS knows a UE (TS 23.256
    // 5.2.3.2), and the CHF what other servers tell it about the UE (ADR-1004).
    if (peers.slice_subscriptions != nullptr) {
        if (const auto known = peers.slice_subscriptions->known_gpsi(auth_state.supi);
            known.has_value()) {
            create_data.gpsi = *known;
        }
    }
    create_data.pduSessionId = outcome->pdu_session_id;
    create_data.dnn = *outcome->dnn;
    const auto snssai = to_json(*slice);
    if (const auto context = ue_contexts.get(auth_state.supi)) { // N43 (ADR-0917)
        if (const auto pcf = amf::pcf_to_tell_of(*context, *outcome->dnn, snssai); !pcf.is_null()) {
            create_data.pcfUeCallbackInfo = pcf.get<sbi_gen::PcfUeCallbackInfo>();
        }
    }
    create_data.sNssai = snssai.get<sbi_gen::Snssai>();
    // Real N1 SM content (ADR-0038), not the opaque-and-dropped gap ADR-0036 disclosed: the
    // payload container bytes decode_ul_nas_transport captured verbatim, forwarded to SMF as the
    // real TS 29.502 mechanism intends -- AMF stays opaque to the content (contentId is an
    // arbitrary label, not itself meaningful), only SMF decodes it.
    sbi_gen::RefToBinaryData n1_sm_msg_ref{};
    n1_sm_msg_ref.contentId = "n1SmMsg";
    create_data.n1SmMsg = n1_sm_msg_ref;

    // ADR-0877: the SMF asks the PCF, the CHF and the UPF, which can take long. The UE's other
    // messages do not wait for it, and what needs this session does.
    const long started = outcome->pdu_session_id;
    auto queue = auth_state.queue;
    queue->starting.begin(started);
    beside([&peers,
            &smf_client,
            &smf_oauth,
            &ue_contexts,
            &ue_ngap_registry,
            queue,
            started,
            registration = ue_ngap_registry.new_registrations(auth_state.supi),
            supi = auth_state.supi,
            pdu_session_id = outcome->pdu_session_id,
            dnn = *outcome->dnn,
            payload = outcome->payload_container,
            token = std::move(token),
            create_data = std::move(create_data),
            snssai,
            tai]() mutable {
        struct Ended {
            UeQueue& queue;
            long id;
            ~Ended() { queue.starting.end(id); }
        } ended{*queue, started};
        const auto send_back_to = [&](amf::SmfSelector::Refusal why) {
            send_back_unserved(ue_ngap_registry, supi, pdu_session_id, payload, why);
        };
        std::vector<std::string> smfs{peers.smf_base};
        if (peers.smf_selector != nullptr) {
            auto selected = peers.smf_selector->select(snssai, dnn, tai);
            if (!selected.has_value()) {
                send_back_to(selected.error());
                return;
            }
            smfs = std::move(selected->smfs);
            // ADR-0922, TS 23.502 4.23.5.1: `smfs` are I-SMFs, and this is where the DNN is.
            const auto api = [](const std::string& root) { return root + "/nsmf-pdusession/v1"; };
            const auto& anchors = selected->anchors;
            if (!anchors.empty()) {
                create_data.smfUri = api(anchors.front());
                if (anchors.size() > 1) {
                    std::vector<std::string> more;
                    std::transform(
                        anchors.begin() + 1, anchors.end(), std::back_inserter(more), api);
                    create_data.additionalSmfUri = std::move(more);
                }
                if (peers.slice_subscriptions != nullptr &&
                    peers.slice_subscriptions->local_offloading_allowed(supi, snssai, dnn)) {
                    create_data.localOffloadingMgtAllowedInd = true; // ADR-0924
                }
                spdlog::info("amf-ngap: PDU session {} of SUPI {} on DNN {} gets an I-SMF, its SMF "
                             "does not serve the tracking area",
                             pdu_session_id,
                             supi,
                             dnn);
            }
        }
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body = nlohmann::json(create_data).dump();
        sbi_core::multipart::Part n1_sm_part;
        n1_sm_part.content_type = "application/vnd.3gpp.5gnas";
        n1_sm_part.content_id = "n1SmMsg";
        n1_sm_part.body.assign(payload.begin(), payload.end());
        const auto encoded = sbi_core::multipart::encode({json_part, n1_sm_part});

        sbi_core::http2::ClientRequest http_req;
        http_req.method = "POST";
        http_req.headers.emplace("content-type", encoded.content_type_header);
        http_req.headers.emplace("authorization", "Bearer " + *token);
        http_req.body = encoded.body;

        // One SMF after the other until one answers.
        std::string smf;
        tl::expected<sbi_core::http2::ClientResponse, std::string> resp =
            tl::make_unexpected(std::string{});
        for (const auto& candidate : smfs) {
            smf = candidate;
            http_req.url = smf + amf::ngap::kSmContextsPath;
            resp = smf_client.send(http_req);
            if (resp.has_value()) {
                break;
            }
            spdlog::error("amf-ngap: SMF CreateSMContext call to {} failed: {}", smf, resp.error());
            if (peers.smf_selector != nullptr) {
                peers.smf_selector->forget();
            }
        }
        if (!resp.has_value()) {
            send_back_to(amf::SmfSelector::Refusal::PayloadNotForwarded);
            return;
        }
        if (resp->status != 201) {
            spdlog::error("amf-ngap: SMF CreateSMContext returned unexpected status {} for SUPI {}",
                          resp->status,
                          supi);

            // ADR-0279: relay SMF's own NAS reject to the UE.
            //
            // Until now AMF discarded SMF's error body entirely, so a UE whose session SMF refused
            // waited for a message that never came. TS 29.502's SmContextCreateError carries the
            // reason the UE is owed in `n1SmMsg` -- AMF is the only party that can deliver it,
            // since SMF has no session to run an N1N2MessageTransfer against. AMF does not decode
            // the container (same opaque-payload discipline as the Accept path); it carries the
            // bytes.
            const auto error_ct = resp->headers.find("content-type");
            if (error_ct == resp->headers.end() ||
                !sbi_core::multipart::is_multipart_related(error_ct->second)) {
                return;
            }
            auto error_parts = sbi_core::multipart::parse(error_ct->second, resp->body);
            if (!error_parts.has_value() || error_parts->size() < 2) {
                return;
            }
            std::string wanted = "n1SmMsg";
            try {
                const auto root = nlohmann::json::parse((*error_parts)[0].body);
                if (root.contains("n1SmMsg") && root.at("n1SmMsg").contains("contentId")) {
                    wanted = root.at("n1SmMsg").at("contentId").get<std::string>();
                }
            } catch (const nlohmann::json::exception&) {
                // Fall through to the default contentId, same as the success path's own handling.
            }
            for (const auto& part : *error_parts) {
                if (!part.content_id.has_value() || *part.content_id != wanted) {
                    continue;
                }
                const std::vector<std::uint8_t> n1_sm(part.body.begin(), part.body.end());
                // Through the registry, exactly as the ACCEPT is delivered (SMF's
                // N1N2MessageTransfer lands on AMF's SBI server, which calls this same method).
                // This handler holds no association of its own by design, and the registry owns the
                // UE's downlink NAS COUNT
                // -- so a reject and an accept consume the same one count, which is correct: a UE
                // receives exactly one of them, never both.
                if (!ue_ngap_registry.send_dl_nas_transport(
                        supi, static_cast<std::uint8_t>(pdu_session_id), n1_sm)) {
                    spdlog::warn("amf-ngap: no live association for SUPI {} -- SMF's PDU session "
                                 "reject could not be delivered",
                                 supi);
                    break;
                }
                spdlog::warn(
                    "amf-ngap: relayed SMF's PDU session reject to SUPI {} (pduSessionId {})",
                    supi,
                    pdu_session_id);
                break;
            }
            return;
        }

        // ADR-0249: capture the real SM context reference SMF just created. Until now AMF read the
        // 201 and threw the `Location` header away, which is the REAL reason "AMF doesn't call SMF
        // during handover" was an open gap -- it was not that the call was skipped, it is that AMF
        // structurally held no handle to make any subsequent Nsmf_PDUSession_UpdateSMContext call
        // with. TS 29.502 returns the created resource's URI in `Location`; the ref is its last
        // path segment. Stored per PDU session id under the UE's own SUPI-keyed context, alongside
        // the association data ue_contexts already holds.
        std::string sm_context_ref;
        for (const auto& [name, value] : resp->headers) {
            std::string lower_name;
            lower_name.reserve(name.size());
            for (const char c : name) {
                lower_name.push_back(
                    static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }
            if (lower_name == "location") {
                const auto slash = value.find_last_of('/');
                sm_context_ref = slash == std::string::npos ? value : value.substr(slash + 1);
                break;
            }
        }
        if (sm_context_ref.empty()) {
            // Real, disclosed: SMF's own 201 is required by TS 29.502 to carry Location. If it did
            // not, say so rather than silently continuing with no ref -- a later handover would
            // then fail with a confusing lookup miss instead of pointing at this.
            spdlog::warn("amf-ngap: SMF CreateSMContext 201 carried no Location header -- no SM "
                         "context ref stored for SUPI {}, pduSessionId={}; any later "
                         "UpdateSMContext (e.g. N2 handover) for this session cannot be made",
                         supi,
                         pdu_session_id);
        } else {
            const auto sm_context_uri =
                peers.smf_selector == nullptr
                    ? sm_context_ref
                    : smf + amf::ngap::kSmContextsPath + "/" + sm_context_ref;
            // ADR-0884: the UE registered anew while this session was starting. That registration
            // ended the sessions it found here; this one comes too late for it.
            bool late = false;
            ue_contexts.change(
                supi,
                [&](nlohmann::json& ctx) {
                    late = ue_ngap_registry.new_registrations(supi) != registration;
                    if (late) {
                        return;
                    }
                    const auto psi = std::to_string(pdu_session_id);
                    ctx["smContextRefs"][psi] = sm_context_uri;
                    // ADR-0755: the session's S-NSSAI, for the INITIAL CONTEXT SETUP REQUEST that
                    // re-activates its user plane (session_s_nssai).
                    ctx["smContextSnssais"][psi] = snssai;
                    ctx["smContextDnns"][psi] = dnn;      // ADR-0903
                    if (create_data.smfUri.has_value()) { // N38: may have to change
                        ctx["smContextISmfs"][psi] = true;
                    } else if (ctx.contains("smContextISmfs")) {
                        ctx["smContextISmfs"].erase(psi);
                    }
                },
                /*create=*/true);
            if (late) {
                spdlog::info("amf-ngap: SUPI {} registered anew while PDU session {} was starting, "
                             "releasing it",
                             supi,
                             pdu_session_id);
                release_sm_context(peers, smf_client, smf_oauth, sm_context_uri);
                return;
            }
        }

        spdlog::info(
            "amf-ngap: SM context established with SMF for SUPI {}, pduSessionId={} "
            "(smContextRef={}) -- SMF will deliver the PDU Session Establishment Accept via "
            "a separate N1N2MessageTransfer call (ADR-0038)",
            supi,
            pdu_session_id,
            sm_context_ref.empty() ? "<none>" : sm_context_ref);
    });
}

// What follows a DEREGISTRATION REQUEST that verified; `container`: the IEs of its NGAP message.
void finish_deregistration(const PeerEndpoints& peers,
                           const PeerClients& clients,
                           ngap_core::SctpSocket& assoc,
                           UeContextStore& ue_contexts,
                           NgapUeRegistry& ue_ngap_registry,
                           UeAuthState& auth_state,
                           bool switch_off,
                           const ConcreteProtocolIE_Container* container) {
    // TS 24.501 §5.5.2.2.2: the network shall not send DEREGISTRATION ACCEPT when switchOff was
    // set. TS 33.128 6.2.2.2.3's own two UE-initiated LI trigger bullets make the identical split
    // (sends ACCEPT / receives REQUEST-with-switch-off).
    if (!switch_off) {
        if (!ue_ngap_registry.send_deregistration_accept(auth_state.supi)) {
            spdlog::warn("amf-ngap: no live registry entry for SUPI {} -- DeregistrationAccept "
                         "could not be delivered (association state desync)",
                         auth_state.supi);
        } else {
            spdlog::info("amf-ngap: sent DownlinkNASTransport with DeregistrationAccept for SUPI "
                         "{}",
                         auth_state.supi);
        }
    } else {
        spdlog::info("amf-ngap: switchOff deregistration for SUPI {} -- no DEREGISTRATION ACCEPT "
                     "sent, per TS 24.501 §5.5.2.2.2",
                     auth_state.supi);
    }

    // Nsmf_PDUSession_ReleaseSMContext for every PDU session, Npcf_AMPolicyControl_Delete.
    auth_state.queue->starting.wait_all();
    auto ue_context = ue_contexts.get(auth_state.supi).value_or(nlohmann::json::object());
    end_sessions_and_policy(peers, clients, auth_state.supi, ue_context, /*sessions=*/true);

    // Real, AMF-INITIATED NGAP UEContextReleaseCommand -- the direction
    // handle_ue_context_release_request's own header comment used to say this lab had no trigger
    // for. The gNB's own UEContextReleaseComplete confirms it, reaching
    // handle_ue_context_release_complete through the SAME dispatch path the RAN-initiated round
    // trip already uses.
    send_ue_context_release_command(
        assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, CauseNas_deregister);

    // ADR-0461: no longer 5GMM-REGISTERED -- a warrant activated from here on must not start with
    // this UE (6.2.2.2.5).
    if (g_li_poi != nullptr) {
        g_li_poi->note_deregistered(auth_state.supi);
    }

    // ADR-0651: Namf_EventExposure REGISTRATION_STATE_REPORT (DEREGISTERED).
    notify_ue_event(UeEvent::Kind::Deregistered, auth_state.supi, std::nullopt, auth_state.access);
    charge_registration(peers, "DEREGISTRATION", auth_state, container);
    // ADR-0656: a deregistered UE is not paged.
    if (g_paging != nullptr) {
        g_paging->note_deregistered(auth_state.supi);
    }

    // LI IRI-POI hooks. No-op unless LI is enabled and this SUPI is a provisioned target.
    if (g_li_poi != nullptr && g_li_poi->is_target(auth_state.supi)) {
        const auto location = user_location_from_ies(container);
        if (!location) {
            spdlog::warn("amf-li-poi: UserLocationInformation is absent or an "
                         "unmodelled branch -- AMFDeregistration/AMFIdentifierDeassociation "
                         "location (C) not populated");
        }
        g_li_poi->report_deregistration(
            auth_state.supi, switch_off, auth_state.guti, location, auth_state.access);
        if (auth_state.guti.has_value()) {
            g_li_poi->report_identifier_deassociation(auth_state.supi, *auth_state.guti, location);
        } else {
            spdlog::warn("amf-li-poi: no gUTI persisted on this association (a ServiceRequest "
                         "reconnect's own disclosed gap, see UeAuthState::guti) -- "
                         "AMFIdentifierDeassociation (gUTI M) not emitted");
        }
    }

    end_admission_and_sms(peers,
                          clients,
                          auth_state.supi,
                          auth_state.access,
                          ue_context.value("registration", nlohmann::json::object()));
    if (peers.udm_registration != nullptr) { // ADR-0896, TS 29.503 5.3.2.4.2 and 5.3.2.4.3
        peers.udm_registration->purge(auth_state.supi, auth_state.access);
    }

    ue_contexts.remove(auth_state.supi);
    auth_state.deregistered = true;

    spdlog::info("amf-ngap: Deregistration procedure complete for SUPI {}", auth_state.supi);
}

// ADR-0393: TS 23.502 §4.2.2.3.2 UE-initiated Deregistration -- the last procedure of the staged
// NGAP/NAS plan, and the prerequisite ADR-0440 named for the LI programme's remaining
// Deregistration/IdentifierDeassociation events. Reached only from Phase::Done (this file's
// dispatch switch below), so the message is decoded against auth_state.next_uplink_count, which
// the two paths that can reach Done each set for real (see that field's own comment) rather than a
// hardcoded literal that would silently fail the MAC on whichever path did not set it.
//
// Procedure implemented, in order (TS 23.502 §4.2.2.3.2 as far as this AMF's own scope reaches):
//   1. Decode + MAC-verify the DEREGISTRATION REQUEST.
//   2. Unless switchOff is set, send DEREGISTRATION ACCEPT (TS 24.501 §5.5.2.2.2 forbids it for
//      switchOff -- clause 6.2.2.2.3's own two distinct LI trigger bullets make the same split).
//   3. Release every PDU session this UE has a real smContextRef for
//      (Nsmf_PDUSession_ReleaseSMContext), best-effort -- matches SMF's OWN release handler's
//      stated discipline (local release must not get stuck on a peer being unreachable): a UE
//      that is deregistering must not be left hung waiting on this AMF's own call to a peer NF.
//   4. Terminate the PCF AM Policy Association this UE's registration created
//      (Npcf_AMPolicyControl DeleteIndividualAMPolicyAssociation), same best-effort discipline.
//      Disclosed gap if pol_asso_id was never captured -- see its own capture site's comment.
//   5. Send a real, AMF-INITIATED NGAP UEContextReleaseCommand (Cause=nas/deregister) -- the
//      direction handle_ue_context_release_request's own header comment used to say this lab had
//      no trigger for.
//   6. LI IRI-POI hooks: AMFDeregistration (TS 33.128 6.2.2.2.3) and AMFIdentifierDeassociation
//      (6.2.2.2.7 -- ADR-0440 named this exact procedure as its only conformant trigger).
//   7. Drop this UE's ue_contexts entry and mark auth_state.deregistered so
//      handle_ue_context_release_complete, once the gNB confirms the release this function just
//      triggered, also removes the persisted UeSecurityContextStore/AmfUeIdIndexStore entries --
//      the real "identifier deassociation": a later ServiceRequest with this UE's old 5G-TMSI
//      must no longer be accepted.
//
// ADR-0896: the places in the slices, the SMS and the registration at the UDM end too; the
// network-initiated procedure is NetworkDeregistration below.
//
// Before its first PDU session and without a connection a UE can deregister too (ADR-0960).
void handle_uplink_nas_transport_deregistration(const PeerEndpoints& peers,
                                                const PeerClients& clients,
                                                ngap_core::SctpSocket& assoc,
                                                UeContextStore& ue_contexts,
                                                NgapUeRegistry& ue_ngap_registry,
                                                UeAuthState& auth_state,
                                                const InitiatingMessage_t& msg) {
    const auto nas_pdu_bytes_opt = extract_uplink_nas_pdu(msg);
    if (!nas_pdu_bytes_opt.has_value()) {
        return;
    }
    if (!auth_state.knas_int.has_value() || !auth_state.knas_enc.has_value()) {
        spdlog::warn("amf-ngap: received a post-registration UplinkNASTransport with no NAS "
                     "security context (out-of-order message or lost association state), ignoring");
        return;
    }

    const auto outcome = amf::nas::decode_deregistration_request(*auth_state.knas_int,
                                                                 *auth_state.knas_enc,
                                                                 auth_state.next_uplink_count,
                                                                 *nas_pdu_bytes_opt);
    if (!outcome.has_value()) {
        spdlog::warn("amf-ngap: received an UplinkNASTransport in Phase::Done that is not a "
                     "decodable DeregistrationRequest -- the only procedure this AMF implements "
                     "from this phase (out of scope: no second PDU session or other "
                     "post-establishment NAS procedure), ignoring");
        return;
    }
    if (!outcome->mac_valid) {
        // ADR-0749: this is the registered state's last resort, so the message may also be a valid
        // one this AMF does not handle here, not only a MAC failure.
        spdlog::warn("amf-ngap: uplink NAS message for SUPI {} in the registered state was not "
                     "handled: not an SMS, a 5GSM message for a held PDU session, a new PDU "
                     "session request or a DeregistrationRequest whose MAC verifies",
                     auth_state.supi);
        return;
    }
    auth_state.next_uplink_count = outcome->uplink_count + 1; // ADR-0749: the estimated COUNT

    spdlog::info("amf-ngap: DeregistrationRequest verified OK for SUPI {} (switchOff={})",
                 auth_state.supi,
                 outcome->switch_off);

    finish_deregistration(peers,
                          clients,
                          assoc,
                          ue_contexts,
                          ue_ngap_registry,
                          auth_state,
                          outcome->switch_off,
                          msg.value.choice.UplinkNASTransport.protocolIEs);
}

// ADR-0960: a phone without a connection that signs off: the DEREGISTRATION REQUEST is the first
// message of its new connection (TS 24.501 V19.8.0 5.5.2.2.1).
void handle_initial_deregistration(const PeerEndpoints& peers,
                                   const PeerClients& clients,
                                   ngap_core::SctpSocket& assoc,
                                   UeContextStore& ue_contexts,
                                   UeSecurityContextStore& ue_security_contexts,
                                   NgapUeRegistry& ue_ngap_registry,
                                   UeAuthState& auth_state,
                                   const amf::nas::InitialDeregistration& request,
                                   unsigned long ran_ue_id,
                                   const std::vector<std::uint8_t>& nas,
                                   const ConcreteProtocolIE_Container* container) {
    auth_state.amf_ue_id = g_next_amf_ue_ngap_id.fetch_add(1);
    auth_state.ran_ue_id = ran_ue_id;
    // TS 24.501 4.4.4.3: the AMF may ignore one that fails the integrity check. The registration
    // stays; only the connection ends.
    const auto ignore = [&](const char* why) {
        spdlog::warn("amf-ngap: DEREGISTRATION REQUEST of 5G-TMSI {:08x} as a first message "
                     "ignored: {}",
                     request.tmsi,
                     why);
        send_ue_context_release_command(
            assoc, auth_state.amf_ue_id, auth_state.ran_ue_id, CauseNas_normal_release);
    };
    const auto ctx = ue_security_contexts.get(request.tmsi);
    if (!ctx.has_value()) {
        ignore("no security context for it");
        return;
    }
    if (ctx->access != auth_state.access) {
        ignore("the UE is registered over the other access");
        return;
    }
    const auto knas_int = amf::nas_int_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto knas_enc = amf::nas_enc_key(ctx->kamf, ctx->nas_algorithms, ctx->access);
    const auto outcome = amf::nas::decode_deregistration_request(
        knas_int, knas_enc, ue_security_contexts.next_uplink_count(request.tmsi), nas);
    if (!outcome.has_value() || !outcome->mac_valid) {
        ignore("the integrity check failed");
        return;
    }
    spdlog::info("amf-ngap: SUPI {} signs off without a connection (switchOff={})",
                 ctx->supi,
                 outcome->switch_off);

    auth_state.supi = ctx->supi;
    auth_state.allowed_nssai = allowed_nssai_of(*ctx, *peers.supported_slices->now());
    auth_state.sms_allowed = ctx->sms_allowed;
    auth_state.pei = ctx->pei;
    auth_state.knas_int = knas_int;
    auth_state.knas_enc = knas_enc;
    auth_state.tmsi = request.tmsi;
    auth_state.next_uplink_count = outcome->uplink_count + 1;
    GutiParts guti;
    guti.mcc = kMcc;
    guti.mnc = kMnc;
    guti.amf_region_id = request.amf_region_id;
    guti.amf_set_id = request.amf_set_id;
    guti.amf_pointer = request.amf_pointer;
    guti.five_g_tmsi = request.tmsi;
    auth_state.guti = guti;
    auth_state.phase = UeAuthState::Phase::Done;

    // As for a SERVICE REQUEST: the gNB may not have released the UE's old connection yet.
    if (const auto live = ue_ngap_registry.next_downlink_count(ctx->supi)) {
        ue_security_contexts.settle_downlink_count(request.tmsi, *live);
    }
    ue_ngap_registry.register_ue(
        ctx->supi,
        NgapUeRegistry::Entry{&assoc,
                              static_cast<std::uint32_t>(auth_state.amf_ue_id),
                              static_cast<std::uint32_t>(auth_state.ran_ue_id),
                              knas_int,
                              knas_enc,
                              ue_security_contexts.next_downlink_count(request.tmsi),
                              request.tmsi});
    finish_deregistration(peers,
                          clients,
                          assoc,
                          ue_contexts,
                          ue_ngap_registry,
                          auth_state,
                          outcome->switch_off,
                          container);
}

// Whether the message signs the UE off.
bool is_deregistration_request(const UeAuthState& ue, const InitiatingMessage_t& msg) {
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value() || !ue.knas_int.has_value() || !ue.knas_enc.has_value()) {
        return false;
    }
    const auto request = amf::nas::decode_deregistration_request(
        *ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas);
    return request.has_value() && request->mac_valid;
}

// ADR-0896, TS 24.501 5.5.2.3: a UE that was told to deregister. Its ACCEPT ends the connection,
// and so does a request of its own to deregister, which crossed the network's. Nothing else is
// answered.
void handle_uplink_while_deregistering(NgapUeRegistry& ue_ngap_registry,
                                       UeAuthState& ue,
                                       const InitiatingMessage_t& msg) {
    const auto nas = extract_uplink_nas_pdu(msg);
    if (!nas.has_value() || !ue.knas_int.has_value() || !ue.knas_enc.has_value()) {
        return;
    }
    if (!amf::nas::decode_deregistration_accept(
             *ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas)
             .has_value()) {
        const auto request = amf::nas::decode_deregistration_request(
            *ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas);
        if (!request.has_value() || !request->mac_valid) {
            return;
        }
        if (!request->switch_off) {
            ue_ngap_registry.send_deregistration_accept(ue.supi);
        }
    }
    spdlog::info("amf-ngap: SUPI {} has accepted its deregistration", ue.supi);
    ue_ngap_registry.release_deregistered(ue.supi, static_cast<std::uint32_t>(ue.amf_ue_id));
}

// ADR-0643, TS 23.502 4.3.2.2.1 steps 14-15: the gNB's N2 PDU Session Response, answered by
// Nsmf_PDUSession_UpdateSMContext. TS 38.413 8.2.1.2: "Upon reception of the PDU SESSION RESOURCE
// SETUP RESPONSE message the AMF shall, for each PDU session indicated in the PDU Session ID IE,
// transfer transparently the PDU Session Resource Setup Response Transfer IE or PDU Session
// Resource Setup Unsuccessful Transfer IE to the SMF associated with the concerned PDU session."
// Each goes as the binary part of a multipart/related SmContextUpdateData with n2SmInfoType
// PDU_RES_SETUP_RSP or PDU_RES_SETUP_FAIL (TS 29.502); the SMF then installs the downlink rule
// (ADR-0259/ADR-0642). Disclosed: User Location Information is not forwarded, and the SMF's own
// answer to PDU_RES_SETUP_FAIL (step 15: a PDU Session Establishment Reject) is not built by this
// SMF yet (ADR-0260 decodes and acknowledges only), so nothing is relayed back to the UE.
// ADR-0643 / ADR-0745: one N2 SM information transfer from the gNB to the UE's SMF, as the binary
// part of a multipart/related Nsmf_PDUSession_UpdateSMContext with the given n2SmInfoType
// (TS 29.502). `step` names the TS 23.502 step in the log.
void forward_n2_sm_info_to_smf(const PeerEndpoints& peers,
                               sbi_core::http2::Client& smf_client,
                               sbi_core::OAuth2Client& smf_oauth,
                               const std::optional<nlohmann::json>& ctx,
                               const std::string& supi,
                               long pdu_session_id,
                               const std::vector<std::uint8_t>& transfer,
                               const std::string& n2_sm_info_type,
                               const char* step) {
    const auto psi = std::to_string(pdu_session_id);
    if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
        !ctx->at("smContextRefs").contains(psi)) {
        spdlog::warn("amf-ngap: no SM context ref for SUPI {} pduSessionId={}, {} not "
                     "forwarded to SMF",
                     supi,
                     psi,
                     n2_sm_info_type);
        return;
    }
    const auto sm_context_ref = ctx->at("smContextRefs").at(psi).get<std::string>();
    const auto token = smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: no SMF token, {} for SUPI {} pduSessionId={} not forwarded: {}",
                      n2_sm_info_type,
                      supi,
                      psi,
                      token.error());
        return;
    }
    sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
    sbi_gen::RefToBinaryData n2_ref{};
    n2_ref.contentId = "n2SmInfo";
    update.n2SmInfo = n2_ref;
    update.n2SmInfoType = sbi_gen::N2SmInfoType{};
    update.n2SmInfoType->value = n2_sm_info_type;
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = nlohmann::json(update).dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.ngap";
    bin_part.content_id = "n2SmInfo";
    bin_part.body.assign(transfer.begin(), transfer.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = sm_context_uri(peers, sm_context_ref) + "/modify";
    http_req.headers.emplace("content-type", encoded.content_type_header);
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = encoded.body;
    const auto resp = smf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::error("amf-ngap: UpdateSMContext({}) for SUPI {} pduSessionId={} failed: {}",
                      n2_sm_info_type,
                      supi,
                      psi,
                      resp.error());
        return;
    }
    if (resp->status != 200 && resp->status != 204) {
        spdlog::error("amf-ngap: UpdateSMContext({}) for SUPI {} pduSessionId={} returned {}",
                      n2_sm_info_type,
                      supi,
                      psi,
                      resp->status);
        return;
    }
    spdlog::info("amf-ngap: forwarded {} for SUPI {} pduSessionId={} to SMF ({}), TS 23.502 {}",
                 n2_sm_info_type,
                 supi,
                 psi,
                 resp->status,
                 step);
}

void handle_pdu_session_resource_setup_response(const PeerEndpoints& peers,
                                                sbi_core::http2::Client& smf_client,
                                                sbi_core::OAuth2Client& smf_oauth,
                                                UeContextStore& ue_contexts,
                                                const UeAuthState& auth_state,
                                                const std::vector<std::uint8_t>& bytes) {
    const auto rsp = decode_setup_response(bytes);
    if (!rsp.has_value()) {
        spdlog::warn("amf-ngap: PDUSessionResourceSetupResponse did not decode or lacks the UE "
                     "NGAP IDs, ignoring");
        return;
    }
    if (auth_state.supi.empty() ||
        static_cast<unsigned long>(rsp->amf_ue_id) != auth_state.amf_ue_id) {
        spdlog::warn("amf-ngap: PDUSessionResourceSetupResponse for AMF-UE-NGAP-ID={} does not "
                     "match this association's UE, ignoring",
                     rsp->amf_ue_id);
        return;
    }
    for (const auto* items : {&rsp->setup, &rsp->failed}) {
        for (const auto& item : *items) {
            auth_state.queue->starting.wait(item.pdu_session_id);
        }
    }
    const auto ctx = ue_contexts.get(auth_state.supi);

    auto forward = [&](const SetupResponseItem& item, const std::string& n2_sm_info_type) {
        forward_n2_sm_info_to_smf(peers,
                                  smf_client,
                                  smf_oauth,
                                  ctx,
                                  auth_state.supi,
                                  item.pdu_session_id,
                                  item.transfer,
                                  n2_sm_info_type,
                                  "4.3.2.2.1 step 15");
    };

    for (const auto& item : rsp->setup) {
        forward(item, sbi_gen::N2SmInfoType::PDU_RES_SETUP_RSP);
    }
    for (const auto& item : rsp->failed) {
        forward(item, sbi_gen::N2SmInfoType::PDU_RES_SETUP_FAIL);
    }
}

// ADR-0745 phase 2, TS 23.502 4.3.3.2 steps 6-7: the gNB's PDU SESSION RESOURCE MODIFY RESPONSE.
// TS 38.413 8.2.3.2: the AMF transfers each PDU Session Resource Modify Response Transfer (or
// Modify Unsuccessful Transfer) transparently to the SMF -- n2SmInfoType PDU_RES_MOD_RSP or
// PDU_RES_MOD_FAIL. Disclosed: User Location Information is not forwarded (as for Setup).
void handle_pdu_session_resource_modify_response(const PeerEndpoints& peers,
                                                 sbi_core::http2::Client& smf_client,
                                                 sbi_core::OAuth2Client& smf_oauth,
                                                 UeContextStore& ue_contexts,
                                                 const UeAuthState& auth_state,
                                                 const std::vector<std::uint8_t>& bytes) {
    const auto rsp = decode_modify_response(bytes);
    if (!rsp.has_value()) {
        spdlog::warn("amf-ngap: PDUSessionResourceModifyResponse did not decode or lacks the UE "
                     "NGAP IDs, ignoring");
        return;
    }
    if (auth_state.supi.empty() ||
        static_cast<unsigned long>(rsp->amf_ue_id) != auth_state.amf_ue_id) {
        spdlog::warn("amf-ngap: PDUSessionResourceModifyResponse for AMF-UE-NGAP-ID={} does not "
                     "match this association's UE, ignoring",
                     rsp->amf_ue_id);
        return;
    }
    for (const auto* items : {&rsp->modified, &rsp->failed}) {
        for (const auto& item : *items) {
            auth_state.queue->starting.wait(item.pdu_session_id);
        }
    }
    const auto ctx = ue_contexts.get(auth_state.supi);
    for (const auto& [items, type] :
         {std::pair{&rsp->modified, sbi_gen::N2SmInfoType::PDU_RES_MOD_RSP},
          std::pair{&rsp->failed, sbi_gen::N2SmInfoType::PDU_RES_MOD_FAIL}}) {
        for (const auto& item : *items) {
            forward_n2_sm_info_to_smf(peers,
                                      smf_client,
                                      smf_oauth,
                                      ctx,
                                      auth_state.supi,
                                      item.pdu_session_id,
                                      item.transfer,
                                      type,
                                      "4.3.3.2 step 7");
        }
    }
}

// ADR-0872, TS 23.502 4.3.4.2 steps 6-7: the gNB's PDU SESSION RESOURCE RELEASE RESPONSE goes to
// the SMF as PDU_RES_REL_RSP. Nothing is sent for a session the SMF has already ended here.
void handle_pdu_session_resource_release_response(const PeerEndpoints& peers,
                                                  sbi_core::http2::Client& smf_client,
                                                  sbi_core::OAuth2Client& smf_oauth,
                                                  UeContextStore& ue_contexts,
                                                  const UeAuthState& auth_state,
                                                  const std::vector<std::uint8_t>& bytes) {
    const auto rsp = decode_release_response(bytes);
    if (!rsp.has_value() || auth_state.supi.empty() ||
        static_cast<unsigned long>(rsp->amf_ue_id) != auth_state.amf_ue_id) {
        spdlog::warn(
            "amf-ngap: PDUSessionResourceReleaseResponse does not decode or does not match "
            "this association's UE, ignoring");
        return;
    }
    for (const auto& item : rsp->released) {
        auth_state.queue->starting.wait(item.pdu_session_id);
    }
    const auto ctx = ue_contexts.get(auth_state.supi);
    for (const auto& item : rsp->released) {
        if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
            !ctx->at("smContextRefs").contains(std::to_string(item.pdu_session_id))) {
            continue;
        }
        forward_n2_sm_info_to_smf(peers,
                                  smf_client,
                                  smf_oauth,
                                  ctx,
                                  auth_state.supi,
                                  item.pdu_session_id,
                                  item.transfer,
                                  sbi_gen::N2SmInfoType::PDU_RES_REL_RSP,
                                  "4.3.4.2 step 7a");
    }
}

// ADR-0666: whether a message is one this association dispatches per UE, and its RAN-UE-NGAP-ID
// (nullopt if the IE is absent or does not decode). RAN-UE-NGAP-ID is unique within one gNB
// (TS 38.413 9.3.3.2), so it keys this association's UE states.
struct UeMessageKey {
    bool per_ue = false;
    std::optional<unsigned long> ran_ue_id;
};
UeMessageKey ue_message_key(const NGAP_PDU_t& pdu) {
    const ConcreteProtocolIE_Field_t* ie = nullptr;
    if (pdu.present == NGAP_PDU_PR_initiatingMessage) {
        const auto& v = pdu.choice.initiatingMessage->value;
        switch (v.present) {
            case InitiatingMessage__value_PR_InitialUEMessage:
                ie = ::ngap::find_ie(v.choice.InitialUEMessage.protocolIEs, 85);
                break;
            case InitiatingMessage__value_PR_UplinkNASTransport:
                ie = ::ngap::find_ie(v.choice.UplinkNASTransport.protocolIEs, 85);
                break;
            case InitiatingMessage__value_PR_UEContextReleaseRequest:
                ie = ::ngap::find_ie(v.choice.UEContextReleaseRequest.protocolIEs, 85);
                break;
            case InitiatingMessage__value_PR_UERadioCapabilityInfoIndication:
                ie = ::ngap::find_ie(v.choice.UERadioCapabilityInfoIndication.protocolIEs, 85);
                break;
            case InitiatingMessage__value_PR_HandoverNotify:
                ie = ::ngap::find_ie(v.choice.HandoverNotify.protocolIEs, 85);
                break;
            case InitiatingMessage__value_PR_PathSwitchRequest:
                ie = ::ngap::find_ie(v.choice.PathSwitchRequest.protocolIEs, 85);
                break;
            default:
                return {};
        }
    } else if (pdu.present == NGAP_PDU_PR_successfulOutcome) {
        const auto& v = pdu.choice.successfulOutcome->value;
        switch (v.present) {
            case SuccessfulOutcome__value_PR_UEContextReleaseComplete:
                ie = ::ngap::find_ie(v.choice.UEContextReleaseComplete.protocolIEs, 85);
                break;
            case SuccessfulOutcome__value_PR_PDUSessionResourceSetupResponse:
                ie = ::ngap::find_ie(v.choice.PDUSessionResourceSetupResponse.protocolIEs, 85);
                break;
            // v0.3.0 + #125 local merge: ADR-0745 phase 2's Modify Response is UE-associated too.
            case SuccessfulOutcome__value_PR_PDUSessionResourceModifyResponse:
                ie = ::ngap::find_ie(v.choice.PDUSessionResourceModifyResponse.protocolIEs, 85);
                break;
            case SuccessfulOutcome__value_PR_PDUSessionResourceReleaseResponse:
                ie = ::ngap::find_ie(v.choice.PDUSessionResourceReleaseResponse.protocolIEs, 85);
                break;
            case SuccessfulOutcome__value_PR_InitialContextSetupResponse:
                ie = ::ngap::find_ie(v.choice.InitialContextSetupResponse.protocolIEs, 85);
                break;
            default:
                return {};
        }
    } else if (pdu.present == NGAP_PDU_PR_unsuccessfulOutcome) {
        const auto& v = pdu.choice.unsuccessfulOutcome->value;
        if (v.present != UnsuccessfulOutcome__value_PR_InitialContextSetupFailure) {
            return {};
        }
        ie = ::ngap::find_ie(v.choice.InitialContextSetupFailure.protocolIEs, 85);
    }
    if (pdu.present != NGAP_PDU_PR_initiatingMessage &&
        pdu.present != NGAP_PDU_PR_successfulOutcome &&
        pdu.present != NGAP_PDU_PR_unsuccessfulOutcome) {
        return {};
    }
    if (ie == nullptr) {
        return {true, std::nullopt};
    }
    auto* id =
        static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
    if (id == nullptr) {
        return {true, std::nullopt};
    }
    const auto value = static_cast<unsigned long>(*id);
    ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, id);
    return {true, value};
}

// ADR-0666: a bound on the UE states one association holds, above the 100K-subscriber load run on
// a single gNB. A resource limit, not a 3GPP value.
constexpr std::size_t kMaxUesPerAssociation = 262144;

// ADR-0877: an UL NAS TRANSPORT and the gNB's answers for PDU sessions need no session but their
// own, and wait for that one where they use it. Every other message waits for all of its UE's.
bool waits_for_its_session_only(const NGAP_PDU_t& pdu) {
    if (pdu.present == NGAP_PDU_PR_initiatingMessage) {
        return pdu.choice.initiatingMessage->procedureCode == 46; // id-UplinkNASTransport
    }
    if (pdu.present == NGAP_PDU_PR_successfulOutcome) {
        const auto code = pdu.choice.successfulOutcome->procedureCode;
        return code == 29 || code == 26 ||
               code == 28; // id-PDUSessionResourceSetup, Modify, Release
    }
    return false;
}

// ADR-0882: HANDOVER NOTIFY and PATH SWITCH REQUEST bring a UE to this association.
bool arrival_of(const NGAP_PDU_t& pdu) {
    return pdu.present == NGAP_PDU_PR_initiatingMessage &&
           (pdu.choice.initiatingMessage->procedureCode == 11 /* id-HandoverNotification */ ||
            pdu.choice.initiatingMessage->procedureCode == 25 /* id-PathSwitchRequest */);
}

// The RAN-UE-NGAP-ID at the source gNB, of HANDOVER REQUIRED and HANDOVER CANCEL.
std::optional<unsigned long> handover_ran_ue_id(const NGAP_PDU_t& pdu) {
    if (pdu.present != NGAP_PDU_PR_initiatingMessage) {
        return std::nullopt;
    }
    const auto& v = pdu.choice.initiatingMessage->value;
    const ConcreteProtocolIE_Field_t* ie = nullptr;
    if (v.present == InitiatingMessage__value_PR_HandoverRequired) {
        ie = ::ngap::find_ie(v.choice.HandoverRequired.protocolIEs, 85);
    } else if (v.present == InitiatingMessage__value_PR_HandoverCancel) {
        ie = ::ngap::find_ie(v.choice.HandoverCancel.protocolIEs, 85);
    }
    auto* id =
        ie == nullptr
            ? nullptr
            : static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
    if (id == nullptr) {
        return std::nullopt;
    }
    const auto value = static_cast<unsigned long>(*id);
    ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, id);
    return value;
}

// The queue with work of the UE that sends this message, on whatever connection it was: by the
// 5G-TMSI in a first message, by the AMF-UE-NGAP-ID in a handover or path switch. Null: none.
std::shared_ptr<UeQueue> queue_of_known_ue(UeQueues& ue_queues, const NGAP_PDU_t& pdu) {
    if (pdu.present != NGAP_PDU_PR_initiatingMessage) {
        return nullptr;
    }
    const auto& v = pdu.choice.initiatingMessage->value;
    const ConcreteProtocolIE_Field_t* amf_id = nullptr;
    switch (v.present) {
        case InitiatingMessage__value_PR_InitialUEMessage: {
            const auto* ie = ::ngap::find_ie(v.choice.InitialUEMessage.protocolIEs, 38);
            auto* nas =
                ie == nullptr
                    ? nullptr
                    : static_cast<NAS_PDU_t*>(::ngap::decode_ie_value(&asn_DEF_NAS_PDU, *ie));
            if (nas == nullptr) {
                return nullptr;
            }
            const std::vector<std::uint8_t> bytes(nas->buf, nas->buf + nas->size);
            ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas);
            if (const auto guti = amf::nas::peek_guti_registration_request(bytes)) {
                return ue_queues.of_tmsi(guti->tmsi);
            }
            if (const auto unnamed = amf::nas::peek_unnamed_registration(bytes)) {
                return ue_queues.of_tmsi(unnamed->cleartext.tmsi);
            }
            if (const auto leaving = amf::nas::peek_deregistration_request(bytes)) {
                return ue_queues.of_tmsi(leaving->tmsi);
            }
            const auto tmsi = amf::nas::peek_service_request_tmsi(bytes);
            return tmsi.has_value() ? ue_queues.of_tmsi(*tmsi) : nullptr;
        }
        case InitiatingMessage__value_PR_HandoverRequired:
            amf_id = ::ngap::find_ie(v.choice.HandoverRequired.protocolIEs, 10);
            break;
        case InitiatingMessage__value_PR_HandoverCancel:
            amf_id = ::ngap::find_ie(v.choice.HandoverCancel.protocolIEs, 10);
            break;
        case InitiatingMessage__value_PR_HandoverNotify:
            amf_id = ::ngap::find_ie(v.choice.HandoverNotify.protocolIEs, 10);
            break;
        case InitiatingMessage__value_PR_PathSwitchRequest: // id-SourceAMF-UE-NGAP-ID
            amf_id = ::ngap::find_ie(v.choice.PathSwitchRequest.protocolIEs, 100);
            break;
        default:
            return nullptr;
    }
    auto* id = amf_id == nullptr ? nullptr
                                 : static_cast<AMF_UE_NGAP_ID_t*>(
                                       ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *amf_id));
    if (id == nullptr) {
        return nullptr;
    }
    long value = 0;
    asn_INTEGER2long(id, &value);
    ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, id);
    return ue_queues.of_amf_ue_id(static_cast<std::uint64_t>(value));
}

void handle_association(const PeerEndpoints& peers,
                        ngap_core::SctpSocket assoc,
                        sbi_core::http2::Client& nsacf_client,
                        sbi_core::OAuth2Client& nsacf_oauth,
                        sbi_core::http2::Client& smsf_client,
                        sbi_core::OAuth2Client& smsf_oauth,
                        sbi_core::http2::Client& ausf_client,
                        sbi_core::OAuth2Client& ausf_oauth,
                        sbi_core::http2::Client& pcf_client,
                        sbi_core::OAuth2Client& pcf_oauth,
                        sbi_core::http2::Client& smf_client,
                        sbi_core::OAuth2Client& smf_oauth,
                        const std::string& amf_instance_id,
                        UeContextStore& ue_contexts,
                        NgapUeRegistry& ue_ngap_registry,
                        UeSecurityContextStore& ue_security_contexts,
                        AmfUeIdIndexStore& amf_ue_id_index,
                        amf::ngap::GnbAssociationRegistry& gnb_associations,
                        std::uint8_t amf_region_id,
                        std::uint16_t amf_set_id,
                        std::uint8_t amf_pointer,
                        NgapShutdownCoordinator& shutdown_coordinator,
                        UeQueues& ue_queues) {
    spdlog::info("amf-ngap: gNB association established");
    ToldMessages told_messages(peers.told); // ADR-1046
    assoc.on_sent([&told_messages](const auto& bytes) { told_messages.message(bytes); });

    // ADR-0394: brackets this exact SctpSocket object (a by-value parameter, never moved again
    // after this point -- every helper this file passes it to takes it by reference) for the
    // whole time it could be blocked in receive() below, so a real SIGTERM can interrupt it via
    // shutdown_now() instead of racing this thread's own use of the shared clients/stores passed
    // in above. RAII covers every return path in this function without duplicating the
    // unregister call at each one.
    shutdown_coordinator.register_association(&assoc);
    struct UnregisterOnExit {
        NgapShutdownCoordinator& coordinator;
        ngap_core::SctpSocket* socket;
        ~UnregisterOnExit() { coordinator.unregister_association(socket); }
    } unregister_guard{shutdown_coordinator, &assoc};

    // ADR-0666: one UeAuthState per UE on this association, keyed by RAN-UE-NGAP-ID. Before, one
    // state served the whole association, so a second UE's uplink was dispatched on the first
    // UE's phase and dropped.
    // ADR-0877: a UE's state is used by its queue only.
    std::map<unsigned long, std::shared_ptr<UeAuthState>> ues;
    std::size_t forget_left_at = 1024;
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0095): this association's own
    // real gNB identity, captured at NGSetupRequest -- registered into gnb_associations so a real
    // N2 handover elsewhere can route a HandoverRequest onto THIS association, unregistered when
    // it closes below.
    std::optional<std::vector<std::uint8_t>> this_gnb_id;
    amf::Access this_access = amf::Access::ThreeGpp; // ADR-0884
    std::string this_n3iwf_id;
    std::string this_rat_type;
    nlohmann::json this_global_id;
    // ADR-0877: a limit on memory, not a 3GPP value.
    constexpr std::size_t kMaxUnfinishedMessages = 8192;
    AssociationWork work(kMaxUnfinishedMessages);
    const Beside beside = [&](std::function<void()> request) {
        work.post_from_work(ue_queues.sessions().get_executor(), std::move(request));
    };

    // ADR-0882.
    HandoverServices handover{
        .peers = peers,
        .smf_client = smf_client,
        .smf_oauth = smf_oauth,
        .ue_contexts = ue_contexts,
        .ue_ngap_registry = ue_ngap_registry,
        .ue_security_contexts = ue_security_contexts,
        .amf_ue_id_index = amf_ue_id_index,
        .gnb_associations = gnb_associations,
        .plmn = {},
        .amf_region_id = amf_region_id,
        .amf_set_id = amf_set_id,
        .amf_pointer = amf_pointer,
        .run_after =
            [&ue_queues](std::chrono::milliseconds delay, std::function<void()> later) {
                const auto timer = std::make_shared<boost::asio::steady_timer>(
                    ue_queues.sessions().get_executor(), delay);
                timer->async_wait([timer, later = std::move(later)](const auto& error) {
                    if (error) {
                        return;
                    }
                    try {
                        later();
                    } catch (const std::exception& e) {
                        spdlog::warn("amf-ngap: delayed work failed: {}", e.what());
                    }
                });
            },
    };
    encode_plmn_identity(kMcc, kMnc, handover.plmn.data());

    const SmsAtSmsf sms_at_smsf{
        .activate =
            [&](const std::string& supi, amf::Access access, const std::string& rat_type) {
                return activate_sms_at_smsf(
                    peers, smsf_client, smsf_oauth, amf_instance_id, supi, access, rat_type);
            },
        .deactivate =
            [&](const std::string& supi) {
                deactivate_sms_at_smsf(peers, smsf_client, smsf_oauth, supi);
            },
        .admit =
            [&](const std::string& supi, amf::Access access, const SNssaiBytes& slice) {
                return report_ue_to_nsacf(
                    peers, nsacf_client, nsacf_oauth, supi, access, slice, /*increase=*/true);
            },
    };
    const PeerClients clients{.smf = smf_client,
                              .smf_oauth = smf_oauth,
                              .pcf = pcf_client,
                              .pcf_oauth = pcf_oauth,
                              .nsacf = nsacf_client,
                              .nsacf_oauth = nsacf_oauth,
                              .smsf = smsf_client,
                              .smsf_oauth = smsf_oauth};

    const auto slice_checks = running_slice_checks(); // ADR-0907
    const auto drone_checks = running_drone_checks();

    // ADR-0933: UEs that another AMF handed to this one, until their first message comes.
    std::mutex handed_mutex;
    std::map<unsigned long, std::shared_ptr<UeAuthState>> handed;
    const auto take_handed = [&](amf::ReallocatedUe moved, const nlohmann::json& ran_node_id) {
        const auto ue = std::make_shared<UeAuthState>();
        ue->queue = ue_queues.make();
        ue->reached_by = [&ue_queues, own = std::weak_ptr(ue->queue)](auto tmsi) {
            if (const auto ue_queue = own.lock()) {
                ue_queues.remember(0, tmsi, ue_queue);
            }
        };
        const auto& security = moved.ue.security;
        ue->ran_ue_id = moved.ran_ue_id;
        ue->amf_ue_id = g_next_amf_ue_ngap_id.fetch_add(1);
        ue->ran_node_id = ran_node_id;
        ue->old_amf = moved.initial_amf_name;
        ue->supi = security.supi;
        ue->kamf = security.kamf;
        ue->ngksi = security.ngksi;
        ue->nas_algorithms = security.nas_algorithms;
        ue->knas_int =
            aka_crypto::derive_knas_int(security.kamf, security.nas_algorithms.integrity);
        ue->knas_enc =
            aka_crypto::derive_knas_enc(security.kamf, security.nas_algorithms.ciphering);
        ue->ue_security_capability = security.ue_security_capability;
        ue->eps_algorithms = security.eps_algorithms;
        ue->s1_ue_network_capability = security.s1_ue_network_capability;
        ue->security_mode_commands = security.uplink_count;
        ue->phase = UeAuthState::Phase::AwaitingSecurityModeComplete;
        {
            const std::lock_guard lock(handed_mutex);
            if (handed.size() >= kMaxUesPerAssociation) {
                throw std::runtime_error("too many UEs from other AMFs");
            }
            handed[ue->ran_ue_id] = ue;
        }
        work.post_from_work(ue->queue->strand,
                            [&,
                             ue,
                             pei = security.pei,
                             request = std::move(moved.registration),
                             at = std::move(moved.location)] {
                                auto outcome = amf::nas::read_whole_registration_request(request);
                                const auto location = location_ies(at);
                                if (!outcome.has_value()) {
                                    return;
                                }
                                spdlog::info(
                                    "amf-ngap: SUPI {} comes from AMF {}", ue->supi, ue->old_amf);
                                outcome->pei = pei;
                                finish_registration(peers,
                                                    nsacf_client,
                                                    nsacf_oauth,
                                                    smsf_client,
                                                    smsf_oauth,
                                                    smf_client,
                                                    smf_oauth,
                                                    pcf_client,
                                                    pcf_oauth,
                                                    ue_contexts,
                                                    ue_ngap_registry,
                                                    amf_instance_id,
                                                    assoc,
                                                    ue_security_contexts,
                                                    amf_ue_id_index,
                                                    amf_region_id,
                                                    amf_set_id,
                                                    amf_pointer,
                                                    *ue,
                                                    std::move(*outcome),
                                                    std::nullopt,
                                                    location.get());
                                ue->queue->ue_state = ue;
                                ue_queues.remember(ue->amf_ue_id, ue->tmsi, ue->queue);
                            });
    };
    struct NoMoreArrivals {
        amf::UeArrivals* arrivals;
        const void* connection;
        ~NoMoreArrivals() {
            if (arrivals != nullptr) {
                arrivals->close(connection);
            }
        }
    } no_more_arrivals{peers.arrivals, &assoc};

    // One message, on the queue of its UE.
    const auto handle = [&](const NGAP_PDU_t* pdu,
                            const std::vector<std::uint8_t>& bytes,
                            const std::shared_ptr<UeAuthState>& ue_state) {
        if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
            pdu->choice.initiatingMessage->procedureCode == 12 /* id-HandoverPreparation */) {
            handle_handover_required(handover, assoc, this_gnb_id, *pdu->choice.initiatingMessage);
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode == 10 /* id-HandoverCancel */) {
            handle_handover_cancel(handover, assoc, *pdu->choice.initiatingMessage);
        } else if (arrival_of(*pdu)) {
            const auto& message = *pdu->choice.initiatingMessage;
            const auto arrived = message.procedureCode == 25 /* id-PathSwitchRequest */
                                     ? handle_path_switch_request(handover, assoc, message)
                                     : handle_handover_notify(handover, assoc, message);
            if (arrived.has_value()) {
                take_over(ue_state, *arrived, amf_region_id, amf_set_id, amf_pointer);
                if (message.procedureCode == 25) { // only said when it is new to the AMF
                    if (auto rat =
                            amf::nr_rat_type(message.value.choice.PathSwitchRequest.protocolIEs);
                        rat != "NR") {
                        ue_state->nr_rat = std::move(rat);
                    }
                }
            } else {
                *ue_state->left = true;
            }
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode == 15 /* id-InitialUEMessage */) {
            handle_initial_ue_message(peers,
                                      assoc,
                                      ausf_client,
                                      ausf_oauth,
                                      smf_client,
                                      smf_oauth,
                                      ue_contexts,
                                      ue_security_contexts,
                                      amf_ue_id_index,
                                      ue_ngap_registry,
                                      *ue_state,
                                      amf_region_id,
                                      amf_set_id,
                                      amf_pointer,
                                      sms_at_smsf,
                                      clients,
                                      *pdu->choice.initiatingMessage);
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode == 46 /* id-UplinkNASTransport */) {
            if (ue_state->deregistering) {
                handle_uplink_while_deregistering(
                    ue_ngap_registry, *ue_state, *pdu->choice.initiatingMessage);
                return;
            }
            if (try_registration_on_connection(peers,
                                               assoc,
                                               ausf_client,
                                               ausf_oauth,
                                               smf_client,
                                               smf_oauth,
                                               ue_contexts,
                                               ue_security_contexts,
                                               amf_ue_id_index,
                                               ue_ngap_registry,
                                               *ue_state,
                                               amf_region_id,
                                               amf_set_id,
                                               amf_pointer,
                                               sms_at_smsf,
                                               *pdu->choice.initiatingMessage)) {
                return;
            }
            const bool radio_id_kept =
                radio_id_acknowledged(ue_contexts, *ue_state, *pdu->choice.initiatingMessage);
            if (slice_checks != nullptr &&
                take_slice_uplink(*slice_checks, *ue_state, *pdu->choice.initiatingMessage)) {
                return;
            }
            if (drone_checks != nullptr &&
                take_drone_uplink(*drone_checks, *ue_state, *pdu->choice.initiatingMessage)) {
                return;
            }
            if (radio_id_kept) {
                return;
            }
            switch (ue_state->phase) {
                case UeAuthState::Phase::AwaitingAuthenticationResponse:
                    handle_uplink_nas_transport(peers,
                                                assoc,
                                                ausf_client,
                                                ausf_oauth,
                                                *ue_state,
                                                *pdu->choice.initiatingMessage);
                    break;
                case UeAuthState::Phase::AwaitingSecurityModeComplete:
                    handle_uplink_nas_transport_smc_complete(peers,
                                                             nsacf_client,
                                                             nsacf_oauth,
                                                             smsf_client,
                                                             smsf_oauth,
                                                             smf_client,
                                                             smf_oauth,
                                                             pcf_client,
                                                             pcf_oauth,
                                                             ue_contexts,
                                                             ue_ngap_registry,
                                                             amf_instance_id,
                                                             assoc,
                                                             ue_security_contexts,
                                                             amf_ue_id_index,
                                                             amf_region_id,
                                                             amf_set_id,
                                                             amf_pointer,
                                                             *ue_state,
                                                             *pdu->choice.initiatingMessage);
                    break;
                case UeAuthState::Phase::AwaitingRegistrationComplete:
                    handle_uplink_nas_transport_registration_complete(
                        peers,
                        pcf_client,
                        pcf_oauth,
                        ue_contexts,
                        ue_ngap_registry,
                        assoc,
                        *ue_state,
                        *pdu->choice.initiatingMessage);
                    break;
                case UeAuthState::Phase::AwaitingRegistrationUpdateComplete:
                    handle_uplink_nas_transport_registration_update_complete(
                        ue_security_contexts, *ue_state, *pdu->choice.initiatingMessage);
                    if (ue_state->from_other_amf && ue_state->phase == UeAuthState::Phase::Done) {
                        ue_state->from_other_amf = false;
                        establish_am_policy(peers, pcf_client, pcf_oauth, ue_contexts, *ue_state);
                        establish_ue_policy(peers, pcf_client, pcf_oauth, ue_contexts, *ue_state);
                    }
                    break;
                case UeAuthState::Phase::AwaitingPduSessionEstablishmentRequest:
                    // ADR-0486: an SMS may arrive before (or instead of) the PDU session
                    // request.
                    if (try_relay_uplink_sms(peers,
                                             smsf_client,
                                             smsf_oauth,
                                             *ue_state,
                                             *pdu->choice.initiatingMessage)) {
                        break;
                    }
                    if (try_relay_ue_policy(
                            peers, pcf_client, *ue_state, *pdu->choice.initiatingMessage)) {
                        break;
                    }
                    if (is_deregistration_request(*ue_state, *pdu->choice.initiatingMessage)) {
                        handle_uplink_nas_transport_deregistration(peers,
                                                                   clients,
                                                                   assoc,
                                                                   ue_contexts,
                                                                   ue_ngap_registry,
                                                                   *ue_state,
                                                                   *pdu->choice.initiatingMessage);
                        break;
                    }
                    handle_uplink_nas_transport_pdu_session_establishment(
                        peers,
                        smf_client,
                        smf_oauth,
                        amf_instance_id,
                        *ue_state,
                        ue_contexts,
                        ue_ngap_registry,
                        beside,
                        *pdu->choice.initiatingMessage);
                    break;
                case UeAuthState::Phase::Done:
                    // ADR-0486: SMS over NAS is the other post-establishment NAS procedure.
                    if (try_relay_uplink_sms(peers,
                                             smsf_client,
                                             smsf_oauth,
                                             *ue_state,
                                             *pdu->choice.initiatingMessage)) {
                        break;
                    }
                    if (try_relay_ue_policy(
                            peers, pcf_client, *ue_state, *pdu->choice.initiatingMessage)) {
                        break;
                    }
                    // ADR-0523: a 5GSM message for an existing PDU session (release).
                    if (try_relay_uplink_sm(peers,
                                            smf_client,
                                            smf_oauth,
                                            *ue_state,
                                            ue_contexts,
                                            ue_ngap_registry,
                                            *pdu->choice.initiatingMessage)) {
                        break;
                    }
                    // ADR-0749: a further PDU session (e.g. the IMS session after the data
                    // one).
                    if (is_additional_pdu_session_request(peers,
                                                          smf_client,
                                                          smf_oauth,
                                                          *ue_state,
                                                          ue_contexts,
                                                          ue_ngap_registry,
                                                          *pdu->choice.initiatingMessage)) {
                        handle_uplink_nas_transport_pdu_session_establishment(
                            peers,
                            smf_client,
                            smf_oauth,
                            amf_instance_id,
                            *ue_state,
                            ue_contexts,
                            ue_ngap_registry,
                            beside,
                            *pdu->choice.initiatingMessage);
                        break;
                    }
                    // ADR-0393: the one post-establishment NAS procedure this AMF implements --
                    // UE-originating Deregistration. Its own decode call is what actually
                    // recognizes whether this really is one; a message that isn't logs and is
                    // ignored from inside that function, same discipline as every other phase.
                    handle_uplink_nas_transport_deregistration(peers,
                                                               clients,
                                                               assoc,
                                                               ue_contexts,
                                                               ue_ngap_registry,
                                                               *ue_state,
                                                               *pdu->choice.initiatingMessage);
                    break;
            }
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode ==
                       42 /* id-UEContextReleaseRequest */) {
            handle_ue_context_release_request(assoc, *ue_state, *pdu->choice.initiatingMessage);
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode ==
                       44 /* id-UERadioCapabilityInfoIndication */) {
            handle_radio_capability_info(peers, ue_contexts, ue_ngap_registry, *ue_state, bytes);
        } else if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                   pdu->choice.initiatingMessage->procedureCode ==
                       60 /* id-UERadioCapabilityIDMapping */) {
            handle_radio_capability_id_mapping(peers, assoc, bytes);
        } else if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
                   pdu->choice.successfulOutcome->procedureCode ==
                       29 /* id-PDUSessionResourceSetup */) {
            handle_pdu_session_resource_setup_response(
                peers, smf_client, smf_oauth, ue_contexts, *ue_state, bytes);
        } else if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
                   pdu->choice.successfulOutcome->procedureCode ==
                       26 /* id-PDUSessionResourceModify */) {
            handle_pdu_session_resource_modify_response(
                peers, smf_client, smf_oauth, ue_contexts, *ue_state, bytes);
        } else if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
                   pdu->choice.successfulOutcome->procedureCode ==
                       28 /* id-PDUSessionResourceRelease */) {
            handle_pdu_session_resource_release_response(
                peers, smf_client, smf_oauth, ue_contexts, *ue_state, bytes);
        } else if ((pdu->present == NGAP_PDU_PR_successfulOutcome &&
                    pdu->choice.successfulOutcome->procedureCode ==
                        14 /* id-InitialContextSetup */) ||
                   (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome &&
                    pdu->choice.unsuccessfulOutcome->procedureCode ==
                        14 /* id-InitialContextSetup */)) {
            handle_initial_context_setup_outcome(
                peers, assoc, smf_client, smf_oauth, ue_contexts, *ue_state, bytes);
        } else if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
                   pdu->choice.successfulOutcome->procedureCode == 41 /* id-UEContextRelease */) {
            handle_ue_context_release_complete(assoc,
                                               peers,
                                               smf_client,
                                               smf_oauth,
                                               ue_contexts,
                                               ue_ngap_registry,
                                               ue_security_contexts,
                                               amf_ue_id_index,
                                               *ue_state,
                                               *pdu->choice.successfulOutcome);
        } else {
            if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
                pdu->choice.successfulOutcome->procedureCode == 40 /* id-UEContextModification */) {
                return; // ADR-0917: the gNB took the RFSP index
            }
            spdlog::warn("amf-ngap: received NGAP PDU (present={}) with no handler yet, ignoring",
                         static_cast<int>(pdu->present));
        }
    };

    while (true) {
        auto bytes = assoc.receive();
        if (bytes.empty()) {
            if (peers.arrivals != nullptr) {
                peers.arrivals->close(&assoc);
            }
            work.wait_all(); // it uses the socket, the clients and the UE states
            ues.merge(handed);
            spdlog::info("amf-ngap: gNB association closed ({} UE context(s))", ues.size());
            for (const auto& [ran_ue_id, state] : ues) {
                const auto& ue = *state;
                if (!ue.supi.empty()) {
                    // ADR-0754: only this UE context's entry; keep its downlink COUNT.
                    const auto next_downlink = ue_ngap_registry.unregister_ue(
                        ue.supi, static_cast<std::uint32_t>(ue.amf_ue_id), &assoc);
                    if (next_downlink.has_value() && ue.tmsi.has_value() && !ue.deregistered) {
                        // ADR-0827: Valkey may be away. Uncaught here, that ended the whole AMF.
                        try {
                            ue_security_contexts.settle_downlink_count(*ue.tmsi, *next_downlink);
                        } catch (const std::exception& e) {
                            spdlog::error("amf-ngap: downlink NAS COUNT of 5G-TMSI {:08x} not "
                                          "saved: {}",
                                          *ue.tmsi,
                                          e.what());
                        }
                    }
                }
            }
            if (this_gnb_id.has_value()) {
                gnb_associations.unregister_gnb(*this_gnb_id, &assoc);
                if (peers.aiot != nullptr) {
                    peers.aiot->forget(this_global_id);
                }
                if (peers.slice_availability != nullptr) {
                    peers.slice_availability->changed();
                }
            }
            return;
        }

        const std::shared_ptr<NGAP_PDU_t> pdu(::ngap::decode_pdu(bytes), [](NGAP_PDU_t* p) {
            if (p != nullptr) {
                ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, p);
            }
        });
        if (pdu == nullptr) {
            std::string hex;
            for (auto b : bytes) {
                char buf[4];
                std::snprintf(buf, sizeof(buf), "%02x", b);
                hex += buf;
            }
            spdlog::warn(
                "amf-ngap: failed to decode NGAP PDU ({} bytes), ignoring: {}", bytes.size(), hex);
            continue;
        }

        // ADR-0666: the UE this message belongs to. An InitialUEMessage starts a fresh state for
        // its RAN-UE-NGAP-ID; any other UE-associated message must name a UE this association
        // knows.
        std::shared_ptr<UeAuthState> ue_state;
        const auto key = ue_message_key(*pdu);
        const auto& ran_ue_id = key.ran_ue_id;
        if (key.per_ue && !ran_ue_id.has_value()) {
            spdlog::warn("amf-ngap: UE-associated message without a decodable RAN-UE-NGAP-ID, "
                         "ignoring");
            continue;
        }
        if (key.per_ue) {
            { // ADR-0933
                const std::lock_guard lock(handed_mutex);
                if (const auto it = handed.find(*ran_ue_id); it != handed.end()) {
                    ues[*ran_ue_id] = it->second;
                    handed.erase(it);
                }
            }
            const bool initial_ue =
                pdu->present == NGAP_PDU_PR_initiatingMessage &&
                pdu->choice.initiatingMessage->procedureCode == 15 /* id-InitialUEMessage */;
            if (initial_ue || arrival_of(*pdu)) {
                if (ues.size() >= forget_left_at) { // ADR-0882
                    std::erase_if(ues, [](const auto& ue) { return ue.second->left->load(); });
                    forget_left_at = std::max<std::size_t>(1024, 2 * ues.size());
                }
                if (!ues.contains(*ran_ue_id) && ues.size() >= kMaxUesPerAssociation) {
                    spdlog::error("amf-ngap: {} UE contexts on this association, the limit; "
                                  "RAN-UE-NGAP-ID={} ignored",
                                  ues.size(),
                                  *ran_ue_id);
                    continue;
                }
                auto& known = ues[*ran_ue_id];
                // The queue it has, on the connection it comes from (ADR-0877) or, for a first
                // message, here.
                auto queue = known != nullptr && initial_ue ? known->queue
                                                            : queue_of_known_ue(ue_queues, *pdu);
                known = std::make_shared<UeAuthState>();
                told_messages.starts(*ran_ue_id);
                known->ran_ue_id = *ran_ue_id;
                known->queue = queue != nullptr ? std::move(queue) : ue_queues.make();
                known->reached_by = [&ue_queues, own = std::weak_ptr(known->queue)](auto tmsi) {
                    if (const auto ue_queue = own.lock()) {
                        ue_queues.remember(0, tmsi, ue_queue);
                    }
                };
                ue_state = known;
            } else if (const auto it = ues.find(*ran_ue_id); it != ues.end()) {
                ue_state = it->second;
            } else {
                spdlog::warn("amf-ngap: UE-associated message (procedureCode {}) for unknown "
                             "RAN-UE-NGAP-ID={}, ignoring",
                             pdu->present == NGAP_PDU_PR_initiatingMessage
                                 ? pdu->choice.initiatingMessage->procedureCode
                             : pdu->present == NGAP_PDU_PR_successfulOutcome
                                 ? pdu->choice.successfulOutcome->procedureCode
                                 : pdu->choice.unsuccessfulOutcome->procedureCode,
                             *ran_ue_id);
                continue;
            }
        }

        if (peers.told) {
            told_messages.message(*pdu);
        }

        // ADR-0666: a send on an association the gNB has already dropped throws (sctp_sendmsg
        // EPIPE). Keep it to this association: the next receive() answers empty and the close path
        // above cleans up. Uncaught, it terminated the whole AMF, and with it every other gNB's N2.
        try {
            if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
                pdu->choice.initiatingMessage->procedureCode == 21 /* id-NGSetup */) {
                const auto told = peers.supported_slices->now();
                const auto node = handle_ng_setup_request(
                    assoc, *told, peers.amf_name, *pdu->choice.initiatingMessage);
                this_gnb_id = node.has_value() ? node->gnb_id : std::nullopt;
                this_access = node.has_value() ? node->access : amf::Access::ThreeGpp;
                this_n3iwf_id = node.has_value() ? node->n3iwf_id : "";
                this_rat_type = node.has_value() ? node->rat_type : "";
                this_global_id = node.has_value() ? node->global_id : nlohmann::json();
                if (this_gnb_id.has_value()) {
                    if (peers.aiot != nullptr) {
                        peers.aiot->forget(this_global_id); // NG Setup erases what it had
                    }
                    gnb_associations.register_gnb(
                        *this_gnb_id, &assoc, {node->global_id, node->tais, node->areas});
                    if (peers.broadcasts != nullptr && !this_global_id.is_null()) {
                        peers.broadcasts->gnb_up(this_global_id); // ADR-1096
                    }
                    if (const auto now = peers.supported_slices->now(); now != told) {
                        // They changed before this gNB was among those that are told (ADR-0935).
                        gnb_associations.send(*this_gnb_id, build_amf_configuration_update(*now));
                    }
                    if (peers.arrivals != nullptr && this_access == amf::Access::ThreeGpp &&
                        !this_global_id.is_null()) { // ADR-0933
                        peers.arrivals->open(
                            this_global_id,
                            &assoc,
                            [&take_handed, id = this_global_id](amf::ReallocatedUe ue) {
                                take_handed(std::move(ue), id);
                            });
                    }
                    if (peers.slice_availability != nullptr) { // ADR-0932
                        peers.slice_availability->changed();
                    }
                }
                continue;
            }
            if ((pdu->present == NGAP_PDU_PR_successfulOutcome &&
                 pdu->choice.successfulOutcome->procedureCode ==
                     0 /* id-AMFConfigurationUpdate */) ||
                (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome &&
                 pdu->choice.unsuccessfulOutcome->procedureCode ==
                     0 /* id-AMFConfigurationUpdate */)) {
                if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
                    spdlog::info("amf-ngap: a gNB took the AMF CONFIGURATION UPDATE");
                } else { // it goes on with the old slices (TS 38.413 8.7.3.3)
                    spdlog::error("amf-ngap: a gNB refused the AMF CONFIGURATION UPDATE");
                }
                continue;
            }
            if (is_aiot(*pdu)) { // ADR-0980
                if (peers.aiot == nullptr || !peers.aiot->from_gnb(this_global_id, bytes)) {
                    spdlog::warn("amf-ngap: an Ambient IoT message that cannot be read, ignoring");
                }
                continue;
            }
            if (is_broadcast_session(*pdu)) { // ADR-1096
                if (peers.broadcasts == nullptr ||
                    !peers.broadcasts->from_gnb(this_global_id, bytes)) {
                    spdlog::warn("amf-ngap: a broadcast message that cannot be read, ignoring");
                }
                continue;
            }
            if (is_warning_from_gnb(*pdu)) { // ADR-0910
                if (peers.warnings != nullptr) {
                    peers.warnings->from_gnb(this_global_id, bytes);
                }
                continue;
            }
            if ((pdu->present == NGAP_PDU_PR_successfulOutcome &&
                 pdu->choice.successfulOutcome->procedureCode ==
                     13 /* id-HandoverResourceAllocation */) ||
                (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome &&
                 pdu->choice.unsuccessfulOutcome->procedureCode ==
                     13 /* id-HandoverResourceAllocation */)) {
                // ADR-0096: the answer a HANDOVER REQUIRED at the source gNB waits for.
                const auto reply = parse_handover_reply(bytes);
                if (!this_gnb_id.has_value() || !reply.has_value() ||
                    !gnb_associations.deliver_reply_if_pending(
                        *this_gnb_id, reply->amf_ue_id, bytes)) {
                    spdlog::warn("amf-ngap: answer to a HandoverRequest that no one waits for, "
                                 "ignoring");
                }
                continue;
            }
        } catch (const std::exception& e) {
            spdlog::warn("amf-ngap: handling an NGAP PDU on this association failed: {}", e.what());
            continue;
        }

        auto queue = ue_state != nullptr ? ue_state->queue : nullptr;
        if (queue == nullptr) { // a handover or path switch: by the UE's IDs
            const auto known = handover_ran_ue_id(*pdu);
            const auto it = known.has_value() ? ues.find(*known) : ues.end();
            queue = it != ues.end() ? it->second->queue : queue_of_known_ue(ue_queues, *pdu);
        }
        if (queue == nullptr) {
            queue = ue_queues.make();
        }
        const bool session_message = waits_for_its_session_only(*pdu);
        const bool ends = pdu->present == NGAP_PDU_PR_successfulOutcome &&
                          pdu->choice.successfulOutcome->procedureCode == 41; // UEContextRelease
        work.post(queue->strand,
                  [&handle,
                   &ue_queues,
                   &slice_checks,
                   &drone_checks,
                   pdu,
                   bytes = std::move(bytes),
                   ue_state,
                   queue,
                   session_message,
                   &told_messages,
                   told_ue = ue_state != nullptr ? told_messages.of(*ran_ue_id) : nullptr,
                   access = this_access,
                   n3iwf_id = this_n3iwf_id,
                   rat_type = this_rat_type,
                   ran_node_id = this_global_id] {
                      if (!session_message) {
                          queue->starting.wait_all();
                      }
                      if (ue_state != nullptr) {
                          ue_state->access = access;
                          ue_state->n3iwf_id = n3iwf_id;
                          ue_state->rat_type = rat_type;
                          ue_state->ran_node_id = ran_node_id;
                      }
                      handle(pdu.get(), bytes, ue_state);
                      if (told_ue != nullptr) {
                          told_messages.is(*told_ue, ue_state->supi);
                      }
                      if (ue_state != nullptr && !*ue_state->left) {
                          queue->ue_state = ue_state;
                          ue_queues.remember(ue_state->amf_ue_id, ue_state->tmsi, queue);
                          if (slice_checks != nullptr) {
                              start_slice_checks(*slice_checks, queue);
                          }
                          if (drone_checks != nullptr) {
                              start_drone_checks(*drone_checks, queue);
                          }
                      }
                  });
        if (ends) {
            told_messages.ends(*ran_ue_id);
            ues.erase(*ran_ue_id); // ADR-0666: this UE's context is gone
        }
    }
}

} // namespace

void NgapUeRegistry::register_ue(const std::string& supi, Entry entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    release_unless(supi, entry.amf_ue_id);
    if (reports_ != nullptr && !entries_.contains(supi)) {
        reports_->connection(supi, /*connected=*/true);
    }
    auto& kept = entries_[supi] = entry;
    if (idle_ != nullptr) {
        idle_->has_connection(supi);
    }
    reserve_downlink_counts(kept);
}

void NgapUeRegistry::forget(std::unordered_map<std::string, Entry>::iterator it) {
    if (reports_ != nullptr) {
        reports_->connection(it->first, /*connected=*/false);
    }
    if (idle_ != nullptr) {
        idle_->lost_connection(
            it->first, Access{it->second.knas_int.nas_connection}, IdlePhones::Clock::now());
    }
    entries_.erase(it);
}

void NgapUeRegistry::release_old_connection(const std::string& supi, std::uint32_t new_amf_ue_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    release_unless(supi, new_amf_ue_id);
    ++new_registrations_[supi];
}

std::uint32_t NgapUeRegistry::new_registrations(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = new_registrations_.find(supi);
    return it == new_registrations_.end() ? 0 : it->second;
}

void NgapUeRegistry::release_unless(const std::string& supi, std::uint32_t amf_ue_id) {
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.amf_ue_id == amf_ue_id) {
        return;
    }
    if (it->second.socket != nullptr) {
        spdlog::info("amf-ngap: SUPI {} is back on another connection, releasing the old one",
                     supi);
        send_ue_context_release_command(*it->second.socket,
                                        it->second.amf_ue_id,
                                        it->second.ran_ue_id,
                                        CauseNas_normal_release);
    }
    forget(it);
}

void NgapUeRegistry::reserve_downlink_counts(Entry& entry) {
    entry.reserved_downlink_count = entry.next_downlink_count + kReservedCounts;
    if (reserve_ && entry.tmsi != 0) {
        reserve_(entry.tmsi, entry.reserved_downlink_count);
    }
}

void NgapUeRegistry::used_downlink_count(Entry& entry) {
    entry.next_downlink_count += 1;
    if (entry.next_downlink_count + kReservedCounts / 4 > entry.reserved_downlink_count) {
        reserve_downlink_counts(entry);
    }
}

std::optional<std::uint32_t>
NgapUeRegistry::unregister_ue(const std::string& supi,
                              std::optional<std::uint32_t> only_amf_ue_id,
                              const ngap_core::SctpSocket* only_socket) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() ||
        (only_amf_ue_id.has_value() && it->second.amf_ue_id != *only_amf_ue_id) ||
        (only_socket != nullptr && it->second.socket != only_socket)) {
        return std::nullopt;
    }
    const auto next = it->second.next_downlink_count;
    forget(it);
    return next;
}

std::optional<std::uint32_t> NgapUeRegistry::next_downlink_count(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return it->second.next_downlink_count;
}

bool NgapUeRegistry::has_live_association(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.contains(supi);
}

bool NgapUeRegistry::send_dl_nas_transport(const std::string& supi,
                                           std::uint8_t pdu_session_id,
                                           const std::vector<std::uint8_t>& n1_sm_container,
                                           std::optional<std::uint8_t> mm_cause) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    const auto nas_bytes = amf::nas::encode_dl_nas_transport(entry.knas_int,
                                                             entry.knas_enc,
                                                             entry.next_downlink_count,
                                                             pdu_session_id,
                                                             n1_sm_container,
                                                             mm_cause);
    send_downlink_nas_transport(*entry.socket, entry.amf_ue_id, entry.ran_ue_id, nas_bytes);
    used_downlink_count(entry);
    return true;
}

bool NgapUeRegistry::send_pdu_session_resource_setup_request(
    const std::string& supi,
    std::uint8_t pdu_session_id,
    std::uint8_t sst,
    const std::optional<std::array<std::uint8_t, 3>>& sd,
    const std::vector<std::uint8_t>& n1_sm_container,
    const std::vector<std::uint8_t>& n2_sm_transfer) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    SetupRequestInput in;
    in.amf_ue_id = entry.amf_ue_id;
    in.ran_ue_id = entry.ran_ue_id;
    in.pdu_session_id = pdu_session_id;
    in.s_nssai.sst = sst;
    in.s_nssai.sd = sd;
    // The NAS-PDU is optional (TS 38.413 9.2.1.1, 9.2.1.5): none for N2 information alone.
    if (!n1_sm_container.empty()) {
        in.pdu_session_nas_pdu = amf::nas::encode_dl_nas_transport(entry.knas_int,
                                                                   entry.knas_enc,
                                                                   entry.next_downlink_count,
                                                                   pdu_session_id,
                                                                   n1_sm_container);
    }
    in.setup_request_transfer = n2_sm_transfer;
    const auto bytes = encode_setup_request(in);
    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode PDUSessionResourceSetupRequest for SUPI {} "
                      "pduSessionId={}",
                      supi,
                      pdu_session_id);
        return false;
    }
    entry.socket->send(bytes);
    if (!n1_sm_container.empty()) {
        used_downlink_count(entry);
    }
    spdlog::info("amf-ngap: sent PDUSessionResourceSetupRequest ({} bytes) for SUPI {} "
                 "pduSessionId={} (TS 23.502 4.3.2.2.1 step 12)",
                 bytes.size(),
                 supi,
                 pdu_session_id);
    return true;
}

bool NgapUeRegistry::send_pdu_session_resource_modify_request(
    const std::string& supi,
    std::uint8_t pdu_session_id,
    const std::vector<std::uint8_t>& n1_sm_container,
    const std::vector<std::uint8_t>& n2_sm_transfer) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    ModifyRequestInput in;
    in.amf_ue_id = entry.amf_ue_id;
    in.ran_ue_id = entry.ran_ue_id;
    in.pdu_session_id = pdu_session_id;
    // The NAS-PDU is optional (TS 38.413 9.2.1.1, 9.2.1.5): none for N2 information alone.
    if (!n1_sm_container.empty()) {
        in.nas_pdu = amf::nas::encode_dl_nas_transport(entry.knas_int,
                                                       entry.knas_enc,
                                                       entry.next_downlink_count,
                                                       pdu_session_id,
                                                       n1_sm_container);
    }
    in.modify_request_transfer = n2_sm_transfer;
    const auto bytes = encode_modify_request(in);
    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode PDUSessionResourceModifyRequest for SUPI {} "
                      "pduSessionId={}",
                      supi,
                      pdu_session_id);
        return false;
    }
    entry.socket->send(bytes);
    if (!n1_sm_container.empty()) {
        used_downlink_count(entry);
    }
    spdlog::info("amf-ngap: sent PDUSessionResourceModifyRequest ({} bytes) for SUPI {} "
                 "pduSessionId={} (TS 23.502 4.3.3.2 step 4)",
                 bytes.size(),
                 supi,
                 pdu_session_id);
    return true;
}

bool NgapUeRegistry::send_pdu_session_resource_release_command(
    const std::string& supi,
    std::uint8_t pdu_session_id,
    const std::vector<std::uint8_t>& n1_sm_container,
    const std::vector<std::uint8_t>& n2_sm_transfer) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    ReleaseCommandInput in;
    in.amf_ue_id = entry.amf_ue_id;
    in.ran_ue_id = entry.ran_ue_id;
    in.pdu_session_id = pdu_session_id;
    if (!n1_sm_container.empty()) {
        in.nas_pdu = amf::nas::encode_dl_nas_transport(entry.knas_int,
                                                       entry.knas_enc,
                                                       entry.next_downlink_count,
                                                       pdu_session_id,
                                                       n1_sm_container);
    }
    in.release_command_transfer = n2_sm_transfer;
    const auto bytes = encode_release_command(in);
    if (bytes.empty()) {
        spdlog::error("amf-ngap: failed to PER-encode PDUSessionResourceReleaseCommand for SUPI {} "
                      "pduSessionId={}",
                      supi,
                      pdu_session_id);
        return false;
    }
    entry.socket->send(bytes);
    if (!n1_sm_container.empty()) {
        used_downlink_count(entry);
    }
    spdlog::info("amf-ngap: sent PDUSessionResourceReleaseCommand ({} bytes) for SUPI {} "
                 "pduSessionId={} (TS 23.502 4.3.4.2 step 4)",
                 bytes.size(),
                 supi,
                 pdu_session_id);
    return true;
}

bool NgapUeRegistry::send_dl_nas_sms(const std::string& supi,
                                     const std::vector<std::uint8_t>& sms) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    const auto nas_bytes = amf::nas::encode_dl_nas_transport_sms(
        entry.knas_int, entry.knas_enc, entry.next_downlink_count, sms);
    send_downlink_nas_transport(*entry.socket, entry.amf_ue_id, entry.ran_ue_id, nas_bytes);
    used_downlink_count(entry);
    return true;
}

bool NgapUeRegistry::send_dl_nas_ue_policy(const std::string& supi,
                                           const std::vector<std::uint8_t>& policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    const auto nas_bytes = amf::nas::encode_dl_nas_transport_ue_policy(
        entry.knas_int, entry.knas_enc, entry.next_downlink_count, policy);
    send_downlink_nas_transport(*entry.socket, entry.amf_ue_id, entry.ran_ue_id, nas_bytes);
    used_downlink_count(entry);
    return true;
}

bool NgapUeRegistry::send_deregistration_accept(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    Entry& entry = it->second;
    const auto nas_bytes = amf::nas::encode_deregistration_accept(
        entry.knas_int, entry.knas_enc, entry.next_downlink_count);
    send_downlink_nas_transport(*entry.socket, entry.amf_ue_id, entry.ran_ue_id, nas_bytes);
    used_downlink_count(entry);
    return true;
}

std::optional<std::uint32_t> NgapUeRegistry::amf_ue_id(const std::string& supi) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    return it == entries_.end() ? std::nullopt : std::optional(it->second.amf_ue_id);
}

bool NgapUeRegistry::send_deregistration_request(const std::string& supi,
                                                 std::uint32_t amf_ue_id,
                                                 Access access,
                                                 bool re_registration_required,
                                                 const Nssai& not_authorized,
                                                 bool uas_not_allowed) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr || it->second.amf_ue_id != amf_ue_id) {
        return false;
    }
    Entry& entry = it->second;
    send_downlink_nas_transport(*entry.socket,
                                entry.amf_ue_id,
                                entry.ran_ue_id,
                                amf::nas::encode_deregistration_request(entry.knas_int,
                                                                        entry.knas_enc,
                                                                        entry.next_downlink_count,
                                                                        access,
                                                                        re_registration_required,
                                                                        not_authorized,
                                                                        uas_not_allowed));
    used_downlink_count(entry);
    return true;
}

bool NgapUeRegistry::send_nas(const std::string& supi,
                              std::uint32_t amf_ue_id,
                              const std::vector<std::uint8_t>& message,
                              const Nssai& allowed_nssai,
                              const InNgap& in_ngap) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr || it->second.amf_ue_id != amf_ue_id) {
        return false;
    }
    Entry& entry = it->second;
    auto nas = amf::nas::protect_downlink(
        entry.knas_int, entry.knas_enc, entry.next_downlink_count, message);
    if (in_ngap) {
        const auto bytes = in_ngap(std::move(nas));
        if (bytes.empty()) {
            return false;
        }
        entry.socket->send(bytes);
    } else {
        send_downlink_nas_transport(
            *entry.socket, entry.amf_ue_id, entry.ran_ue_id, nas, allowed_nssai);
    }
    used_downlink_count(entry);
    return true;
}

bool NgapUeRegistry::release_deregistered(const std::string& supi, std::uint32_t amf_ue_id) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.amf_ue_id != amf_ue_id) {
        return false;
    }
    const auto entry = it->second;
    entries_.erase(it);
    if (entry.socket != nullptr) {
        send_ue_context_release_command(
            *entry.socket, entry.amf_ue_id, entry.ran_ue_id, CauseNas_deregister);
    }
    return true;
}

bool NgapUeRegistry::send_raw(const std::string& supi, const std::vector<std::uint8_t>& pdu_bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    it->second.socket->send(pdu_bytes);
    return true;
}

bool NgapUeRegistry::send_v2x(const std::string& supi, const amf::V2xForGnb& v2x) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    const auto bytes =
        amf::ngap::encode_v2x_change(it->second.amf_ue_id, it->second.ran_ue_id, v2x);
    if (bytes.empty()) {
        return false;
    }
    it->second.socket->send(bytes);
    return true;
}

bool NgapUeRegistry::send_policy(const std::string& supi,
                                 std::optional<long> rfsp,
                                 const std::optional<amf::AccessTime>& time) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(supi);
    if (it == entries_.end() || it->second.socket == nullptr) {
        return false;
    }
    const auto& entry = it->second;
    const auto bytes =
        amf::ngap::encode_policy_change(entry.amf_ue_id, entry.ran_ue_id, rfsp, time);
    if (bytes.empty()) {
        return false;
    }
    entry.socket->send(bytes);
    return true;
}

// Real, spawned once per accepted association -- constructs THIS association's own dedicated
// AUSF/PCF/SMF clients (sbi_core::http2::Client is synchronous/not thread-shared, same
// "separate thread gets its own separate client" discipline ADR-0006/ADR-0027 already
// established) and runs handle_association until the association closes. Gap-closure
// (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0095): moved out of run_ngap_lifecycle's own
// scope (previously constructed ONCE and shared by reference across every sequentially-handled
// association) specifically because real concurrency means two associations' threads could now
// otherwise race on the same non-thread-safe client -- a real correctness requirement, not
// stylistic.
void run_association_thread(ngap_core::SctpSocket assoc,
                            PeerEndpoints peers,
                            const std::string& amf_instance_id,
                            const std::string& nrf_base,
                            UeContextStore& ue_contexts,
                            NgapUeRegistry& ue_ngap_registry,
                            UeSecurityContextStore& ue_security_contexts,
                            AmfUeIdIndexStore& amf_ue_id_index,
                            amf::ngap::GnbAssociationRegistry& gnb_associations,
                            std::uint8_t amf_region_id,
                            std::uint16_t amf_set_id,
                            std::uint8_t amf_pointer,
                            NgapShutdownCoordinator& shutdown_coordinator,
                            std::shared_ptr<UeQueues> ue_queues) {
    sbi_core::http2::TlsConfig ausf_client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client ausf_client(std::move(ausf_client_tls));
    sbi_core::OAuth2Client ausf_oauth(
        ausf_client, nrf_base + "/oauth2/token", amf_instance_id, "nausf-auth", "AUSF");

    sbi_core::http2::TlsConfig pcf_client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client pcf_client(std::move(pcf_client_tls));
    sbi_core::OAuth2Client pcf_oauth(
        pcf_client, nrf_base + "/oauth2/token", amf_instance_id, kPcfServices, "PCF");

    // ADR-0277: this association's own NSACF client, same per-association ownership as every other
    // client here (see this function's own comment) rather than a shared one.
    sbi_core::http2::TlsConfig nsacf_client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client nsacf_client(std::move(nsacf_client_tls));
    sbi_core::OAuth2Client nsacf_oauth(
        nsacf_client, nrf_base + "/oauth2/token", amf_instance_id, "nnsacf-nsac", "NSACF");

    // ADR-0486: this association's own SMSF client (Nsmsf_SMService_Activate at registration).
    sbi_core::http2::TlsConfig smsf_client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client smsf_client(std::move(smsf_client_tls));
    sbi_core::OAuth2Client smsf_oauth(
        smsf_client, nrf_base + "/oauth2/token", amf_instance_id, "nsmsf-sms", "SMSF");

    sbi_core::http2::TlsConfig smf_client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client smf_client(std::move(smf_client_tls));
    sbi_core::OAuth2Client smf_oauth(
        smf_client, nrf_base + "/oauth2/token", amf_instance_id, "nsmf-pdusession", "SMF");

    handle_association(peers,
                       std::move(assoc),
                       nsacf_client,
                       nsacf_oauth,
                       smsf_client,
                       smsf_oauth,
                       ausf_client,
                       ausf_oauth,
                       pcf_client,
                       pcf_oauth,
                       smf_client,
                       smf_oauth,
                       amf_instance_id,
                       ue_contexts,
                       ue_ngap_registry,
                       ue_security_contexts,
                       amf_ue_id_index,
                       gnb_associations,
                       amf_region_id,
                       amf_set_id,
                       amf_pointer,
                       shutdown_coordinator,
                       *ue_queues);
}

constexpr const char* kDroneNotAllowed = "UAS services not allowed";
constexpr const char* kMovedToOtherAmf = "moved to another AMF"; // ADR-0903, beside the UDM's own

// ADR-0896: the network ends a registration (TS 23.502 4.2.2.3.3) when the UDM says so. The work of
// one UE runs on its queue, so nothing of it is under way meanwhile.
//
// A UE without a connection is not paged for it: it learns of it when it comes back, by the reject
// of its request (TS 24.501 5.5.2.3.1 NOTE 1).
class NetworkDeregistration : public std::enable_shared_from_this<NetworkDeregistration> {
public:
    struct Needs {
        PeerEndpoints peers;
        std::string nrf_base;
        std::string amf_instance_id;
        UeContextStore& ue_contexts;
        NgapUeRegistry& ue_ngap_registry;
        UeSecurityContextStore& ue_security_contexts;
        AmfUeIdIndexStore& amf_ue_id_index;
        UeQueues& ue_queues; // outlives this
        std::uint8_t amf_region_id;
        std::uint16_t amf_set_id;
        std::uint8_t amf_pointer;
    };

    explicit NetworkDeregistration(Needs needs)
        : n_(std::move(needs)), http_({.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}}),
          smf_(oauth("nsmf-pdusession", "SMF")), pcf_(oauth(kPcfServices, "PCF")),
          nsacf_(oauth("nnsacf-nsac", "NSACF")), smsf_(oauth("nsmsf-sms", "SMSF")) {}

    DeregistrationNoticeAnswer start(const std::string& supi,
                                     const std::string& registration_id,
                                     const std::string& reason,
                                     const Nssai& not_authorized = {}) {
        const auto ue_context = n_.ue_contexts.get(supi);
        if (!ue_context.has_value() || !is_registration(*ue_context, registration_id)) {
            return DeregistrationNoticeAnswer::UnknownRegistration;
        }
        const auto& registration = ue_context->at("registration");
        auto queue = registration.contains("tmsi")
                         ? n_.ue_queues.of_tmsi(registration.at("tmsi").get<std::uint32_t>())
                         : n_.ue_queues.of_amf_ue_id(registration.value("amfUeNgapId", 0UL));
        if (queue == nullptr) {
            queue = n_.ue_queues.make();
        }
        const std::lock_guard lock(mutex_);
        if (stopped_) {
            return DeregistrationNoticeAnswer::NotRunning;
        }
        work_.post(queue->strand, [this, queue, supi, registration_id, reason, not_authorized] {
            run(*queue, supi, registration_id, reason, not_authorized);
        });
        return DeregistrationNoticeAnswer::Accepted;
    }

    // ADR-0960: deregisters the phones that were silent for too long, a few at a time.
    void end_silent() {
        constexpr std::size_t kAtATime = 200;
        if (n_.peers.idle_phones == nullptr || work_.unfinished() > kAtATime) {
            return;
        }
        for (const auto& supi : n_.peers.idle_phones->silent(IdlePhones::Clock::now(), kAtATime)) {
            const auto ue_context = n_.ue_contexts.get(supi);
            if (ue_context.has_value() && ue_context->contains("registration")) {
                start(supi, ue_context->at("registration").value("id", ""), kSilentPhone);
            }
        }
    }

    // After it nothing of this runs any more.
    void stop() {
        {
            const std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        work_.wait_all();
    }

private:
    static bool is_registration(const nlohmann::json& ue_context, const std::string& id) {
        return ue_context.contains("registration") &&
               ue_context.at("registration").value("id", "") == id;
    }

    sbi_core::OAuth2Client oauth(const char* service, const char* nf_type) {
        return {http_, n_.nrf_base + "/oauth2/token", n_.amf_instance_id, service, nf_type};
    }

    void run(UeQueue& queue,
             const std::string& supi,
             const std::string& registration_id,
             const std::string& reason,
             const Nssai& not_authorized) {
        queue.starting.wait_all();
        if (reason == kSilentPhone && n_.ue_ngap_registry.amf_ue_id(supi).has_value()) {
            return; // it is back
        }
        // From here on the UE is not known here: nothing new starts for it.
        const auto ue_context = n_.ue_contexts.take(
            supi, [&](const auto& c) { return is_registration(c, registration_id); });
        if (!ue_context.has_value()) {
            return; // it has registered anew or deregistered meanwhile
        }
        const auto& registration = ue_context->at("registration");
        const auto access = registration.value("access", "") == sbi_name(Access::NonThreeGpp)
                                ? Access::NonThreeGpp
                                : Access::ThreeGpp;
        const auto action = reason == kMovedToOtherAmf
                                ? NetworkDeregistrationAction{.release_sessions = true}
                                : network_deregistration_action(reason);
        const auto connection = n_.ue_ngap_registry.amf_ue_id(supi);
        spdlog::info("amf-ngap: the network ends the registration of SUPI {}: {} ({})",
                     supi,
                     reason,
                     connection.has_value() ? "connected" : "idle");

        UeAuthState known;
        known.supi = supi;
        known.access = access;
        known.sms_allowed = registration.value("smsAllowed", false);
        known.allowed_nssai = nssai_of(registration);
        if (const auto live = std::static_pointer_cast<UeAuthState>(queue.ue_state.lock());
            live != nullptr && connection.has_value() && live->supi == supi &&
            live->amf_ue_id == *connection) {
            live->deregistered = true;
            live->deregistering = true;
            known = *live;
        }

        const bool uas_not_allowed = reason == kDroneNotAllowed;
        const bool told =
            action.tell_ue && connection.has_value() &&
            n_.ue_ngap_registry.send_deregistration_request(
                supi, *connection, access, action.re_register, not_authorized, uas_not_allowed);
        if (told) {
            repeat_until_accepted(
                supi, *connection, access, action.re_register, not_authorized, uas_not_allowed, 1);
        }
        const PeerClients clients{.smf = http_,
                                  .smf_oauth = smf_,
                                  .pcf = http_,
                                  .pcf_oauth = pcf_,
                                  .nsacf = http_,
                                  .nsacf_oauth = nsacf_,
                                  .smsf = http_,
                                  .smsf_oauth = smsf_};
        end_sessions_and_policy(n_.peers, clients, supi, *ue_context, action.release_sessions);
        if (!told && connection.has_value()) {
            n_.ue_ngap_registry.release_deregistered(supi, *connection);
        }
        end_admission_and_sms(n_.peers, clients, supi, access, registration);

        if (g_li_poi != nullptr) {
            g_li_poi->note_deregistered(supi);
        }
        notify_ue_event(UeEvent::Kind::Deregistered, supi, std::nullopt, access);
        charge_registration(n_.peers, "DEREGISTRATION", known, nullptr);
        if (g_paging != nullptr) {
            g_paging->note_deregistered(supi);
        }
        if (g_li_poi != nullptr && g_li_poi->is_target(supi)) {
            std::optional<GutiParts> guti;
            if (registration.contains("tmsi")) {
                guti.emplace();
                guti->mcc = kMcc;
                guti->mnc = kMnc;
                guti->amf_region_id = n_.amf_region_id;
                guti->amf_set_id = n_.amf_set_id;
                guti->amf_pointer = n_.amf_pointer;
                guti->five_g_tmsi = registration.at("tmsi").get<std::uint32_t>();
            }
            g_li_poi->report_deregistration(supi,
                                            /*switch_off=*/false,
                                            guti,
                                            std::nullopt,
                                            access,
                                            /*by_network=*/true);
            if (guti.has_value()) {
                g_li_poi->report_identifier_deassociation(supi, *guti, std::nullopt);
            }
        }
        // The UDM knows of the other reasons, or gave them itself.
        if (reason == kSilentPhone && n_.peers.udm_registration != nullptr &&
            !n_.ue_contexts.get(supi).has_value()) {
            n_.peers.udm_registration->purge(supi, access); // TS 29.503 5.3.2.4.2, 5.3.2.4.3
        }
        // Last: it needs Valkey, which may be away (ADR-0827).
        if (registration.contains("tmsi")) {
            n_.ue_security_contexts.remove(registration.at("tmsi").get<std::uint32_t>());
        }
        if (connection.has_value()) {
            n_.amf_ue_id_index.remove(*connection);
        }
    }

    // T3522, TS 24.501 5.5.2.3.5 a): sent again on its first four expiries, given up on the fifth.
    void repeat_until_accepted(const std::string& supi,
                               std::uint32_t connection,
                               Access access,
                               bool re_register,
                               const Nssai& not_authorized,
                               bool uas_not_allowed,
                               int sent) {
        const auto timer = std::make_shared<boost::asio::steady_timer>(
            n_.ue_queues.sessions().get_executor(),
            n_.peers.udm_registration != nullptr ? n_.peers.udm_registration->settings().t3522
                                                 : UdmRegistrationSettings{}.t3522);
        timer->async_wait([timer,
                           weak = weak_from_this(),
                           supi,
                           connection,
                           access,
                           re_register,
                           not_authorized,
                           uas_not_allowed,
                           sent](const auto& error) {
            const auto self = weak.lock();
            if (error || self == nullptr) {
                return;
            }
            const std::lock_guard lock(self->mutex_);
            if (self->stopped_) {
                return;
            }
            try {
                constexpr int kMostRequests = 5;
                auto& registry = self->n_.ue_ngap_registry;
                if (sent >= kMostRequests) {
                    if (registry.release_deregistered(supi, connection)) {
                        spdlog::warn("amf-ngap: SUPI {} did not answer {} DEREGISTRATION REQUESTs",
                                     supi,
                                     sent);
                    }
                } else if (registry.send_deregistration_request(supi,
                                                                connection,
                                                                access,
                                                                re_register,
                                                                not_authorized,
                                                                uas_not_allowed)) {
                    self->repeat_until_accepted(supi,
                                                connection,
                                                access,
                                                re_register,
                                                not_authorized,
                                                uas_not_allowed,
                                                sent + 1);
                }
            } catch (const std::exception& e) { // its gNB has gone
                spdlog::warn("amf-ngap: DEREGISTRATION REQUEST to SUPI {}: {}", supi, e.what());
            }
        });
    }

    const Needs n_;
    sbi_core::http2::Client http_;
    sbi_core::OAuth2Client smf_, pcf_, nsacf_, smsf_;
    AssociationWork work_{8192};
    std::mutex mutex_;
    bool stopped_ = false;
};

std::mutex g_network_deregistration_mutex;
std::shared_ptr<NetworkDeregistration> g_network_deregistration;

// `not_authorized`: the slices whose loss leaves the UE with none (ADR-0907).
DeregistrationNoticeAnswer deregister_without_slices(const std::string& supi,
                                                     const std::string& registration_id,
                                                     const std::string& reason,
                                                     const Nssai& not_authorized) {
    std::shared_ptr<NetworkDeregistration> running;
    {
        const std::lock_guard lock(g_network_deregistration_mutex);
        running = g_network_deregistration;
    }
    return running == nullptr ? DeregistrationNoticeAnswer::NotRunning
                              : running->start(supi, registration_id, reason, not_authorized);
}

DeregistrationNoticeAnswer deregister_on_notice(const std::string& supi,
                                                const std::string& registration_id,
                                                const std::string& reason) {
    return deregister_without_slices(supi, registration_id, reason, {});
}

void registration_moved(const std::string& supi, const std::string& registration_id) {
    deregister_on_notice(supi, registration_id, kMovedToOtherAmf);
}

namespace {

constexpr const char* kNoSliceLeft = "no slice left";

// ADR-0907: the authentication of UEs for their slices (TS 23.502 4.2.9). What belongs to a UE runs
// on its queue; the NSSAAF, which waits for the AAA server of the slice, is asked beside it.
class SliceChecks : public std::enable_shared_from_this<SliceChecks> {
public:
    using Needs = NetworkDeregistration::Needs;

    explicit SliceChecks(Needs needs)
        : n_(std::move(needs)), http_({.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}}),
          smf_(oauth("nsmf-pdusession", "SMF")), nsacf_(oauth("nnsacf-nsac", "NSACF")) {}

    // On the UE's queue, after each message: begins what is due.
    void start(const std::shared_ptr<UeQueue>& queue) {
        const auto ue = ue_of(*queue);
        if (ue == nullptr || ue->supi.empty() || ue->deregistered || ue->deregistering ||
            (ue->phase != UeAuthState::Phase::AwaitingPduSessionEstablishmentRequest &&
             ue->phase != UeAuthState::Phase::Done) ||
            (ue->pending_nssai.empty() && ue->untold_nssai.empty()) ||
            ue->ask_slices_after > std::chrono::steady_clock::now()) {
            return;
        }
        const auto connection = static_cast<std::uint32_t>(ue->amf_ue_id);
        if (const auto known = run_of(ue->supi);
            known != nullptr && known->connection == connection && known->queue == queue) {
            return;
        }
        if (n_.ue_ngap_registry.amf_ue_id(ue->supi) != connection) {
            return;
        }
        auto run = std::make_shared<Run>();
        run->queue = queue;
        run->supi = ue->supi;
        run->connection = connection;
        run->todo = ue->pending_nssai;
        {
            const std::lock_guard lock(mutex_);
            if (stopped_) {
                return;
            }
            runs_[ue->supi] = run;
        }
        if (run->todo.empty()) {
            tell(run, *ue, {});
            return;
        }
        spdlog::info(
            "amf-ngap: SUPI {} is authenticated for its slices {}", ue->supi, to_string(run->todo));
        next_slice(run);
    }

    // On the UE's queue. True when the message was one of the slice authentication or the answer to
    // a CONFIGURATION UPDATE COMMAND.
    bool take(UeAuthState& ue, const InitiatingMessage_t& msg) {
        const auto run = run_of(ue.supi);
        if (run == nullptr || run->connection != ue.amf_ue_id || !ue.knas_int.has_value() ||
            !ue.knas_enc.has_value()) {
            return false;
        }
        const auto nas = extract_uplink_nas_pdu(msg);
        if (!nas.has_value()) {
            return false;
        }
        auto message =
            amf::nas::decode_slice_uplink(*ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas);
        if (!message.has_value()) {
            return false;
        }
        ue.next_uplink_count = message->uplink_count + 1;
        using What = amf::nas::SliceUplink::What;
        if (message->what == What::ConfigurationUpdated && run->waits == Waits::ForUpdate) {
            run->waits = Waits::ForNothing;
            ++run->step;
            ue.untold_nssai.clear();
            store(ue);
            forget(run);
        } else if (message->what == What::Authentication && run->waits == Waits::ForUe &&
                   message->slice == run->login.slice) {
            run->waits = Waits::ForNothing;
            ++run->step;
            ask_nssaaf(run, std::move(message->eap));
        }
        return true;
    }

    // TS 23.502 4.2.9.3 step 5 and 4.2.9.4 step 5.
    bool notice(const std::string& supi, const SNssaiBytes& slice, bool revoked) {
        const auto ue_context = n_.ue_contexts.get(supi);
        if (!ue_context.has_value() || !ue_context->contains("registration") ||
            !ue_context->at("registration").contains("tmsi")) {
            return false;
        }
        const auto tmsi = ue_context->at("registration").at("tmsi").get<std::uint32_t>();
        auto queue = n_.ue_queues.of_tmsi(tmsi);
        if (queue == nullptr) {
            queue = n_.ue_queues.make();
        }
        return post(queue->strand, [this, queue, supi, tmsi, slice, revoked] {
            queue->starting.wait_all();
            const auto ue = ue_of(*queue);
            if (ue != nullptr && ue->supi == supi && !ue->deregistered && !ue->deregistering &&
                n_.ue_ngap_registry.amf_ue_id(supi) == ue->amf_ue_id) {
                notice_connected(queue, *ue, slice, revoked);
            } else {
                notice_idle(supi, tmsi, slice, revoked);
            }
        });
    }

    // After it nothing of this runs any more.
    void stop() {
        {
            const std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        work_.wait_all();
        askers_.join();
        const std::lock_guard lock(mutex_);
        runs_.clear();
    }

private:
    enum class Waits { ForNothing, ForUe, ForUpdate };

    // One UE on one connection.
    struct Run {
        std::shared_ptr<UeQueue> queue;
        std::string supi;
        std::uint32_t connection = 0;
        Nssai todo, passed, failed;
        SliceLogin login;
        Waits waits = Waits::ForNothing;
        std::uint64_t step = 0; // what a timer was started for
        std::function<bool()> send;
        int sent = 0;
    };
    using RunPtr = std::shared_ptr<Run>;

    static constexpr int kMostSent = 5; // TS 24.501 5.4.4.6 a) and 5.4.7.2.3 a)

    static bool has(const Nssai& slices, const SNssaiBytes& slice) {
        return std::find(slices.begin(), slices.end(), slice) != slices.end();
    }
    static void drop(Nssai& slices, const Nssai& gone) {
        std::erase_if(slices, [&](const auto& slice) { return has(gone, slice); });
    }
    static void add(Nssai& slices, const SNssaiBytes& slice) {
        if (!has(slices, slice) && slices.size() < kMaxAllowedNssai) {
            slices.push_back(slice);
        }
    }
    static std::shared_ptr<UeAuthState> ue_of(const UeQueue& queue) {
        return std::static_pointer_cast<UeAuthState>(queue.ue_state.lock());
    }

    sbi_core::OAuth2Client oauth(const char* service, const char* nf_type) {
        return {http_, n_.nrf_base + "/oauth2/token", n_.amf_instance_id, service, nf_type};
    }

    // False when this is stopping. The work is counted before it is known to be wanted, so that
    // stop() waits for all of it.
    template <typename Executor> bool post(const Executor& executor, std::function<void()> work) {
        const std::lock_guard lock(mutex_);
        if (stopped_) {
            return false;
        }
        work_.post_from_work(executor, std::move(work));
        return true;
    }

    RunPtr run_of(const std::string& supi) {
        const std::lock_guard lock(mutex_);
        const auto it = runs_.find(supi);
        return it == runs_.end() ? nullptr : it->second;
    }
    void forget(const RunPtr& run) {
        const std::lock_guard lock(mutex_);
        if (const auto it = runs_.find(run->supi); it != runs_.end() && it->second == run) {
            runs_.erase(it);
        }
    }
    // The UE of a run, on its queue; null when the run is over.
    std::shared_ptr<UeAuthState> alive(const RunPtr& run) {
        const auto ue = run_of(run->supi) == run ? ue_of(*run->queue) : nullptr;
        if (ue == nullptr || ue->supi != run->supi || ue->amf_ue_id != run->connection ||
            ue->deregistered || ue->deregistering) {
            forget(run);
            return nullptr;
        }
        return ue;
    }

    // Sends it now, and again at each expiry of the timer until the UE has answered.
    void send_until_answered(const RunPtr& run, Waits waits, std::function<bool()> send) {
        run->waits = waits;
        run->send = std::move(send);
        run->sent = 0;
        ++run->step;
        send_again(run);
    }
    void send_again(const RunPtr& run) {
        ++run->sent;
        if (!run->send()) {
            forget(run); // the UE has left the connection
            return;
        }
        const auto& settings = n_.peers.slice_authentication->settings();
        const auto timer =
            std::make_shared<boost::asio::steady_timer>(n_.ue_queues.sessions().get_executor());
        timer->expires_after(run->waits == Waits::ForUe ? settings.t3575 : settings.t3555);
        timer->async_wait(
            [timer, weak = weak_from_this(), run, step = run->step](const auto& error) {
                const auto self = weak.lock();
                if (error || self == nullptr) {
                    return;
                }
                self->post(run->queue->strand, [self, run, step] { self->expired(run, step); });
            });
    }
    void expired(const RunPtr& run, std::uint64_t step) {
        if (run->step != step) {
            return; // answered
        }
        const auto ue = alive(run);
        if (ue == nullptr) {
            return;
        }
        if (run->sent < kMostSent) {
            send_again(run);
            return;
        }
        spdlog::warn(
            "amf-ngap: SUPI {} did not answer {} messages about its slices", run->supi, run->sent);
        ++run->step;
        if (run->waits == Waits::ForUe) {
            run->failed.push_back(run->login.slice);
            next_slice(run);
        } else { // it is told with the next message about its slices
            ue->ask_slices_after = std::chrono::steady_clock::now() + retry();
            forget(run);
        }
    }
    std::chrono::seconds retry() const { return n_.peers.slice_authentication->settings().retry; }

    void next_slice(const RunPtr& run) {
        if (run->todo.empty()) {
            if (const auto ue = alive(run)) {
                settle(run, *ue);
            }
            return;
        }
        run->login.slice = run->todo.front();
        run->login.context_uri.clear();
        run->todo.erase(run->todo.begin());
        if (!run->login.gpsi.empty()) {
            ask_ue(run, amf::eap_identity_request());
            return;
        }
        post(askers_.get_executor(), [this, run] {
            const auto gpsi = n_.peers.slice_subscriptions->gpsi(run->supi);
            post(run->queue->strand, [this, run, gpsi] {
                const auto ue = alive(run);
                if (ue == nullptr) {
                    return;
                }
                if (!gpsi.has_value()) {
                    spdlog::error("amf-ngap: no GPSI of SUPI {}: {}", run->supi, gpsi.error());
                    run->todo.clear();
                    ue->ask_slices_after = std::chrono::steady_clock::now() + retry();
                    settle(run, *ue);
                } else if (!gpsi->has_value()) { // the AAA server knows a UE by its GPSI only
                    spdlog::warn("amf-ngap: SUPI {} has no GPSI, so no slice with an "
                                 "authentication of its own",
                                 run->supi);
                    run->failed.push_back(run->login.slice);
                    run->failed.insert(run->failed.end(), run->todo.begin(), run->todo.end());
                    run->todo.clear();
                    settle(run, *ue);
                } else {
                    run->login.gpsi = **gpsi;
                    ask_ue(run, amf::eap_identity_request());
                }
            });
        });
    }

    void ask_ue(const RunPtr& run, const std::vector<std::uint8_t>& eap) {
        send_until_answered(
            run,
            Waits::ForUe,
            [this,
             supi = run->supi,
             connection = run->connection,
             message = amf::nas::slice_authentication_message(false, run->login.slice, eap)] {
                return n_.ue_ngap_registry.send_nas(supi, connection, message);
            });
    }

    void ask_nssaaf(const RunPtr& run, std::vector<std::uint8_t> eap) {
        // The run keeps still until the answer: it waits for nothing.
        post(askers_.get_executor(), [this, run, eap = std::move(eap)] {
            auto answer = n_.peers.slice_authentication->next(run->login, eap);
            post(run->queue->strand,
                 [this, run, answer = std::move(answer)] { nssaaf_says(run, answer); });
        });
    }

    void nssaaf_says(const RunPtr& run, const SliceLoginStep& answer) {
        const auto ue = alive(run);
        if (ue == nullptr) {
            return;
        }
        if (answer.result == SliceLoginResult::GoesOn) {
            ask_ue(run, answer.eap);
            return;
        }
        if (answer.result == SliceLoginResult::NoAnswer) {
            ue->ask_slices_after = std::chrono::steady_clock::now() + retry();
        } else {
            const bool success = answer.result == SliceLoginResult::Success;
            spdlog::info("amf-ngap: SUPI {} {} for slice {}",
                         run->supi,
                         success ? "is authenticated" : "has failed its authentication",
                         to_string(Nssai{run->login.slice}));
            (success ? run->passed : run->failed).push_back(run->login.slice);
            n_.ue_ngap_registry.send_nas(
                run->supi,
                run->connection,
                amf::nas::slice_authentication_message(true, run->login.slice, answer.eap));
        }
        next_slice(run);
    }

    // A place in the slice (ADR-0278).
    bool admit(const UeAuthState& ue, const SNssaiBytes& slice, bool increase) {
        return report_ue_to_nsacf(n_.peers, http_, nsacf_, ue.supi, ue.access, slice, increase);
    }

    // TS 24.501 4.6.2.4: what the UE may use now that all its slices were asked for.
    void settle(const RunPtr& run, UeAuthState& ue) {
        run->waits = Waits::ForNothing;
        const auto passed = std::exchange(run->passed, {});
        const auto failed = std::exchange(run->failed, {});
        drop(ue.pending_nssai, passed);
        drop(ue.pending_nssai, failed);
        const auto before = ue.allowed_nssai;
        Nssai no_place;
        for (const auto& slice : passed) {
            if (!has(ue.allowed_nssai, slice)) {
                if (admit(ue, slice, /*increase=*/true)) {
                    add(ue.allowed_nssai, slice);
                } else {
                    no_place.push_back(slice);
                }
            }
        }
        for (const auto& slice : failed) {
            add(ue.untold_nssai, slice);
            if (has(ue.allowed_nssai, slice)) {
                admit(ue, slice, /*increase=*/false);
                end_sessions(ue.supi, slice);
            }
        }
        drop(ue.allowed_nssai, failed);
        if (ue.allowed_nssai.empty() && ue.pending_nssai.empty()) {
            allow_defaults(ue);
        }
        if (ue.allowed_nssai.empty() && ue.pending_nssai.empty()) {
            forget(run);
            deregister(ue.supi, ue.untold_nssai);
            return;
        }
        store(ue);
        if (ue.allowed_nssai == before && ue.untold_nssai.empty() && no_place.empty()) {
            forget(run); // authenticated again, or nobody could say
            return;
        }
        tell(run, ue, no_place);
    }

    // TS 23.502 4.2.9.4 step 5: the default slices that need no authentication.
    void allow_defaults(UeAuthState& ue) {
        const auto decision =
            decide_slices_for(n_.peers, ue.supi, std::nullopt, /*ue_can_authenticate=*/false);
        if (!decision.has_value()) {
            return;
        }
        for (const auto& slice : decision->allowed) {
            if (!has(ue.untold_nssai, slice) && admit(ue, slice, /*increase=*/true)) {
                add(ue.allowed_nssai, slice);
            }
        }
    }

    // The CONFIGURATION UPDATE COMMAND, for the gNB with the slices too. A gNB that has no context
    // of the UE yet gets it with the first slice.
    void tell(const RunPtr& run, UeAuthState& ue, const Nssai& no_place) {
        const auto message =
            amf::nas::configuration_update_command(ue.allowed_nssai, ue.untold_nssai, no_place);
        NgapUeRegistry::InNgap in_ngap;
        if (ue.context_setup_due && !ue.allowed_nssai.empty()) {
            ue.context_setup_due = false;
            if (ue.tmsi.has_value()) {
                n_.ue_security_contexts.start_as_keys(*ue.tmsi, *ue.kamf, ue.kgnb_count);
            }
            in_ngap = [this,
                       connection = run->connection,
                       ran_ue_id = static_cast<std::uint32_t>(ue.ran_ue_id),
                       capability = ue.ue_security_capability,
                       kamf = *ue.kamf,
                       access = ue.access,
                       count = ue.kgnb_count,
                       allowed = ue.allowed_nssai,
                       policy = stored_policy(n_.ue_contexts, ue.supi),
                       radio = ue.radio](std::vector<std::uint8_t> nas) {
                return encode_reconnect_initial_context_setup(connection,
                                                              ran_ue_id,
                                                              n_.amf_region_id,
                                                              n_.amf_set_id,
                                                              n_.amf_pointer,
                                                              capability,
                                                              kamf,
                                                              access,
                                                              count,
                                                              std::move(nas),
                                                              {},
                                                              allowed,
                                                              n_.peers,
                                                              radio,
                                                              policy);
            };
        }
        spdlog::info("amf-ngap: SUPI {} is told its slices: allowed {}, not authorized {}",
                     ue.supi,
                     to_string(ue.allowed_nssai),
                     to_string(ue.untold_nssai));
        send_until_answered(run,
                            Waits::ForUpdate,
                            [this,
                             first = std::make_shared<NgapUeRegistry::InNgap>(std::move(in_ngap)),
                             supi = run->supi,
                             connection = run->connection,
                             allowed = ue.allowed_nssai,
                             message] {
                                const auto setup = std::exchange(*first, {});
                                return n_.ue_ngap_registry.send_nas(
                                    supi, connection, message, allowed, setup);
                            });
    }

    void store(const UeAuthState& ue) {
        if (ue.tmsi.has_value()) {
            n_.ue_security_contexts.set_slices(
                *ue.tmsi, ue.allowed_nssai, ue.pending_nssai, ue.untold_nssai);
        }
        n_.ue_contexts.change(ue.supi, [&](nlohmann::json& c) {
            if (c.contains("registration")) {
                c["registration"]["nssai"] = registration_nssai(ue.allowed_nssai);
            }
        });
    }

    // TS 29.502 5.2.2.3.17.
    void end_sessions(const std::string& supi, const SNssaiBytes& slice) {
        const auto ue_context = n_.ue_contexts.get(supi);
        if (!ue_context.has_value() || !ue_context->contains("smContextRefs")) {
            return;
        }
        for (const auto& [psi, ref] : ue_context->at("smContextRefs").items()) {
            if (recorded_session_slice(
                    ue_context, psi, n_.peers.supported_slices->now()->front()) != slice) {
                continue;
            }
            sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
            update.release = true;
            update.cause.emplace().value = "REL_DUE_TO_SLICE_NOT_AUTHORIZED";
            const auto resp =
                post_sm_context_update(n_.peers, http_, smf_, ref.get<std::string>(), update);
            if (!resp.has_value() || resp->status >= 300) {
                spdlog::error("amf-ngap: PDU session {} of SUPI {} on a slice that is not "
                              "authorized was not ended: {}",
                              psi,
                              supi,
                              resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                               : resp.error());
            }
        }
    }

    void deregister(const std::string& supi, const Nssai& not_authorized) {
        const auto ue_context = n_.ue_contexts.get(supi);
        if (!ue_context.has_value() || !ue_context->contains("registration")) {
            return;
        }
        if (deregister_without_slices(supi,
                                      ue_context->at("registration").value("id", ""),
                                      kNoSliceLeft,
                                      not_authorized) != DeregistrationNoticeAnswer::Accepted) {
            spdlog::error("amf-ngap: SUPI {} has no slice left and could not be deregistered",
                          supi);
        }
    }

    void notice_connected(const std::shared_ptr<UeQueue>& queue,
                          UeAuthState& ue,
                          const SNssaiBytes& slice,
                          bool revoked) {
        if (!has(ue.allowed_nssai, slice) && !has(ue.pending_nssai, slice)) {
            return;
        }
        spdlog::info("amf-ngap: slice {} of SUPI {} {}",
                     to_string(Nssai{slice}),
                     ue.supi,
                     revoked ? "is taken back" : "needs a new authentication");
        if (!revoked) {
            add(ue.pending_nssai, slice);
            ue.ask_slices_after = {};
            store(ue);
            start(queue); // or after the run that is under way
            return;
        }
        // What was asked for the other slices is asked anew afterwards.
        auto run = std::make_shared<Run>();
        run->queue = queue;
        run->supi = ue.supi;
        run->connection = static_cast<std::uint32_t>(ue.amf_ue_id);
        run->failed = {slice};
        {
            const std::lock_guard lock(mutex_);
            runs_[ue.supi] = run;
        }
        settle(run, ue);
    }

    void notice_idle(const std::string& supi,
                     std::uint32_t tmsi,
                     const SNssaiBytes& slice,
                     bool revoked) {
        const auto context = n_.ue_security_contexts.get(tmsi);
        if (!context.has_value() || context->supi != supi) {
            return;
        }
        UeAuthState ue;
        ue.supi = supi;
        ue.tmsi = tmsi;
        ue.access = context->access;
        ue.allowed_nssai = allowed_nssai_of(*context, *n_.peers.supported_slices->now());
        ue.pending_nssai = context->pending_nssai;
        ue.untold_nssai = context->untold_nssai;
        const bool allowed = has(ue.allowed_nssai, slice);
        if (!allowed && !has(ue.pending_nssai, slice)) {
            return;
        }
        spdlog::info("amf-ngap: slice {} of SUPI {} (idle) {}",
                     to_string(Nssai{slice}),
                     supi,
                     revoked ? "is taken back" : "needs a new authentication");
        if (!revoked) {
            add(ue.pending_nssai, slice);
            store(ue);
            return;
        }
        drop(ue.allowed_nssai, {slice});
        drop(ue.pending_nssai, {slice});
        add(ue.untold_nssai, slice);
        if (allowed) {
            admit(ue, slice, /*increase=*/false);
            end_sessions(supi, slice);
        }
        if (ue.allowed_nssai.empty() && ue.pending_nssai.empty()) {
            allow_defaults(ue);
        }
        store(ue);
        if (ue.allowed_nssai.empty() && ue.pending_nssai.empty()) {
            deregister(supi, ue.untold_nssai);
        }
    }

    const Needs n_;
    sbi_core::http2::Client http_;
    sbi_core::OAuth2Client smf_, nsacf_;
    AssociationWork work_{8192};
    boost::asio::thread_pool askers_{8};
    std::mutex mutex_;
    bool stopped_ = false;
    std::unordered_map<std::string, RunPtr> runs_; // by SUPI
};

std::mutex g_slice_checks_mutex;
std::shared_ptr<SliceChecks> g_slice_checks;

std::shared_ptr<SliceChecks> running_slice_checks() {
    const std::lock_guard lock(g_slice_checks_mutex);
    return g_slice_checks;
}

bool take_slice_uplink(SliceChecks& checks, UeAuthState& ue, const InitiatingMessage_t& msg) {
    return checks.take(ue, msg);
}

void start_slice_checks(SliceChecks& checks, const std::shared_ptr<UeQueue>& queue) {
    checks.start(queue);
}

// UUAA-MM (TS 23.256 5.2.2.2) and what the USS wants of it later (5.2.4, 5.2.7). What belongs to a
// UE runs on its queue; the NEF, which waits for the USS, is asked beside it. The state is the
// record in the UE context: a notice for an idle UE changes it, and the UE hears of it when it
// comes back.
class DroneChecks : public std::enable_shared_from_this<DroneChecks> {
public:
    using Needs = NetworkDeregistration::Needs;

    explicit DroneChecks(Needs needs)
        : n_(std::move(needs)), http_({.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}}),
          smf_(http_, n_.nrf_base + "/oauth2/token", n_.amf_instance_id, "nsmf-pdusession", "SMF") {
    }

    // On the UE's queue, after each message: begins what is due. The slices come first (TS 23.256
    // 5.2.2.1 steps 5 and 6).
    void start(const std::shared_ptr<UeQueue>& queue) {
        const auto ue = std::static_pointer_cast<UeAuthState>(queue->ue_state.lock());
        if (ue == nullptr || !ue->look_at_uuaa || ue->supi.empty() || ue->deregistered ||
            ue->deregistering ||
            (ue->phase != UeAuthState::Phase::AwaitingPduSessionEstablishmentRequest &&
             ue->phase != UeAuthState::Phase::Done) ||
            !ue->pending_nssai.empty() || !ue->untold_nssai.empty() ||
            ue->ask_uss_after > std::chrono::steady_clock::now()) {
            return;
        }
        const auto connection = static_cast<std::uint32_t>(ue->amf_ue_id);
        if (const auto known = run_of(ue->supi);
            known != nullptr && known->connection == connection && known->queue == queue) {
            return; // what is under way ends first
        }
        if (n_.ue_ngap_registry.amf_ue_id(ue->supi) != connection) {
            return;
        }
        ue->look_at_uuaa = false;
        const auto record = uuaa_of(n_.ue_contexts.get(ue->supi));
        if (!record.has_value() ||
            (record->status != UuaaRecord::Status::Pending && !record->again && !record->untold)) {
            return;
        }
        auto run = std::make_shared<Run>();
        run->queue = queue;
        run->supi = ue->supi;
        run->connection = connection;
        {
            const std::lock_guard lock(mutex_);
            if (stopped_) {
                return;
            }
            runs_[ue->supi] = run;
        }
        if (record->untold) {
            tell(run, *record);
            return;
        }
        run->login.gpsi = record->gpsi;
        run->login.device_id = record->device_id;
        run->login.server_address = record->server_address;
        run->login.notification_uri = amf::peer_uris::uuaa_callback(n_.peers.self_base, ue->supi);
        run->login.pei = ue->pei;
        if (record->again && record->payload.has_value()) { // of the USS (TS 23.256 5.2.4.1)
            uas::ServiceLevelAa aa;
            aa.payloads.push_back(*record->payload);
            send(run,
                 Waits::ForUe,
                 amf::nas::service_level_aa_transport(uas::encode_service_level_aa(aa)));
            return;
        }
        ask_uss(run, record->payload);
    }

    // On the UE's queue. True when the message was the answer to one of these.
    bool take(UeAuthState& ue, const InitiatingMessage_t& msg) {
        const auto run = run_of(ue.supi);
        if (run == nullptr || run->connection != ue.amf_ue_id || !ue.knas_int.has_value() ||
            !ue.knas_enc.has_value()) {
            return false;
        }
        const auto nas = extract_uplink_nas_pdu(msg);
        if (!nas.has_value()) {
            return false;
        }
        const auto message = amf::nas::decode_service_level_aa_uplink(
            *ue.knas_int, *ue.knas_enc, ue.next_uplink_count, *nas);
        if (!message.has_value()) {
            return false;
        }
        ue.next_uplink_count = message->uplink_count + 1;
        if (!message->contents.has_value() && run->waits == Waits::ForUpdate) {
            answered(run);
            change(run->supi, [](UuaaRecord& record) {
                record.untold = false;
                record.payload.reset();
            });
            forget(run);
        } else if (message->contents.has_value() && run->waits == Waits::ForUe) {
            const auto aa = uas::decode_service_level_aa(*message->contents);
            if (!aa.has_value() || aa->payloads.empty()) {
                spdlog::warn("amf-ngap: SUPI {} sent no payload for its USS", ue.supi);
                return true;
            }
            answered(run);
            ask_uss(run, aa->payloads.front());
        }
        return true;
    }

    bool notice(const std::string& supi, const uas::UavNotice& notice) {
        const auto ue_context = n_.ue_contexts.get(supi);
        const auto record = uuaa_of(ue_context);
        if (!record.has_value() || record->status != UuaaRecord::Status::Success ||
            record->notify_corr_id != notice.notify_corr_id ||
            !ue_context->contains("registration") ||
            !ue_context->at("registration").contains("tmsi")) {
            return false;
        }
        auto queue =
            n_.ue_queues.of_tmsi(ue_context->at("registration").at("tmsi").get<std::uint32_t>());
        if (queue == nullptr) {
            queue = n_.ue_queues.make();
        }
        return post(queue->strand, [this, queue, supi, notice] {
            queue->starting.wait_all();
            using What = uas::UavNotice::What;
            spdlog::info("amf-ngap: the USS of SUPI {} {}",
                         supi,
                         notice.what == What::Revoke           ? "takes its authorization back"
                         : notice.what == What::Reauthenticate ? "wants it authenticated again"
                                                               : "has something for it");
            if (notice.what == What::Revoke) {
                refused(supi, first_of(notice.payloads), /*release=*/true);
            } else {
                change(supi, [&](UuaaRecord& known) {
                    known.payload = first_of(notice.payloads);
                    known.again = notice.what == What::Reauthenticate;
                    known.untold = !known.again;
                });
            }
            if (const auto ue = std::static_pointer_cast<UeAuthState>(queue->ue_state.lock());
                ue != nullptr && ue->supi == supi) {
                ue->look_at_uuaa = true;
                ue->ask_uss_after = {};
                start(queue);
            }
        });
    }

    // After it nothing of this runs any more.
    void stop() {
        {
            const std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        work_.wait_all();
        askers_.join();
        const std::lock_guard lock(mutex_);
        runs_.clear();
    }

private:
    enum class Waits { ForNothing, ForUe, ForUpdate };

    // One UE on one connection.
    struct Run {
        std::shared_ptr<UeQueue> queue;
        std::string supi;
        std::uint32_t connection = 0;
        uas::UavLogin login;
        Waits waits = Waits::ForNothing;
        std::uint64_t step = 0; // what a timer was started for
        std::vector<std::uint8_t> message;
        int sent = 0;
    };
    using RunPtr = std::shared_ptr<Run>;

    // False when this is stopping. The work is counted before it is known to be wanted, so that
    // stop() waits for all of it.
    template <typename Executor> bool post(const Executor& executor, std::function<void()> work) {
        const std::lock_guard lock(mutex_);
        if (stopped_) {
            return false;
        }
        work_.post_from_work(executor, std::move(work));
        return true;
    }
    RunPtr run_of(const std::string& supi) {
        const std::lock_guard lock(mutex_);
        const auto it = runs_.find(supi);
        return it == runs_.end() ? nullptr : it->second;
    }
    void forget(const RunPtr& run) {
        const std::lock_guard lock(mutex_);
        if (const auto it = runs_.find(run->supi); it != runs_.end() && it->second == run) {
            runs_.erase(it);
        }
    }
    // The UE of a run, on its queue; null when the run is over.
    std::shared_ptr<UeAuthState> alive(const RunPtr& run) {
        const auto ue = run_of(run->supi) == run
                            ? std::static_pointer_cast<UeAuthState>(run->queue->ue_state.lock())
                            : nullptr;
        if (ue == nullptr || ue->supi != run->supi || ue->amf_ue_id != run->connection ||
            ue->deregistered || ue->deregistering) {
            forget(run);
            return nullptr;
        }
        return ue;
    }
    static void answered(const RunPtr& run) {
        run->waits = Waits::ForNothing;
        ++run->step;
    }

    void change(const std::string& supi, const std::function<void(UuaaRecord&)>& apply) {
        n_.ue_contexts.change(supi, [&](nlohmann::json& c) {
            if (auto record = uuaa_of(std::optional<nlohmann::json>(std::in_place, c))) {
                apply(*record);
                c["uuaa"] = to_json(*record);
            }
        });
    }

    void send(const RunPtr& run, Waits waits, std::vector<std::uint8_t> message) {
        run->waits = waits;
        run->message = std::move(message);
        run->sent = 0;
        ++run->step;
        send_again(run);
    }
    void send_again(const RunPtr& run) {
        ++run->sent;
        if (!n_.ue_ngap_registry.send_nas(run->supi, run->connection, run->message)) {
            forget(run); // the UE has left the connection
            return;
        }
        const auto timer =
            std::make_shared<boost::asio::steady_timer>(n_.ue_queues.sessions().get_executor());
        timer->expires_after(run->waits == Waits::ForUe ? n_.peers.uuaa.ue_answer
                                                        : n_.peers.uuaa.t3555);
        timer->async_wait(
            [timer, weak = weak_from_this(), run, step = run->step](const auto& error) {
                const auto self = weak.lock();
                if (error || self == nullptr) {
                    return;
                }
                self->post(run->queue->strand, [self, run, step] { self->expired(run, step); });
            });
    }
    void expired(const RunPtr& run, std::uint64_t step) {
        constexpr int kMostSent = 5; // TS 24.501 5.4.4.6 a)
        if (run->step != step) {
            return; // answered
        }
        const auto ue = alive(run);
        if (ue == nullptr) {
            return;
        }
        if (run->waits == Waits::ForUpdate && run->sent < kMostSent) {
            send_again(run);
            return;
        }
        spdlog::warn(
            "amf-ngap: SUPI {} did not answer {} message(s) about its UUAA", run->supi, run->sent);
        ++run->step;
        later(run, *ue);
    }
    // Of what the USS sends the drone only the first message is kept.
    static std::optional<uas::AaPayload> first_of(const std::vector<uas::AaPayload>& payloads) {
        return payloads.empty() ? std::nullopt : std::optional(payloads.front());
    }
    // The record stays as it is, and the UE without UAS services.
    void later(const RunPtr& run, UeAuthState& ue) {
        ue.ask_uss_after = std::chrono::steady_clock::now() + n_.peers.uuaa.retry;
        ue.look_at_uuaa = true;
        forget(run);
    }

    void ask_uss(const RunPtr& run, const std::optional<uas::AaPayload>& payload) {
        // The run keeps still until the answer: it waits for nothing.
        post(askers_.get_executor(), [this, run, payload] {
            const auto answer = n_.peers.uav_authentication->next(
                run->login,
                payload.has_value() ? std::vector{*payload} : std::vector<uas::AaPayload>{});
            post(run->queue->strand, [this, run, answer] { uss_says(run, answer); });
        });
    }

    void uss_says(const RunPtr& run, const uas::UavLoginStep& answer) {
        const auto ue = alive(run);
        if (ue == nullptr) {
            return;
        }
        using Result = uas::UavLoginResult;
        if (answer.result == Result::NoAnswer) {
            later(run, *ue);
            return;
        }
        if (answer.result == Result::GoesOn) {
            uas::ServiceLevelAa aa;
            aa.payloads = answer.payloads;
            send(run,
                 Waits::ForUe,
                 amf::nas::service_level_aa_transport(uas::encode_service_level_aa(aa)));
            return;
        }
        if (answer.result == Result::Failure) {
            spdlog::info("amf-ngap: SUPI {} is not authorized by its USS", run->supi);
            const auto kept = uuaa_of(n_.ue_contexts.get(run->supi));
            if (refused(run->supi,
                        first_of(answer.payloads),
                        answer.release_resources || (kept.has_value() && kept->again))) {
                forget(run);
                return;
            }
        } else {
            spdlog::info("amf-ngap: SUPI {} is authorized by its USS as {}",
                         run->supi,
                         answer.authorized_id);
            change(run->supi, [&](UuaaRecord& record) {
                record.status = UuaaRecord::Status::Success;
                record.device_id = answer.authorized_id;
                record.notify_corr_id = answer.notify_corr_id;
                record.payload = first_of(answer.payloads);
                record.again = false;
                record.untold = true;
            });
        }
        if (const auto record = uuaa_of(n_.ue_contexts.get(run->supi))) {
            tell(run, *record);
        } else {
            forget(run);
        }
    }

    // TS 23.256 5.2.2.1 step 6, 5.2.2.2 step 11 and 5.2.7. True when the UE is deregistered.
    bool
    refused(const std::string& supi, const std::optional<uas::AaPayload>& payload, bool release) {
        change(supi, [&](UuaaRecord& record) {
            record.status = UuaaRecord::Status::Failed;
            record.payload = payload;
            record.again = false;
            record.untold = true;
        });
        const auto ue_context = n_.ue_contexts.get(supi);
        if (!ue_context.has_value()) {
            return true;
        }
        if (n_.peers.uuaa.deregister_on_failure) {
            const auto id = ue_context->value("/registration/id"_json_pointer, std::string{});
            if (deregister_on_notice(supi, id, kDroneNotAllowed) ==
                DeregistrationNoticeAnswer::Accepted) {
                return true;
            }
            spdlog::error("amf-ngap: SUPI {} could not be deregistered", supi);
        }
        if (release) {
            end_sessions(supi, *ue_context);
        }
        return false;
    }

    void end_sessions(const std::string& supi, const nlohmann::json& ue_context) {
        for (const auto& [psi, ref] :
             ue_context.value("smContextRefs", nlohmann::json::object()).items()) {
            const auto dnn =
                ue_context.value("smContextDnns", nlohmann::json::object()).value(psi, "");
            const auto slice =
                recorded_session_slice(std::optional<nlohmann::json>(std::in_place, ue_context),
                                       psi,
                                       n_.peers.supported_slices->now()->front());
            if (!is_aerial_service(n_.peers.uuaa, dnn, slice)) {
                continue;
            }
            sbi_gen::SmContextUpdateData_Nsmf_PDUSession update{};
            update.release = true;
            const auto resp =
                post_sm_context_update(n_.peers, http_, smf_, ref.get<std::string>(), update);
            if (!resp.has_value() || resp->status >= 300) {
                spdlog::error("amf-ngap: PDU session {} of SUPI {} for UAS services was not "
                              "ended: {}",
                              psi,
                              supi,
                              resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                               : resp.error());
            }
        }
    }

    // TS 24.501 5.4.4.2.
    void tell(const RunPtr& run, const UuaaRecord& record) {
        uas::ServiceLevelAa aa;
        const bool success = record.status == UuaaRecord::Status::Success;
        aa.result = success ? uas::AaResult::Successful : uas::AaResult::Failed;
        if (success) {
            aa.device_id = record.device_id;
        }
        if (record.payload.has_value()) {
            aa.payloads.push_back(*record.payload);
        }
        send(run,
             Waits::ForUpdate,
             amf::nas::service_level_aa_update(uas::encode_service_level_aa(aa)));
    }

    const Needs n_;
    sbi_core::http2::Client http_;
    sbi_core::OAuth2Client smf_;
    AssociationWork work_{8192};
    boost::asio::thread_pool askers_{8};
    std::mutex mutex_;
    bool stopped_ = false;
    std::unordered_map<std::string, RunPtr> runs_; // by SUPI
};

std::mutex g_drone_checks_mutex;
std::shared_ptr<DroneChecks> g_drone_checks;

std::shared_ptr<DroneChecks> running_drone_checks() {
    const std::lock_guard lock(g_drone_checks_mutex);
    return g_drone_checks;
}

bool take_drone_uplink(DroneChecks& checks, UeAuthState& ue, const InitiatingMessage_t& msg) {
    return checks.take(ue, msg);
}

void start_drone_checks(DroneChecks& checks, const std::shared_ptr<UeQueue>& queue) {
    checks.start(queue);
}

} // namespace

bool uuaa_notice(const std::string& supi, const uas::UavNotice& notice) {
    const auto checks = running_drone_checks();
    return checks != nullptr && checks->notice(supi, notice);
}

bool slice_notice(const std::string& supi, const SNssaiBytes& slice, bool revoked) {
    const auto checks = running_slice_checks();
    return checks != nullptr && checks->notice(supi, slice, revoked);
}

LiPoi* li_poi() {
    return g_li_poi;
}

EventExposureNotifier* event_notifier() {
    return g_event_notifier;
}

void set_initial_context_setup_hook(std::function<void(bool)> hook) {
    g_ics_outcome_hook = std::move(hook);
}

void set_paging_store(paging::PagingStore* store) {
    g_paging = store;
}

paging::PagingStore* paging_store() {
    return g_paging;
}

amf::SessionReleases::Answer send_sm_context_release(sbi_core::http2::Client& smf_client,
                                                     sbi_core::OAuth2Client& smf_oauth,
                                                     const std::string& sm_context_uri,
                                                     bool i_smf_only) {
    using Answer = amf::SessionReleases::Answer;
    const auto token = smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf-ngap: no SMF token to release {}: {}", sm_context_uri, token.error());
        return Answer::None;
    }
    sbi_core::http2::ClientRequest request;
    request.method = "POST";
    request.url = sm_context_uri + "/release";
    request.headers.emplace("authorization", "Bearer " + *token);
    if (i_smf_only) {
        request.headers.emplace("content-type", "application/json");
        request.body = R"({"ismfReleaseOnly":true})";
    }
    const auto resp = smf_client.send(request);
    if (!resp.has_value()) {
        spdlog::warn("amf-ngap: the SMF did not release {}: {}", sm_context_uri, resp.error());
        return Answer::None;
    }
    if (resp->status / 100 == 2 || resp->status == 404) { // 404: it is gone
        return Answer::Released;
    }
    spdlog::warn("amf-ngap: the SMF did not release {}: {}", sm_context_uri, resp->status);
    return Answer::Refused;
}

void run_ngap_lifecycle(const std::string& bind_address,
                        unsigned short bind_port,
                        const std::string& amf_instance_id,
                        const std::string& nrf_base,
                        const PeerEndpoints& peers,
                        UeContextStore& ue_contexts,
                        NgapUeRegistry& ue_ngap_registry,
                        UeSecurityContextStore& ue_security_contexts,
                        AmfUeIdIndexStore& amf_ue_id_index,
                        GnbAssociationRegistry& gnb_associations,
                        std::uint8_t amf_region_id,
                        std::uint16_t amf_set_id,
                        std::uint8_t amf_pointer,
                        LiPoi* li_poi,
                        EventExposureNotifier* event_notifier) {
    // Publish the POI for the SMC-complete handler's Registration hook. Set before the accept
    // loop, so it is visible to every association thread. nullptr when LI is disabled.
    g_li_poi = li_poi;
    g_event_notifier = event_notifier;

    ngap_core::SctpSocket listener;
    listener.bind_and_listen(bind_address, bind_port);
    // ADR-0394: bounds accept()'s own block so the loop below can periodically notice a real
    // SIGTERM instead of only ever waking on the next real gNB connection -- see
    // NgapShutdownCoordinator's own header comment for the rest of this fix.
    listener.set_receive_timeout(std::chrono::milliseconds(500));
    spdlog::info("amf-ngap: listening for NGAP/N2 (SCTP) on {}:{}", bind_address, bind_port);

    const auto coordinator = std::make_shared<NgapShutdownCoordinator>();
    auto& shutdown_coordinator = *coordinator;
    sbi_core::on_shutdown_signal([coordinator] { coordinator->begin_shutdown(); });

    // One thread per association; a future waits for its thread when it goes.
    std::vector<std::future<void>> associations;
    const auto ue_queues = std::make_shared<UeQueues>(peers.ngap_workers);

    // ADR-0896.
    std::shared_ptr<NetworkDeregistration> network_deregistration;
    if (peers.udm_registration != nullptr || peers.idle_phones != nullptr) {
        network_deregistration = std::make_shared<NetworkDeregistration>(
            NetworkDeregistration::Needs{.peers = peers,
                                         .nrf_base = nrf_base,
                                         .amf_instance_id = amf_instance_id,
                                         .ue_contexts = ue_contexts,
                                         .ue_ngap_registry = ue_ngap_registry,
                                         .ue_security_contexts = ue_security_contexts,
                                         .amf_ue_id_index = amf_ue_id_index,
                                         .ue_queues = *ue_queues,
                                         .amf_region_id = amf_region_id,
                                         .amf_set_id = amf_set_id,
                                         .amf_pointer = amf_pointer});
        const std::lock_guard lock(g_network_deregistration_mutex);
        g_network_deregistration = network_deregistration;
    }

    // ADR-0907.
    std::shared_ptr<SliceChecks> slice_checks;
    if (peers.slice_authentication != nullptr) {
        slice_checks = std::make_shared<SliceChecks>(
            NetworkDeregistration::Needs{.peers = peers,
                                         .nrf_base = nrf_base,
                                         .amf_instance_id = amf_instance_id,
                                         .ue_contexts = ue_contexts,
                                         .ue_ngap_registry = ue_ngap_registry,
                                         .ue_security_contexts = ue_security_contexts,
                                         .amf_ue_id_index = amf_ue_id_index,
                                         .ue_queues = *ue_queues,
                                         .amf_region_id = amf_region_id,
                                         .amf_set_id = amf_set_id,
                                         .amf_pointer = amf_pointer});
        const std::lock_guard lock(g_slice_checks_mutex);
        g_slice_checks = slice_checks;
    }

    std::shared_ptr<DroneChecks> drone_checks;
    if (peers.uav_authentication != nullptr) {
        drone_checks = std::make_shared<DroneChecks>(
            NetworkDeregistration::Needs{.peers = peers,
                                         .nrf_base = nrf_base,
                                         .amf_instance_id = amf_instance_id,
                                         .ue_contexts = ue_contexts,
                                         .ue_ngap_registry = ue_ngap_registry,
                                         .ue_security_contexts = ue_security_contexts,
                                         .amf_ue_id_index = amf_ue_id_index,
                                         .ue_queues = *ue_queues,
                                         .amf_region_id = amf_region_id,
                                         .amf_set_id = amf_set_id,
                                         .amf_pointer = amf_pointer});
        const std::lock_guard lock(g_drone_checks_mutex);
        g_drone_checks = drone_checks;
    }

    while (!shutdown_coordinator.stop_requested()) {
        auto maybe_assoc = listener.accept_or_timeout();
        if (network_deregistration != nullptr) {
            network_deregistration->end_silent();
        }
        if (!maybe_assoc.has_value()) {
            continue; // the 500ms poll interval elapsed with nothing pending -- loop back and
                      // recheck stop_requested()
        }
        // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0095): real concurrent
        // association handling -- one std::thread per accepted association (was strictly
        // sequential, ADR-0031: "a real AMF would handle multiple concurrent associations").
        std::erase_if(associations, [](const std::future<void>& association) {
            return association.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        });
        associations.push_back(std::async(std::launch::async,
                                          run_association_thread,
                                          std::move(*maybe_assoc),
                                          peers,
                                          amf_instance_id,
                                          nrf_base,
                                          std::ref(ue_contexts),
                                          std::ref(ue_ngap_registry),
                                          std::ref(ue_security_contexts),
                                          std::ref(amf_ue_id_index),
                                          std::ref(gnb_associations),
                                          amf_region_id,
                                          amf_set_id,
                                          amf_pointer,
                                          std::ref(shutdown_coordinator),
                                          ue_queues));
    }

    spdlog::info("amf-ngap: SIGTERM received, no longer accepting new associations -- waiting "
                 "for in-flight ones to finish");
    if (slice_checks != nullptr) {
        {
            const std::lock_guard lock(g_slice_checks_mutex);
            g_slice_checks.reset();
        }
        slice_checks->stop();
    }
    if (drone_checks != nullptr) {
        {
            const std::lock_guard lock(g_drone_checks_mutex);
            g_drone_checks.reset();
        }
        drone_checks->stop();
    }
    if (network_deregistration != nullptr) {
        {
            const std::lock_guard lock(g_network_deregistration_mutex);
            g_network_deregistration.reset();
        }
        network_deregistration->stop();
    }
    // ADR-0394: this is the wait that closes the real race -- main() (blocked in
    // sbi_core::run_multi_threaded) only proceeds to destroy the shared SBI clients/stores this
    // function's own parameters reference once every association thread that was still using them
    // has actually returned, not merely been asked to. The wait only reports a slow one; the
    // futures end the threads, whose calls to peers have a time limit of their own.
    shutdown_coordinator.wait_for_associations(std::chrono::seconds(5));
    associations.clear();
    spdlog::info("amf-ngap: shutdown complete");
}

std::vector<std::uint8_t> build_amf_configuration_update(const Nssai& supported_slices) {
    AMFConfigurationUpdate_t message{};
    add_plmn_support_list(message.protocolIEs, supported_slices);
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = 0 /* id-AMFConfigurationUpdate */;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_AMFConfigurationUpdate;
    pdu.choice.initiatingMessage->value.choice.AMFConfigurationUpdate = message;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

} // namespace amf::ngap
