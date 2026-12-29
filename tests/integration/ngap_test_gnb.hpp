#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// ADR-0264: a real gNB, for tests.
//
// Why this exists. Every NGAP procedure this project has built -- the whole N2 handover chain
// across ADR-0090/0095/0096/0248/0249/0258/0261 -- has been verified by construction and review,
// never end to end, because UERANSIM (ADR-0016, the vendored RAN simulator) implements NO handover
// procedure in its gNB at all: `HandoverRequired` appears in its generated ASN.1 and never once in
// `src/gnb/`. That is a gap in verification, not in the simulator's honesty, and it is why
// `SctpSocket::connect()` was added back at ADR-0090 for "a real hand-crafted NGAP test client"
// that was never committed. This is that client, committed.
//
// What it is: a real SCTP association to AMF's real N2 listener, carrying real Aligned-PER NGAP
// PDUs built with this project's own `ngap_core` codec and `ngap_generated` ASN.1 -- the same
// codec AMF itself uses. It is NOT a simulated or stubbed transport.
//
// Deliberate design choice: this header exposes no ASN.1 type. Tests deal in byte vectors and the
// small set of questions below, so a test including this does not pull the generated NGAP headers
// into its own translation unit, and the ASN.1 lifetime rules stay inside the .cpp where they can
// be got right once.

namespace nf_test {

class NgapTestGnb {
public:
    NgapTestGnb();
    ~NgapTestGnb();

    NgapTestGnb(const NgapTestGnb&) = delete;
    NgapTestGnb& operator=(const NgapTestGnb&) = delete;

    // Establishes the SCTP association. Retries because AMF's NGAP listener comes up on its own
    // thread after the process starts. Returns false if it never became connectable.
    bool connect(const std::string& address, std::uint16_t port, int max_attempts = 80);

    // Real NGSetupRequest carrying a real GlobalRANNodeID/globalGNB-ID (PLMNIdentity + a 32-bit
    // GNB-ID bit string), then awaits the response. Returns true only on a real NGSetupResponse.
    // `gnb_id` distinguishes source from target when a test runs two of these.
    // `tac`: ADR-0910, also with a Supported TA List of this one tracking area.
    // ADR-0933: the SD of its slice of SST 1, if any.
    std::optional<std::array<std::uint8_t, 3>> slice_sd;
    bool ng_setup(std::uint32_t gnb_id, std::optional<std::uint32_t> tac = std::nullopt);
    // ADR-0884: the same as an N3IWF (GlobalRANNodeID globalN3IWF-ID, 16 bits).
    bool ng_setup_as_n3iwf(std::uint16_t n3iwf_id);
    // The RAN-UE-NGAP-ID of a UE CONTEXT RELEASE COMMAND's UE NGAP ID pair, if it has one.
    static std::optional<std::uint32_t>
    release_command_ran_ue_id(const std::vector<std::uint8_t>& pdu_bytes);

    void send_raw(const std::vector<std::uint8_t>& pdu_bytes);

    // Blocking receive of one PDU. Empty vector means the peer closed the association.
    std::vector<std::uint8_t> receive_raw();

    // --- PDU builders. Each returns real PER bytes, or empty on an encode failure. ---

    // Mandatory IE set per HandoverRequiredIEs (specs/NGAP/ngap-17.9.asn): AMF-UE-NGAP-ID(10),
    // RAN-UE-NGAP-ID(85), HandoverType(29), Cause(15), TargetID(105),
    // PDUSessionResourceListHORqd(61), SourceToTarget-TransparentContainer(101). `target_gnb_id`
    // names the gNB this handover is towards, in the same GlobalGNB-ID form ng_setup registers.
    std::vector<std::uint8_t> build_handover_required(std::uint64_t amf_ue_id,
                                                      std::uint32_t ran_ue_id,
                                                      std::uint32_t target_gnb_id,
                                                      std::uint8_t pdu_session_id,
                                                      bool direct_path = false);

    // Mandatory IE set per HandoverCancelIEs: AMF-UE-NGAP-ID(10), RAN-UE-NGAP-ID(85), Cause(15).
    std::vector<std::uint8_t> build_handover_cancel(std::uint64_t amf_ue_id,
                                                    std::uint32_t ran_ue_id);

    // --- Target-gNB side of the relay (ADR-0269). ---

