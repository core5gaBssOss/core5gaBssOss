#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <ngap_core/sctp_socket.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "access.hpp"
#include "aka_crypto/kdf.hpp"
#include "am_policy.hpp"
#include "amf_ue_id_index_store.hpp"
#include "gnb_association_registry.hpp"
#include "peer_endpoints.hpp"
#include "uas_core/uav_authentication.hpp"
#include "ue_context_store.hpp"
#include "ue_policy_reports.hpp"
#include "ue_security_context_store.hpp"
#include "v2x.hpp"

// AMF's NGAP/N2 termination (TS 38.413) + minimal NAS-5GS (TS 24.501), per docs/DECISIONS.md's
// staged NGAP/NAS plan (Stage 1: NG Setup; Stage 2: InitialUEMessage -> RegistrationRequest ->
// real AUSF call -> AuthenticationRequest). Runs on its own dedicated thread doing blocking SCTP
// I/O, never on the HTTP/2 server's io_context -- the same "blocking transport gets its own
// thread" discipline ADR-0006 already established for run_nrf_lifecycle, extended to SCTP by
// ADR-0030's libs/ngap-core.

namespace amf {
class EventExposureNotifier; // src/event_exposure.hpp (ADR-0651)
class LiPoi; // src/li_poi.hpp -- the AMF's LI IRI-POI (ADR-0377); nullptr when LI is disabled
} // namespace amf

namespace amf::paging {
class PagingStore;
} // namespace amf::paging

namespace amf::ngap {

// The PLMN of this network, as the AMF broadcasts it to gNBs.
inline constexpr const char* kOwnMcc = "999";
inline constexpr const char* kOwnMnc = "70";

// Thread-safe registry mapping a UE's SUPI to enough live state for the SBI HTTP/2 server thread
// (route handlers, e.g. Namf_Communication N1N2MessageTransfer) to deliver a secured downlink NAS
// message to that UE's live NGAP association -- a genuine cross-thread handoff, since each NGAP
// association runs on its own dedicated thread doing blocking SCTP I/O (ADR-0030) while the SBI
// server runs on Boost.Asio's io_context thread. ADR-0038.
//
// Holds a non-owning pointer to the association's SctpSocket, valid only while that association's
// handle_association() call is still running -- register_ue/unregister_ue bracket that lifetime.
// All access serialized through this class's own mutex; in this build's current
// single-UE-per-association scope (ADR-0031) the owning NGAP thread is always blocked in
// SctpSocket::receive() (not sending) by the time an N1N2MessageTransfer can arrive for that UE,
// so there is no real send/send race today -- the mutex exists for correctness regardless of
// timing, not to paper over an observed race.
class NgapUeRegistry {
public:
    struct Entry {
        ngap_core::SctpSocket* socket = nullptr;
        std::uint32_t amf_ue_id = 0;
        std::uint32_t ran_ue_id = 0;
        aka_crypto::NasIntKey knas_int{};
        aka_crypto::NasEncKey knas_enc{};
        std::uint32_t next_downlink_count = 0;
        std::uint32_t tmsi = 0;                    // names the stored security context
        std::uint32_t reserved_downlink_count = 0; // set by the registry
    };

    // ADR-0873: how far ahead of the used NAS COUNTs the stored one is kept. An AMF that is killed
    // then goes on above every COUNT it used; a lower one is a replay to the UE (TS 24.501
    // 4.4.3.2). Below 256, so that the UE's estimate from the sequence number stays right.
    static constexpr std::uint32_t kReservedCounts = 32;
    using Reserve = std::function<void(std::uint32_t tmsi, std::uint32_t next)>;

    explicit NgapUeRegistry(Reserve reserve = {}) : reserve_(std::move(reserve)) {}

    // ADR-0960: hears of each UE that gets a connection or has none any more. Set before use.
    void watch_idle(std::shared_ptr<IdlePhones> idle) { idle_ = std::move(idle); }
    // ADR-0998: the same for the PCFs that want to know. Set before use.
    void watch_idle(std::shared_ptr<UePolicyReports> reports) { reports_ = std::move(reports); }

