#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "initial_context_setup.hpp"
#include "nssai.hpp"
#include "pdu_session_resource_setup.hpp"
#include "ue_security_context_store.hpp"

struct InitiatingMessage;

// ADR-0882: the NGAP messages of a change of gNB (TS 38.413 9.2.3), between bytes and plain
// structures. What the AMF only passes on (Cause, Handover Type, the transparent containers, the
// SMF's and gNBs' transfers) stays the encoded bytes it came in.
namespace amf::ngap {

using Bytes = std::vector<std::uint8_t>;
using SessionTransfer = SetupResponseItem; // a PDU session ID with its transfer

// The Cause (9.3.1.2), encoded: a value of CauseRadioNetwork, or "semantic error" (protocol).
Bytes radio_network_cause(long value);
Bytes protocol_semantic_error();
Bytes nas_normal_release();

struct HandoverRequired { // 9.2.3.1
    std::uint64_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    Bytes type;
    Bytes cause;
    Bytes target_gnb_id; // Global gNB ID, encoded; empty when the target is no gNB
    std::vector<SessionTransfer> sessions;
    Bytes source_to_target;
};
std::optional<HandoverRequired> parse_handover_required(const InitiatingMessage& msg);

struct HandoverRequest { // 9.2.3.4
    std::uint64_t amf_ue_id = 0;
    Bytes type;
    Bytes cause;
    std::optional<UeSecurityCapabilityBits> security_capabilities;
    AsKeys keys;
    struct Session {
        long pdu_session_id = 0;
        SNssaiBytes s_nssai;
        Bytes transfer;
    };
    std::vector<Session> sessions;
    Nssai allowed_nssai;
    std::array<std::uint8_t, 3> plmn{};
    std::uint8_t amf_region_id = 0;
    std::uint16_t amf_set_id = 0;
    std::uint8_t amf_pointer = 0;
    Bytes source_to_target;
    std::optional<AccessTime> time; // ADR-0921
    V2xForGnb v2x;                  // ADR-0976
};
Bytes encode_handover_request(const HandoverRequest& in);

// HANDOVER REQUEST ACKNOWLEDGE (9.2.3.5) or HANDOVER FAILURE (9.2.3.6).
struct HandoverReply {
    std::uint64_t amf_ue_id = 0;
    bool accepted = false;
    Bytes cause; // of a failure
    std::uint32_t ran_ue_id = 0;
    std::vector<SessionTransfer> admitted;
    std::vector<SessionTransfer> failed;
    Bytes target_to_source;
};
std::optional<HandoverReply> parse_handover_reply(const Bytes& pdu);

struct HandoverCommand { // 9.2.3.2
    std::uint64_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    Bytes type;
    std::vector<SessionTransfer> sessions;
    std::vector<SessionTransfer> to_release;
    Bytes target_to_source;
};
Bytes encode_handover_command(const HandoverCommand& in);
Bytes encode_handover_preparation_failure(std::uint64_t amf_ue_id,
                                          std::uint32_t ran_ue_id,
                                          const Bytes& cause);

struct UeIds {
    std::uint64_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
};
std::optional<UeIds> parse_handover_notify(const InitiatingMessage& msg);
std::optional<UeIds> parse_handover_cancel(const InitiatingMessage& msg);
Bytes encode_handover_cancel_acknowledge(const UeIds& ue);

struct PathSwitchRequest { // 9.2.3.8
    std::uint64_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    UeSecurityCapabilityBits security_capabilities;
    std::vector<SessionTransfer> sessions;
    std::vector<SessionTransfer> failed;
};
std::optional<PathSwitchRequest> parse_path_switch_request(const InitiatingMessage& msg);

struct PathSwitchAcknowledge { // 9.2.3.9
    UeIds ue;
    // Sent when the gNB's differ from the UE's (TS 33.501 6.7.3.1).
    std::optional<UeSecurityCapabilityBits> security_capabilities;
    AsKeys keys;
    std::vector<SessionTransfer> switched;
    std::vector<SessionTransfer> released;
    Nssai allowed_nssai;
    std::optional<AccessTime> time; // ADR-0921
    V2xForGnb v2x;                  // ADR-0976
};
Bytes encode_path_switch_acknowledge(const PathSwitchAcknowledge& in);
Bytes encode_path_switch_failure(const UeIds& ue, const std::vector<SessionTransfer>& released);

// Transfers with nothing but a Cause: PATH SWITCH REQUEST UNSUCCESSFUL (9.3.4.20) and HANDOVER
// PREPARATION UNSUCCESSFUL (9.3.4.18).
Bytes path_switch_unsuccessful_transfer(long radio_network_cause);
Bytes handover_preparation_unsuccessful_transfer(long radio_network_cause);

// ERROR INDICATION (9.2.6.13) for a RAN-UE-NGAP-ID whose UE the AMF does not know.
Bytes encode_error_indication_unknown_ue(std::uint32_t ran_ue_id);

// UE CONTEXT RELEASE COMMAND (9.2.2.5). With the RAN-UE-NGAP-ID it names one of the two contexts a
// UE has during a handover.
Bytes encode_ue_context_release(std::uint64_t amf_ue_id,
                                std::optional<std::uint32_t> ran_ue_id,
                                const Bytes& cause);

} // namespace amf::ngap
