#pragma once

// ADR-0745 phase 2: the AMF's N2 relay of a network-requested PDU session modification (TS 23.502
// V19.9.0 4.3.3.2 steps 3b-4 and 5-6). The SMF's Namf_Communication_N1N2MessageTransfer carries
// the PDU SESSION MODIFICATION COMMAND (N1) and the PDU Session Resource Modify Request Transfer
// (N2, ngapIeType PDU_RES_MOD_REQ); the AMF sends them to the gNB in one PDU SESSION RESOURCE
// MODIFY REQUEST (TS 38.413 V19.4.0 8.2.3, 9.2.1.5), the NAS-PDU inside the session's item. The
// gNB's PDU SESSION RESOURCE MODIFY RESPONSE (9.2.1.6) goes back to the SMF as
// Nsmf_PDUSession_UpdateSMContext with n2SmInfoType PDU_RES_MOD_RSP (step 6), or
// PDU_RES_MOD_FAIL for a session in the Failed to Modify list.
//
// specs/NGAP/ngap-17.9.asn: id-PDUSessionResourceModify ProcedureCode ::= 26; ProtocolIE-IDs
// id-AMF-UE-NGAP-ID 10, id-RAN-UE-NGAP-ID 85, id-PDUSessionResourceModifyListModReq 64,
// id-PDUSessionResourceModifyListModRes 65, id-PDUSessionResourceFailedToModifyListModRes 54.
// Not sent: RAN Paging Priority (optional). Not read from the response: User Location
// Information and Criticality Diagnostics (optional).

#include <cstdint>
#include <optional>
#include <vector>

namespace amf::ngap {

struct ModifyRequestInput {
    std::uint32_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    std::uint8_t pdu_session_id = 0;
    std::vector<std::uint8_t> nas_pdu; // the N1 PDU SESSION MODIFICATION COMMAND, may be empty
    std::vector<std::uint8_t> modify_request_transfer;
};

std::vector<std::uint8_t> encode_modify_request(const ModifyRequestInput& in);

struct ModifyResponseItem {
    long pdu_session_id = 0;
    std::vector<std::uint8_t> transfer;
};

struct ModifyResponse {
    long amf_ue_id = -1;
    long ran_ue_id = -1;
    std::vector<ModifyResponseItem> modified; // PDU Session Resource Modify Response List
    std::vector<ModifyResponseItem> failed;   // PDU Session Resource Failed to Modify List
};

std::optional<ModifyResponse> decode_modify_response(const std::vector<std::uint8_t>& pdu_bytes);

} // namespace amf::ngap