    // A UE that is still known on another connection has come back on this one: the old one is
    // released (ADR-0884, TS 23.501 5.3.3.3.2). A handover keeps the AMF-UE-NGAP-ID and releases
    // its source itself.
    void register_ue(const std::string& supi, Entry entry);
    // The same for a UE that has proved itself but is not registered on its new connection yet.
    void release_old_connection(const std::string& supi, std::uint32_t new_amf_ue_id);
    // How often that was called for the UE: a session that was starting meanwhile is not its own.
    std::uint32_t new_registrations(const std::string& supi);
    // ADR-0754: returns the removed entry's next downlink COUNT, so the caller can persist it.
    // With `only_amf_ue_id` and `only_socket`, removes the entry only if it is that UE context's
    // -- that AMF-UE-NGAP-ID on that association: a late UE CONTEXT RELEASE COMPLETE for an
    // association the UE already left must not remove the entry its reconnect (SERVICE REQUEST or
    // registration update) registered, nor, after an N2 handover (which keeps the AMF-UE-NGAP-ID),
    // the entry the target gNB's HANDOVER NOTIFY re-pointed.
    std::optional<std::uint32_t> unregister_ue(const std::string& supi,
                                               std::optional<std::uint32_t> only_amf_ue_id = {},
                                               const ngap_core::SctpSocket* only_socket = nullptr);
    // ADR-0754: the live entry's next downlink COUNT, if the UE has one.
    std::optional<std::uint32_t> next_downlink_count(const std::string& supi);

    // ADR-0486 increment 4: whether this SUPI has a live NGAP association right now -- the
    // CM-CONNECTED case of Namf_MT_EnableUEReachability (TS 23.502 clause 4.13.3.7).
    bool has_live_association(const std::string& supi);

    // Encodes (amf::nas::encode_dl_nas_transport) and sends a secured DlNasTransport carrying
    // n1_sm_container over the registered UE's live association, incrementing its downlink_count.
    // Returns false if no live association is registered for this SUPI.
    // `mm_cause`: the 5GMM cause when the container is the UE's own message sent back (ADR-0870).
    bool send_dl_nas_transport(const std::string& supi,
                               std::uint8_t pdu_session_id,
                               const std::vector<std::uint8_t>& n1_sm_container,
                               std::optional<std::uint8_t> mm_cause = {});

    // ADR-0643, TS 23.502 4.3.2.2.1 step 12: the N2 PDU Session Request. The same secured
    // DlNasTransport (and downlink_count increment) as send_dl_nas_transport, carried as the
    // list item's PDU Session NAS-PDU of an NGAP PDU SESSION RESOURCE SETUP REQUEST together with
    // the SMF's PDU Session Resource Setup Request Transfer, unchanged. Returns false if no live
    // association is registered for this SUPI or the message did not encode.
    bool
    send_pdu_session_resource_setup_request(const std::string& supi,
                                            std::uint8_t pdu_session_id,
                                            std::uint8_t sst,
                                            const std::optional<std::array<std::uint8_t, 3>>& sd,
                                            const std::vector<std::uint8_t>& n1_sm_container,
                                            const std::vector<std::uint8_t>& n2_sm_transfer);

    // ADR-0745 phase 2, TS 23.502 4.3.3.2 step 4: the N2 PDU Session Request of a network-
    // requested PDU session modification. The same secured DlNasTransport, as the item's NAS-PDU
    // of an NGAP PDU SESSION RESOURCE MODIFY REQUEST together with the SMF's PDU Session Resource
    // Modify Request Transfer, unchanged (no S-NSSAI in this item, TS 38.413 9.2.1.5).
    bool send_pdu_session_resource_modify_request(const std::string& supi,
                                                  std::uint8_t pdu_session_id,
                                                  const std::vector<std::uint8_t>& n1_sm_container,
                                                  const std::vector<std::uint8_t>& n2_sm_transfer);

    // ADR-0872, TS 23.502 4.3.4.2 step 4: the PDU SESSION RESOURCE RELEASE COMMAND with the SMF's
    // transfer and, when there is one, its NAS message.
    bool send_pdu_session_resource_release_command(const std::string& supi,
                                                   std::uint8_t pdu_session_id,
                                                   const std::vector<std::uint8_t>& n1_sm_container,
                                                   const std::vector<std::uint8_t>& n2_sm_transfer);

    // ADR-0486: same, for an SMS payload (DL NAS TRANSPORT, payload container type SMS) -- the
    // SMSF's CP-ACK / CP-DATA arriving as N1N2MessageTransfer n1MessageClass SMS.
    bool send_dl_nas_sms(const std::string& supi, const std::vector<std::uint8_t>& sms);
    bool send_dl_nas_ue_policy(const std::string& supi, const std::vector<std::uint8_t>& policy);