    // What a target gNB needs out of the HandoverRequest AMF sends it: the AMF-UE-NGAP-ID it must
    // echo, and the PDU sessions AMF actually managed to prepare. Both are read from the real
    // message rather than assumed, so an acknowledge always answers about the sessions AMF asked
    // for -- AMF SKIPS any session SMF could not answer for (ADR-0258), so the list is a real
    // answer to a real question, not a constant.
    struct HandoverRequestInfo {
        std::uint64_t amf_ue_id = 0;
        std::vector<std::uint8_t> pdu_session_ids;
        // ADR-0882: the Security Context's {NH, NCC}; -1 without one.
        long ncc = -1;
        std::vector<std::uint8_t> nh;
    };
    static bool parse_handover_request(const std::vector<std::uint8_t>& pdu_bytes,
                                       HandoverRequestInfo& out);

    // Real HandoverRequestAcknowledge (TS 38.413 §9.2.3.2). Mandatory IE set per
    // HandoverRequestAcknowledgeIEs: AMF-UE-NGAP-ID(10), RAN-UE-NGAP-ID(85),
    // PDUSessionResourceAdmittedList(53), TargetToSource-TransparentContainer(106).
    //
    // `ran_ue_id` is the TARGET's own newly allocated RAN-UE-NGAP-ID, not the source's -- the
    // target gNB assigns it, which is the whole reason the IE is in this message.
    //
    // Each admitted session carries a REAL PER-encoded HandoverRequestAcknowledgeTransfer (the
    // target's own DL N3 tunnel plus the QoS flows it accepted), not an opaque marker: the ASN.1
    // makes it `OCTET STRING (CONTAINING HandoverRequestAcknowledgeTransfer)`, a structure with a
    // real consumer, unlike the transparent containers which are opaque by design.
    std::vector<std::uint8_t>
    build_handover_request_acknowledge(std::uint64_t amf_ue_id,
                                       std::uint32_t ran_ue_id,
                                       const std::vector<std::uint8_t>& pdu_session_ids,
                                       bool takes_forwarded = false);

    // ADR-0882: the tunnels this target gNB gives in that message.
    static constexpr std::uint32_t kTargetDlTeid = 0x0000BEEF;
    static constexpr std::uint32_t kTargetForwardingTeid = 0x0000F0F0;
    static constexpr std::array<std::uint8_t, 4> kTargetIpv4{127, 0, 0, 22};

    // The DL Forwarding UP TNL Information TEID of the first session in a HANDOVER COMMAND.
    static std::optional<std::uint32_t>
    handover_command_forwarding_teid(const std::vector<std::uint8_t>& pdu_bytes);

    // PATH SWITCH REQUEST (TS 38.413 9.2.3.8) for one session, and its acknowledge (9.2.3.9).
    static std::vector<std::uint8_t>
    build_path_switch_request(std::uint64_t amf_ue_id,
                              std::uint32_t ran_ue_id,
                              std::uint8_t pdu_session_id,
                              std::uint32_t dl_teid,
                              const std::array<std::uint8_t, 4>& dl_ipv4);
    struct PathSwitchAcknowledgeInfo {
        std::uint32_t ran_ue_id = 0;
        long ncc = -1;
        std::vector<std::uint8_t> nh;
        std::vector<std::uint8_t> switched;
        std::uint32_t ul_teid = 0; // the UPF's, of the first session
    };
    static std::optional<PathSwitchAcknowledgeInfo>
    parse_path_switch_acknowledge(const std::vector<std::uint8_t>& pdu_bytes);

    // Pulls the PDU session IDs out of a HandoverCommand's PDUSessionResourceHandoverList. That
    // IE is OPTIONAL in the ASN.1 and AMF only fills it for sessions SMF confirmed it had really
    // switched to the target's downlink tunnel (ADR-0270) -- so an empty result is the real
    // signal that no session's downlink moved, not a parse failure. Returns false only if the PDU
    // is not a HandoverCommand at all.
    static bool parse_handover_command(const std::vector<std::uint8_t>& pdu_bytes,
                                       std::vector<std::uint8_t>& switched_pdu_session_ids);

    // Real HandoverFailure (TS 38.413 §9.2.3.3) -- the target gNB REJECTING a handover it cannot
    // admit. Mandatory IE set per HandoverFailureIEs: AMF-UE-NGAP-ID(10), Cause(15). AMF relays
    // that cause to the source gNB inside its own HandoverPreparationFailure, so the cause a test
    // sends here is the one it should see come back out.
    std::vector<std::uint8_t> build_handover_failure(std::uint64_t amf_ue_id);

