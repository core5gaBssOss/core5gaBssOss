#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <ngap_core/sctp_socket.hpp>
#include <optional>
#include <sbi_core/http2_client.hpp>
#include <sbi_core/oauth2_client.hpp>
#include <vector>

#include "amf_ue_id_index_store.hpp"
#include "gnb_association_registry.hpp"
#include "ngap_task.hpp"
#include "peer_endpoints.hpp"
#include "ue_context_store.hpp"
#include "ue_security_context_store.hpp"

extern "C" {
#include <InitiatingMessage.h>
}

// ADR-0095, ADR-0096, ADR-0882: a UE changes its gNB. Over N2 (TS 23.502 4.9.1.3) the AMF carries
// the preparation between the two gNBs; over Xn (4.9.1.2) the gNBs do that themselves and the
// target tells the AMF with a PATH SWITCH REQUEST.
//
// The UE is found by its AMF-UE-NGAP-ID in the stored contexts, never by what the association that
// brings the message knows: at the target the UE is new. Each function runs on the UE's queue
// (ADR-0877), so the steps of one UE come one after the other.
namespace amf::ngap {

struct HandoverServices {
    const PeerEndpoints& peers;
    sbi_core::http2::Client& smf_client;
    sbi_core::OAuth2Client& smf_oauth;
    amf::UeContextStore& ue_contexts;
    NgapUeRegistry& ue_ngap_registry;
    UeSecurityContextStore& ue_security_contexts;
    AmfUeIdIndexStore& amf_ue_id_index;
    GnbAssociationRegistry& gnb_associations;
    std::array<std::uint8_t, 3> plmn;
    std::uint8_t amf_region_id;
    std::uint16_t amf_set_id;
    std::uint8_t amf_pointer;
    // Runs work after a delay, on a thread of its own choice.
    std::function<void(std::chrono::milliseconds, std::function<void()>)> run_after;
};

// The UE as the target association knows it from now on.
struct ArrivedUe {
    std::uint64_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    std::uint32_t tmsi = 0;
    UeSecurityContext context;
};

// HANDOVER REQUIRED (TS 38.413 8.4.1), up to HANDOVER COMMAND or HANDOVER PREPARATION FAILURE.
void handle_handover_required(const HandoverServices& services,
                              ngap_core::SctpSocket& source_assoc,
                              const std::optional<std::vector<std::uint8_t>>& source_gnb_id,
                              const InitiatingMessage_t& msg);

// HANDOVER CANCEL (8.4.5) of a prepared handover. One that comes while the target gNB still has the
// HANDOVER REQUEST waits in the UE's queue until that is answered.
void handle_handover_cancel(const HandoverServices& services,
                            ngap_core::SctpSocket& source_assoc,
                            const InitiatingMessage_t& msg);

// HANDOVER NOTIFY (8.4.3). nullopt: the UE is not known, or has no handover.
std::optional<ArrivedUe> handle_handover_notify(const HandoverServices& services,
                                                ngap_core::SctpSocket& target_assoc,
                                                const InitiatingMessage_t& msg);

// PATH SWITCH REQUEST (8.4.4). nullopt: it failed, and the gNB has been told.
std::optional<ArrivedUe> handle_path_switch_request(const HandoverServices& services,
                                                    ngap_core::SctpSocket& target_assoc,
                                                    const InitiatingMessage_t& msg);

} // namespace amf::ngap