    // ADR-0393: encodes (amf::nas::encode_deregistration_accept) and sends a secured
    // DEREGISTRATION ACCEPT over the registered UE's live association, get-and-incrementing its
    // next_downlink_count exactly as send_dl_nas_transport does -- the registry's own count is the
    // single source of truth regardless of which thread calls this (an async
    // Namf_Communication N1N2MessageTransfer from the SBI server thread could have advanced it
    // since this UE's own NGAP thread last touched it). Returns false if no live association is
    // registered for this SUPI.
    bool send_deregistration_accept(const std::string& supi);

    // ADR-0896: the AMF-UE-NGAP-ID of the UE's connection, if it has one.
    std::optional<std::uint32_t> amf_ue_id(const std::string& supi);
    // DEREGISTRATION REQUEST (UE terminated). False when the UE is not on that connection.
    bool send_deregistration_request(const std::string& supi,
                                     std::uint32_t amf_ue_id,
                                     Access access,
                                     bool re_registration_required,
                                     const Nssai& not_authorized = {}, // ADR-0907
                                     bool uas_not_allowed = false);
    // ADR-0907: protects a plain NAS message and sends it, in a DOWNLINK NAS TRANSPORT (with the
    // Allowed NSSAI when there is one) or in what `in_ngap` makes of it. False when the UE is not
    // on that connection.
    using InNgap = std::function<std::vector<std::uint8_t>(std::vector<std::uint8_t> nas)>;
    bool send_nas(const std::string& supi,
                  std::uint32_t amf_ue_id,
                  const std::vector<std::uint8_t>& message,
                  const Nssai& allowed_nssai = {},
                  const InNgap& in_ngap = {});
    // Releases that connection of a deregistered UE and forgets it.
    bool release_deregistered(const std::string& supi, std::uint32_t amf_ue_id);

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0096): sends a pre-encoded raw
    // NGAP PDU on the registered UE's CURRENT live association -- used by handle_handover_notify
    // (running on the TARGET association's own thread) to send a real, AMF-initiated
    // UEContextReleaseCommand back onto the SOURCE association BEFORE re-pointing this SUPI's own
    // entry to the target. Same cross-thread send safety precedent send_dl_nas_transport above
    // already established (the source thread is blocked in SctpSocket::receive(), not sending, by
    // the time this is called). Returns false if no live association is registered for this SUPI.
    bool send_raw(const std::string& supi, const std::vector<std::uint8_t>& pdu_bytes);

    // ADR-0917, ADR-0921: a new RFSP index, or network time over the radio, for a connected UE.
    // False when it has no connection.
    // ADR-0976: what the UE may do over PC5, for its gNB. False: it is not connected.
    bool send_v2x(const std::string& supi, const amf::V2xForGnb& v2x);
    bool send_policy(const std::string& supi,
                     std::optional<long> rfsp,
                     const std::optional<amf::AccessTime>& time);

private:
    // Ends and forgets the connection of a UE that has another AMF-UE-NGAP-ID; mutex_ is held.
    void release_unless(const std::string& supi, std::uint32_t amf_ue_id);
    void used_downlink_count(Entry& entry);
    void forget(std::unordered_map<std::string, Entry>::iterator it);
    void reserve_downlink_counts(Entry& entry);

    Reserve reserve_;
    std::shared_ptr<IdlePhones> idle_;
    std::shared_ptr<UePolicyReports> reports_;
    std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
    std::unordered_map<std::string, std::uint32_t> new_registrations_; // by SUPI
};