    // The radioNetwork Cause build_handover_failure sends, so a test can assert AMF relayed the
    // TARGET's cause rather than substituting one of its own. Value read from the generated
    // enum (CauseRadioNetwork_no_radio_resources_available_in_target_cell = 13), not remembered.
    static constexpr long kCauseRadioNoResourcesInTargetCell = 13;
    // ADR-0755: CauseRadioNetwork radio-connection-with-ue-lost (index 21 in ngap-17.9.asn), the
    // cause a gNB gives for a radio link failure.
    static constexpr long kCauseRadioConnectionWithUeLost = 21;

    // Pulls the Cause out of a HandoverPreparationFailure. Returns false if the PDU is not one,
    // or carries no Cause.
    static bool parse_handover_preparation_failure_cause(const std::vector<std::uint8_t>& pdu_bytes,
                                                         long& radio_network_cause);

    // Real HandoverNotify (TS 38.413 §9.2.3.5) -- what the TARGET gNB sends once the UE has
    // actually arrived on it, opening the execution phase (TS 23.502 §4.9.1.3.3). Mandatory IE
    // set per HandoverNotifyIEs: AMF-UE-NGAP-ID(10), RAN-UE-NGAP-ID(85),
    // UserLocationInformation(121). `ran_ue_id` is the target's own, the one it allocated in its
    // HandoverRequestAcknowledge.
    // `nr_cell_id` is the NR cell the UE arrived in (the UserLocationInformation's NCGI); default 1
    // is the same fixed cell every other message from this driver reports.
    std::vector<std::uint8_t> build_handover_notify(std::uint64_t amf_ue_id,
                                                    std::uint32_t ran_ue_id,
                                                    std::uint64_t nr_cell_id = 1);

    // --- UE-associated signalling (ADR-0265), for procedures that need a registered UE. ---

    // Real InitialUEMessage carrying `nas_pdu`: id-RAN-UE-NGAP-ID(85), id-NAS-PDU(38), plus the
    // mandatory UserLocationInformation, in the tracking area `area`, and RRCEstablishmentCause.
    std::vector<std::uint8_t> build_initial_ue_message(std::uint32_t ran_ue_id,
                                                       const std::vector<std::uint8_t>& nas_pdu,
                                                       std::uint8_t area = 1);

    // What the phone is, for its next InitialUEMessage: id-RedCapIndication(333),
    // id-ERedCapIndication(427) or 0 for neither.
    long reduced_capability_ie = 0;

    // Real UplinkNASTransport: id-AMF-UE-NGAP-ID(10), id-RAN-UE-NGAP-ID(85), id-NAS-PDU(38),
    // plus UserLocationInformation.
    std::vector<std::uint8_t> build_uplink_nas_transport(std::uint64_t amf_ue_id,
                                                         std::uint32_t ran_ue_id,
                                                         const std::vector<std::uint8_t>& nas_pdu);

    // Pulls the NAS-PDU and the AMF-UE-NGAP-ID out of a DownlinkNASTransport. Returns false if
    // the PDU is not one, or is missing either IE.
    //
    // ADR-0643: also accepts a PDUSessionResourceSetupRequest (TS 23.502 4.3.2.2.1 step 12, sent
    // instead of DownlinkNASTransport when the SMF supplied N2 SM information) and returns its
    // first list item's PDU Session NAS-PDU, with from_pdu_session_resource_setup set.
    //
    // ADR-0665: also accepts an InitialContextSetupRequest (TS 38.413 9.2.2.1, which carries the
    // Registration Accept) and returns its NAS-PDU, with from_initial_context_setup set.
    struct DownlinkNas {
        std::uint64_t amf_ue_id = 0;
        std::vector<std::uint8_t> nas_pdu;
        bool from_pdu_session_resource_setup = false;
        bool from_initial_context_setup = false;
    };
    static bool extract_downlink_nas(const std::vector<std::uint8_t>& pdu_bytes, DownlinkNas& out);

    // ADR-0935: the SSTs in the PLMN Support List of an AMF CONFIGURATION UPDATE (9.2.6.4); nullopt
    // for another message. And its acknowledge (9.2.6.5).
    static std::optional<std::vector<std::uint8_t>>
    ssts_of_amf_configuration_update(const std::vector<std::uint8_t>& pdu_bytes);
    static std::vector<std::uint8_t> build_amf_configuration_update_acknowledge();

