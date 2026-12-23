#pragma once

// ADR-0872: the AMF's N2 relay of a PDU session release (TS 23.502 4.3.4.2 steps 3 to 7): the
// PDU SESSION RESOURCE RELEASE COMMAND (TS 38.413 8.2.2, 9.2.1.3) with the PDU SESSION RELEASE
// COMMAND for the UE, and the gNB's PDU SESSION RESOURCE RELEASE RESPONSE (9.2.1.4).
//
// specs/NGAP/ngap-17.9.asn: id-PDUSessionResourceRelease ProcedureCode ::= 28; ProtocolIE-IDs
// id-AMF-UE-NGAP-ID 10, id-RAN-UE-NGAP-ID 85, id-NAS-PDU 38,
// id-PDUSessionResourceToReleaseListRelCmd 79, id-PDUSessionResourceReleasedListRelRes 70.
// Not sent: RAN Paging Priority. Not read: User Location Information, Criticality Diagnostics.

#include <cstdint>
#include <optional>
#include <vector>

namespace amf::ngap {

struct ReleaseCommandInput {
    std::uint32_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    std::uint8_t pdu_session_id = 0;
    std::vector<std::uint8_t> nas_pdu; // may be empty
    std::vector<std::uint8_t> release_command_transfer;
};

std::vector<std::uint8_t> encode_release_command(const ReleaseCommandInput& in);

// A PDU Session Resource Release Command Transfer with the cause "normal release", for a session
// the AMF ends by itself.
std::vector<std::uint8_t> normal_release_transfer();

struct ReleaseResponse {
    struct Item {
        long pdu_session_id = 0;
        std::vector<std::uint8_t> transfer;
    };
    long amf_ue_id = -1;
    long ran_ue_id = -1;
    std::vector<Item> released;
};

std::optional<ReleaseResponse> decode_release_response(const std::vector<std::uint8_t>& pdu_bytes);

} // namespace amf::ngap