// Blocks forever: binds SCTP on address:port, accepts gNB associations, and handles NGAP PDUs for
// each one -- making real SBI calls to AUSF (Stage 2/3) and, once registration completes, to PCF
// (Stage 5, storing the resulting PolicyAssociation in `ue_contexts`). amf_instance_id and
// nrf_base are needed to build those clients' own OAuth2Client. Call from a dedicated std::thread.
// `ue_contexts`/`ue_ngap_registry`/`ue_security_contexts` must outlive this call (it runs
// forever) -- same shared-by-reference-across-threads convention as main()'s other stores
// already use with the HTTP/2 server's route handlers.
//
// ue_security_contexts/amf_region_id/amf_set_id/amf_pointer: gap-closure (
// docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075) -- the real, persistent NAS security
// context store ServiceRequest needs, plus this AMF instance's own real, disclosed lab 5G-GUTI
// identity (see main.cpp's own kAmfRegionId/kAmfSetId/kAmfPointer comment), threaded through so
// RegistrationAccept can assign a real GUTI and a later ServiceRequest can be routed back here.
//
// amf_ue_id_index: gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0090) -- the real
// amf_ue_ngap_id -> tmsi cross-association index PathSwitchRequest needs, see
// amf_ue_id_index_store.hpp's own comment. Real, disclosed correction to this function's own
// pre-existing header comment above ("each NGAP association runs on its own dedicated thread"):
// found, while building this, to not match the real implementation -- this project's actual NGAP
// accept loop handles one association at a time, sequentially, on ITS OWN single thread (`while
// (true) { assoc = listener.accept(); handle_association(...); }`, no per-association
// std::thread spawn anywhere in this file); NgapUeRegistry's own cross-THREAD documentation
// still describes the real cross-thread handoff with the SBI HTTP/2 server thread correctly, just
// not a per-association thread on the NGAP side. Not fixed here (out of this ADR's own scope,
// and PathSwitchRequest's own design already accounts for the real sequential-not-concurrent
// behavior by reading persisted Redis state rather than live per-association memory).
// gnb_associations: gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0095/ADR-0096) --
// the real cross-association relay registry a genuine N2-based handover
// (HandoverRequired/.../HandoverNotify) needs. Real, disclosed change to this function's own
// accept loop alongside it: now one std::thread per accepted association (was strictly
// sequential, ADR-0031) so AMF can genuinely hold a source AND a target gNB association open at
// the same time -- see gnb_association_registry.hpp's own header comment.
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
                        EventExposureNotifier* event_notifier);

// ADR-0896: the UDM says that the UE is no longer this AMF's, for the registration it named with
// `registration_id`. The work goes on after this has returned.
enum class DeregistrationNoticeAnswer { Accepted, UnknownRegistration, NotRunning };
DeregistrationNoticeAnswer deregister_on_notice(const std::string& supi,
                                                const std::string& registration_id,
                                                const std::string& reason);
// ADR-0935: AMF CONFIGURATION UPDATE (TS 38.413 8.7.3, 9.2.6.4) with the PLMN Support List, for a
// gNB that is set up already.
std::vector<std::uint8_t> build_amf_configuration_update(const Nssai& supported_slices);

// ADR-0907: the owner of a slice wants the UE authenticated again for it, or takes the slice from
// it. The work goes on after this has returned. False: no such UE is registered here.
bool slice_notice(const std::string& supi, const SNssaiBytes& slice, bool revoked);
// The USS wants the drone authenticated again, sends it something, or takes its authorization back
// (TS 23.256 5.2.4.3 and 5.2.7). The work goes on after this has returned. False: there is no such
// UUAA here.
bool uuaa_notice(const std::string& supi, const uas::UavNotice& notice);
// ADR-0903: another AMF has the UE now, with all its PDU sessions but those still in its entry of
// the UeContextStore, which are released.
void registration_moved(const std::string& supi, const std::string& registration_id);

// Nsmf_PDUSession_ReleaseSMContext, one try (ADR-0962).
amf::SessionReleases::Answer send_sm_context_release(sbi_core::http2::Client& smf_client,
                                                     sbi_core::OAuth2Client& smf_oauth,
                                                     const std::string& sm_context_uri,
                                                     bool i_smf_only);

// The process's LI IRI-POI as published by run_ngap_lifecycle (nullptr when LI is disabled), for
// the NGAP handlers outside ngap_task.cpp that host an LI hook (ngap_handover.cpp's
// HandoverNotify, ADR-0440). Read-only after run_ngap_lifecycle entry.
LiPoi* li_poi();

// The process's Namf_EventExposure notifier (ADR-0651), published the same way as li_poi() for
// ngap_handover.cpp's HandoverNotify hook. Never nullptr once run_ngap_lifecycle has started.
EventExposureNotifier* event_notifier();

// ADR-0656: the paging store shared by the N1N2MessageTransfer route (which pages a CM-IDLE UE and
// stores its N1/N2 information) and the NGAP handlers (which record each registered UE's 5G-S-TMSI
// and last TAI, and deliver the stored information on the UE's Service Request). Set by main()
// before run_ngap_lifecycle starts; nullptr disables paging.
void set_paging_store(paging::PagingStore* store);

// ADR-0665: called on each InitialContextSetup outcome (true = RESPONSE, false = FAILURE). Set
// before the NGAP thread starts.
void set_initial_context_setup_hook(std::function<void(bool)> hook);
paging::PagingStore* paging_store();

} // namespace amf::ngap