    // ADR-0665: INITIAL CONTEXT SETUP REQUEST (TS 38.413 9.2.2.1). Returns false if the PDU is
    // not one, or misses a mandatory IE (AMF/RAN UE NGAP IDs, GUAMI, Allowed NSSAI, UE Security
    // Capabilities, Security Key). Decoded here independently of the AMF's encoder.
    struct InitialContextSetupRequestInfo {
        std::uint64_t amf_ue_id = 0;
        std::uint32_t ran_ue_id = 0;
        std::vector<std::uint8_t> plmn;
        std::vector<std::uint8_t> amf_region_id; // BIT STRING bytes, as on the wire
        std::vector<std::uint8_t> amf_set_id;
        std::vector<std::uint8_t> amf_pointer;
        std::uint8_t sst = 0;
        std::optional<std::array<std::uint8_t, 3>> sd;
        std::vector<std::uint8_t> nr_encryption;
        std::vector<std::uint8_t> nr_integrity;
        std::vector<std::uint8_t> eutra_encryption;
        std::vector<std::uint8_t> eutra_integrity;
        std::vector<std::uint8_t> security_key;
        std::vector<std::uint8_t> nas_pdu; // empty when absent
        std::string old_amf;               // ADR-0933
        bool has_ue_ambr = false;
        std::optional<long> rfsp;        // ADR-0917
        std::optional<long> time_budget; // ADR-0921, as time_of_context_modification
        bool has_pdu_session_list = false;
        // ADR-0755: the PDU Session Resource Setup Request List items (id 71).
        struct PduSession {
            std::uint8_t pdu_session_id = 0;
            std::uint8_t sst = 0;
            std::optional<std::array<std::uint8_t, 3>> sd;
            bool has_nas_pdu = false;
            std::vector<std::uint8_t> setup_request_transfer;
        };
        std::vector<PduSession> pdu_sessions;
    };
    static bool parse_initial_context_setup_request(const std::vector<std::uint8_t>& pdu_bytes,
                                                    InitialContextSetupRequestInfo& out);
    // ADR-0917: the RFSP index of a UE CONTEXT MODIFICATION REQUEST for these two IDs; nullopt for
    // another message. And its answer.
    static std::optional<long> rfsp_of_context_modification(const std::vector<std::uint8_t>& pdu,
                                                            std::uint64_t amf_ue_id,
                                                            std::uint32_t ran_ue_id);
    // ADR-0921: its Time Synchronisation Assistance Information: the error budget in ns, 0 for
    // "disabled".
    static std::optional<long> time_of_context_modification(const std::vector<std::uint8_t>& pdu,
                                                            std::uint64_t amf_ue_id,
                                                            std::uint32_t ran_ue_id);
    static std::vector<std::uint8_t> build_context_modification_response(std::uint64_t amf_ue_id,
                                                                         std::uint32_t ran_ue_id);
    // ADR-0665: INITIAL CONTEXT SETUP RESPONSE (9.2.2.2), the two mandatory IDs; ADR-0755: with
    // a PDU Session Resource Setup Response List (id 72) and Failed to Setup List (id 55) when
    // given (PDU session ID, transfer). And INITIAL CONTEXT SETUP FAILURE (9.2.2.3) with a
    // radioNetwork Cause value.
    using PduSessionTransfer = std::pair<std::uint8_t, std::vector<std::uint8_t>>;
    static std::vector<std::uint8_t>
    build_initial_context_setup_response(std::uint64_t amf_ue_id,
                                         std::uint32_t ran_ue_id,
                                         const std::vector<PduSessionTransfer>& setup = {},
                                         const std::vector<PduSessionTransfer>& failed = {});
    static std::vector<std::uint8_t> build_initial_context_setup_failure(std::uint64_t amf_ue_id,
                                                                         std::uint32_t ran_ue_id,
                                                                         long radio_network_cause);

    // ADR-0643: PDU SESSION RESOURCE SETUP REQUEST (TS 38.413 9.2.1.1), the first item of its
    // PDU Session Resource Setup Request List. Returns false if the PDU is not one, or misses a
    // mandatory IE.
    struct PduSessionResourceSetupRequestInfo {
        std::uint64_t amf_ue_id = 0;
        std::uint32_t ran_ue_id = 0;
        long pdu_session_id = -1;
        std::uint8_t sst = 0;
        std::optional<std::array<std::uint8_t, 3>> sd;
        std::vector<std::uint8_t> pdu_session_nas_pdu;
        std::vector<std::uint8_t> setup_request_transfer;
    };
    static bool parse_pdu_session_resource_setup_request(const std::vector<std::uint8_t>& pdu_bytes,
                                                         PduSessionResourceSetupRequestInfo& out);

    // ADR-0643: the parts of the SMF's PDU Session Resource Setup Request Transfer (9.3.4.1) a
    // gNB acts on: UL NG-U UP TNL Information (the UPF's N3 F-TEID) and the first QoS flow's QFI.
    // Returns false if the bytes do not decode or either IE is missing.
    struct SetupRequestTransferInfo {
        std::uint32_t ul_teid = 0;
        std::array<std::uint8_t, 4> ul_ipv4{};
        long qfi = -1;
    };
    static bool parse_setup_request_transfer(const std::vector<std::uint8_t>& transfer,
                                             SetupRequestTransferInfo& out);

    // ADR-0643: a PDU Session Resource Setup Response Transfer (9.3.4.2) with the mandatory DL QoS
    // Flow per TNL Information: this gNB's N3 F-TEID and one associated QoS flow.
    static std::vector<std::uint8_t> encode_setup_response_transfer(
        std::uint32_t dl_teid, const std::array<std::uint8_t, 4>& dl_ipv4, long qfi);

    // ADR-0643: PDU SESSION RESOURCE SETUP RESPONSE (9.2.1.2, step 14) with one item in the
    // PDU Session Resource Setup Response List.
    std::vector<std::uint8_t>
    build_pdu_session_resource_setup_response(std::uint64_t amf_ue_id,
                                              std::uint32_t ran_ue_id,
                                              long pdu_session_id,
                                              const std::vector<std::uint8_t>& response_transfer);

    // ADR-0393: real UEContextReleaseComplete (TS 38.413 §9.2.1.11), the gNB's own confirmation of
    // a UEContextReleaseCommand -- needed for the Deregistration test, which drives a real
    // AMF-INITIATED release for the first time (every earlier NGAP test that reaches
    // UEContextReleaseCommand never sent a Complete back, so handle_ue_context_release_complete
    // and its ADR-0393 cleanup were never exercised end to end). Mandatory IE set per
    // UEContextReleaseComplete-IEs: AMF-UE-NGAP-ID(10), RAN-UE-NGAP-ID(85) -- both mandatory,
    // everything else in the real IE set is optional and not sent here.
    // ADR-0755: UE CONTEXT RELEASE REQUEST (TS 38.413 9.2.2.4) with a radioNetwork Cause, as a
    // gNB sends it after a radio link failure.
    static std::vector<std::uint8_t> build_ue_context_release_request(std::uint64_t amf_ue_id,
                                                                      std::uint32_t ran_ue_id,
                                                                      long radio_network_cause);
    std::vector<std::uint8_t> build_ue_context_release_complete(std::uint64_t amf_ue_id,
                                                                std::uint32_t ran_ue_id);

    // ADR-0393: pulls the NAS Cause value out of a received UEContextReleaseCommand -- lets a
    // test distinguish the two real causes this AMF now sends (CauseNas_normal_release=0 for the
    // pre-existing RAN-initiated round trip, CauseNas_deregister=2 for the new AMF-INITIATED one)
    // rather than only checking that some UEContextReleaseCommand arrived. Returns false if the
    // PDU is not one, or its Cause is not the nas group.
    static bool
    parse_ue_context_release_command_nas_cause(const std::vector<std::uint8_t>& pdu_bytes,
                                               long& nas_cause);

    // --- Questions a test can ask about a received PDU, without touching ASN.1 itself. ---

    enum class Outcome { Initiating, Successful, Unsuccessful, Undecodable };

    struct PduSummary {
        Outcome outcome = Outcome::Undecodable;
        long procedure_code = -1;
    };

    static PduSummary summarize(const std::vector<std::uint8_t>& pdu_bytes);

    // NGAP procedure codes, read from specs/NGAP/ngap-17.9.asn rather than remembered.
    static constexpr long kProcDownlinkNasTransport = 4;
    static constexpr long kProcHandoverCancel = 10;
    static constexpr long kProcHandoverNotification = 11;
    static constexpr long kProcHandoverPreparation = 12;
    static constexpr long kProcPathSwitchRequest = 25; // id-PathSwitchRequest
    static constexpr long kProcHandoverResourceAllocation = 13;
    static constexpr long kProcInitialContextSetup = 14;
    static constexpr long kProcInitialUeMessage = 15;
    static constexpr long kProcNgSetup = 21;
    static constexpr long kProcPduSessionResourceSetup = 29;
    static constexpr long kProcUeContextRelease = 41;
    static constexpr long kProcUplinkNasTransport = 46;

private:
    struct Impl;
    Impl* impl_;
};

} // namespace nf_test
