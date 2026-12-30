#include "ngap_test_gnb.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/sctp_socket.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <AMFName.h>
#include <AllowedNSSAI-Item.h>
#include <AllowedNSSAI.h>
#include <AssociatedQosFlowItem.h>
#include <AssociatedQosFlowList.h>
#include <BroadcastPLMNItem.h>
#include <BroadcastPLMNList.h>
#include <Cause.h>
#include <DownlinkNASTransport.h>
#include <GNB-ID.h>
#include <GTPTunnel.h>
#include <GUAMI.h>
#include <GlobalGNB-ID.h>
#include <GlobalN3IWF-ID.h>
#include <GlobalRANNodeID.h>
#include <HandoverCancel.h>
#include <HandoverCommand.h>
#include <HandoverCommandTransfer.h>
#include <HandoverFailure.h>
#include <HandoverNotify.h>
#include <HandoverPreparationFailure.h>
#include <HandoverRequest.h>
#include <HandoverRequestAcknowledge.h>
#include <HandoverRequestAcknowledgeTransfer.h>
#include <HandoverRequired.h>
#include <HandoverRequiredTransfer.h>
#include <HandoverType.h>
#include <IndexToRFSP.h>
#include <InitialContextSetupFailure.h>
#include <InitialContextSetupRequest.h>
#include <InitialContextSetupResponse.h>
#include <InitialUEMessage.h>
#include <InitiatingMessage.h>
#include <N3IWF-ID.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <NGSetupRequest.h>
#include <NR-CGI.h>
#include <PDUSessionResourceAdmittedItem.h>
#include <PDUSessionResourceAdmittedList.h>
#include <PDUSessionResourceFailedToSetupItemCxtRes.h>
#include <PDUSessionResourceFailedToSetupListCxtRes.h>
#include <PDUSessionResourceHandoverItem.h>
#include <PDUSessionResourceHandoverList.h>
#include <PDUSessionResourceItemHORqd.h>
#include <PDUSessionResourceListHORqd.h>
#include <PDUSessionResourceSetupItemCxtReq.h>
#include <PDUSessionResourceSetupItemCxtRes.h>
#include <PDUSessionResourceSetupItemHOReq.h>
#include <PDUSessionResourceSetupItemSUReq.h>
#include <PDUSessionResourceSetupItemSURes.h>
#include <PDUSessionResourceSetupListCxtReq.h>
#include <PDUSessionResourceSetupListCxtRes.h>
#include <PDUSessionResourceSetupListHOReq.h>
#include <PDUSessionResourceSetupListSUReq.h>
#include <PDUSessionResourceSetupListSURes.h>
#include <PDUSessionResourceSetupRequest.h>
#include <PDUSessionResourceSetupRequestTransfer.h>
#include <PDUSessionResourceSetupResponse.h>
#include <PDUSessionResourceSetupResponseTransfer.h>
#include <PDUSessionResourceSwitchedItem.h>
#include <PDUSessionResourceSwitchedList.h>
#include <PDUSessionResourceToBeSwitchedDLItem.h>
#include <PDUSessionResourceToBeSwitchedDLList.h>
#include <PLMNIdentity.h>
#include <PLMNSupportItem.h>
#include <PLMNSupportList.h>
#include <PathSwitchRequest.h>
#include <PathSwitchRequestAcknowledgeTransfer.h>
#include <PathSwitchRequestTransfer.h>
#include <QosFlowAcceptedItem.h>
#include <QosFlowAcceptedList.h>
#include <QosFlowItemWithDataForwarding.h>
#include <QosFlowListWithDataForwarding.h>
#include <QosFlowPerTNLInformation.h>
#include <QosFlowSetupRequestItem.h>
#include <QosFlowSetupRequestList.h>
#include <RAN-UE-NGAP-ID.h>
#include <RRCEstablishmentCause.h>
#include <RedCapIndication.h>
#include <S-NSSAI.h>
#include <SecurityContext.h>
#include <SecurityKey.h>
#include <SliceSupportItem.h>
#include <SliceSupportList.h>
#include <SourceToTarget-TransparentContainer.h>
#include <SuccessfulOutcome.h>
#include <SupportedTAItem.h>
#include <SupportedTAList.h>
#include <TAI.h>
#include <TargetID.h>
#include <TargetRANNodeID.h>
#include <TargetToSource-TransparentContainer.h>
#include <TimeSyncAssistanceInfo.h>
#include <UE-NGAP-ID-pair.h>
#include <UE-NGAP-IDs.h>
#include <UEContextModificationRequest.h>
#include <UEContextModificationResponse.h>
#include <UEContextReleaseCommand.h>
#include <UEContextReleaseComplete.h>
#include <UEContextReleaseRequest.h>
#include <UESecurityCapabilities.h>
#include <UPTransportLayerInformation.h>
#include <UnsuccessfulOutcome.h>
#include <UplinkNASTransport.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationNR.h>
}

namespace nf_test {

namespace {

// This lab's fixed test PLMN, matching nfs/amf/src/ngap_task.cpp's own kMcc/kMnc exactly. A gNB
// whose PLMN did not match would still get an NGSetupResponse (AMF logs and continues), but its
// GlobalGNB-ID key would differ from the one a HandoverRequired's TargetID resolves to, and the
// relay would silently never find the target -- so this must agree, not merely be plausible.
constexpr const char* kMcc = "999";
constexpr const char* kMnc = "70";
constexpr std::size_t kGnbIdBits = 32;

OCTET_STRING_t make_octet_string(const std::uint8_t* data, std::size_t len) {
    OCTET_STRING_t s{};
    s.buf = static_cast<std::uint8_t*>(std::malloc(len));
    s.size = static_cast<int>(len);
    std::memcpy(s.buf, data, len);
    return s;
}

// PLMN identity per TS 24.008/38.413 -- half-octet BCD, filler 0xF for a 2-digit MNC's third
// digit. Mirrors AMF's own encode_plmn_identity; the two must produce identical bytes or the
// GlobalGNB-ID registry key will not match.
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

BIT_STRING_t make_bit_string_from_uint(unsigned long value, std::size_t bits) {
    const std::size_t bytes = (bits + 7) / 8;
    BIT_STRING_t s{};
    s.buf = static_cast<std::uint8_t*>(std::calloc(bytes, 1));
    s.size = static_cast<int>(bytes);
    s.bits_unused = static_cast<int>(bytes * 8 - bits);
    const unsigned long shifted = value << s.bits_unused;
    for (std::size_t i = 0; i < bytes; ++i) {
        s.buf[bytes - 1 - i] = static_cast<std::uint8_t>((shifted >> (8 * i)) & 0xFF);
    }
    return s;
}

// Fills a real GlobalGNB-ID (PLMNIdentity + gNB-ID bit string) -- the identity AMF re-encodes and
// uses as its GnbAssociationRegistry key.
void fill_global_gnb_id(GlobalGNB_ID_t& out, std::uint32_t gnb_id) {
    std::uint8_t plmn[3];
    encode_plmn_identity(kMcc, kMnc, plmn);
    out.pLMNIdentity = make_octet_string(plmn, 3);
    auto& gnb_id_choice = ::ngap::ensure(out.gNB_ID);
    gnb_id_choice.present = GNB_ID_PR_gNB_ID;
    gnb_id_choice.choice.gNB_ID = make_bit_string_from_uint(gnb_id, kGnbIdBits);
}

} // namespace

struct NgapTestGnb::Impl {
    ngap_core::SctpSocket socket;
    // frees the contents of `ran_node_id`
    bool ng_setup(GlobalRANNodeID_t& ran_node_id,
                  std::optional<std::uint32_t> tac = std::nullopt,
                  const std::optional<std::array<std::uint8_t, 3>>& slice_sd = std::nullopt);
};

NgapTestGnb::NgapTestGnb() : impl_(new Impl()) {}
NgapTestGnb::~NgapTestGnb() {
    delete impl_;
}

bool NgapTestGnb::connect(const std::string& address, std::uint16_t port, int max_attempts) {
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        try {
            impl_->socket.connect(address, port);
            // Every receive in these tests is bounded, so a peer that never answers fails the
            // test with its own assertion message instead of hanging until the CI job is killed
            // -- a hang there is indistinguishable from the runner dying mid-job. Generous
            // relative to what the exchanges actually take (the widest, the PDU session round
            // trip through SMF and PCF, is ~250ms locally): this is a deadlock guard, not a
            // performance assertion.
            impl_->socket.set_receive_timeout(std::chrono::seconds(30));
            return true;
        } catch (const std::exception&) {
            // AMF's NGAP listener starts on its own thread after the process does; retry.
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    return false;
}

bool NgapTestGnb::ng_setup(std::uint32_t gnb_id, std::optional<std::uint32_t> tac) {
    GlobalRANNodeID_t ran_node_id{};
    ran_node_id.present = GlobalRANNodeID_PR_globalGNB_ID;
    ran_node_id.choice.globalGNB_ID =
        static_cast<GlobalGNB_ID_t*>(std::calloc(1, sizeof(GlobalGNB_ID_t)));
    fill_global_gnb_id(*ran_node_id.choice.globalGNB_ID, gnb_id);
    return impl_->ng_setup(ran_node_id, tac, slice_sd);
}

bool NgapTestGnb::ng_setup_as_n3iwf(std::uint16_t n3iwf_id) {
    GlobalRANNodeID_t ran_node_id{};
    ran_node_id.present = GlobalRANNodeID_PR_globalN3IWF_ID;
    auto& global = ::ngap::ensure(ran_node_id.choice.globalN3IWF_ID);
    std::uint8_t plmn[3];
    encode_plmn_identity(kMcc, kMnc, plmn);
    global.pLMNIdentity = make_octet_string(plmn, 3);
    auto& id = ::ngap::ensure(global.n3IWF_ID);
    id.present = N3IWF_ID_PR_n3IWF_ID;
    id.choice.n3IWF_ID = make_bit_string_from_uint(n3iwf_id, 16);
    return impl_->ng_setup(ran_node_id);
}

bool NgapTestGnb::Impl::ng_setup(GlobalRANNodeID_t& ran_node_id,
                                 std::optional<std::uint32_t> tac,
                                 const std::optional<std::array<std::uint8_t, 3>>& slice_sd) {
    NGSetupRequest_t request{};
    ::ngap::add_ie(request.protocolIEs,
                   ::ngap::make_ie(27 /* id-GlobalRANNodeID */,
                                   Criticality_reject,
                                   &asn_DEF_GlobalRANNodeID,
                                   &ran_node_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_GlobalRANNodeID, &ran_node_id);
    if (tac.has_value()) {
        const std::uint8_t code[] = {static_cast<std::uint8_t>(*tac >> 16U),
                                     static_cast<std::uint8_t>(*tac >> 8U),
                                     static_cast<std::uint8_t>(*tac)};
        const std::uint8_t sst = 1;
        auto* slice = static_cast<SliceSupportItem_t*>(std::calloc(1, sizeof(SliceSupportItem_t)));
        ::ngap::ensure(slice->s_NSSAI).sST = make_octet_string(&sst, 1);
        if (slice_sd.has_value()) {
            ::ngap::ensure(slice->s_NSSAI->sD) = make_octet_string(slice_sd->data(), 3);
        }
        std::uint8_t network[3];
        encode_plmn_identity(kMcc, kMnc, network);
        auto* plmn = static_cast<BroadcastPLMNItem_t*>(std::calloc(1, sizeof(BroadcastPLMNItem_t)));
        plmn->pLMNIdentity = make_octet_string(network, 3);
        plmn->tAISliceSupportList =
            static_cast<SliceSupportList_t*>(std::calloc(1, sizeof(SliceSupportList_t)));
        ASN_SEQUENCE_ADD(&plmn->tAISliceSupportList->list, slice);
        auto* area = static_cast<SupportedTAItem_t*>(std::calloc(1, sizeof(SupportedTAItem_t)));
        area->tAC = make_octet_string(code, 3);
        area->broadcastPLMNList =
            static_cast<BroadcastPLMNList_t*>(std::calloc(1, sizeof(BroadcastPLMNList_t)));
        ASN_SEQUENCE_ADD(&area->broadcastPLMNList->list, plmn);
        SupportedTAList_t list{};
        ASN_SEQUENCE_ADD(&list.list, area);
        ::ngap::add_ie(
            request.protocolIEs,
            ::ngap::make_ie(
                102 /* id-SupportedTAList */, Criticality_reject, &asn_DEF_SupportedTAList, &list));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_SupportedTAList, &list);
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcNgSetup;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_NGSetupRequest;
    pdu.choice.initiatingMessage->value.choice.NGSetupRequest = request;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    if (bytes.empty()) {
        return false;
    }

    socket.send(bytes);
    const auto reply = socket.receive();
    const auto summary = summarize(reply);
    return summary.outcome == Outcome::Successful && summary.procedure_code == kProcNgSetup;
}

void NgapTestGnb::send_raw(const std::vector<std::uint8_t>& pdu_bytes) {
    impl_->socket.send(pdu_bytes);
}

std::vector<std::uint8_t> NgapTestGnb::receive_raw() {
    return impl_->socket.receive();
}

std::vector<std::uint8_t> NgapTestGnb::build_handover_required(std::uint64_t amf_ue_id,
                                                               std::uint32_t ran_ue_id,
                                                               std::uint32_t target_gnb_id,
                                                               std::uint8_t pdu_session_id,
                                                               bool direct_path) {
    HandoverRequired_t required{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        required.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        required.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    // intra5gs: a real 5GS-to-5GS N2 handover, which is the case this project implements.
    HandoverType_t ho_type = HandoverType_intra5gs;
    ::ngap::add_ie(
        required.protocolIEs,
        ::ngap::make_ie(
            29 /* id-HandoverType */, Criticality_reject, &asn_DEF_HandoverType, &ho_type));

    // handover-desirable-for-radio-reason: the real, standard cause a source gNB gives for a
    // radio-triggered handover.
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = CauseRadioNetwork_handover_desirable_for_radio_reason;
    ::ngap::add_ie(required.protocolIEs,
                   ::ngap::make_ie(15 /* id-Cause */, Criticality_ignore, &asn_DEF_Cause, &cause));

    TargetID_t target_id{};
    target_id.present = TargetID_PR_targetRANNodeID;
    target_id.choice.targetRANNodeID =
        static_cast<TargetRANNodeID_t*>(std::calloc(1, sizeof(TargetRANNodeID_t)));
    auto& target_node = *target_id.choice.targetRANNodeID;
    auto& global_ran_node_id = ::ngap::ensure(target_node.globalRANNodeID);
    global_ran_node_id.present = GlobalRANNodeID_PR_globalGNB_ID;
    global_ran_node_id.choice.globalGNB_ID =
        static_cast<GlobalGNB_ID_t*>(std::calloc(1, sizeof(GlobalGNB_ID_t)));
    fill_global_gnb_id(*global_ran_node_id.choice.globalGNB_ID, target_gnb_id);
    std::uint8_t plmn[3];
    encode_plmn_identity(kMcc, kMnc, plmn);
    auto& selected_tai = ::ngap::ensure(target_node.selectedTAI);
    selected_tai.pLMNIdentity = make_octet_string(plmn, 3);
    const std::uint8_t tac[3] = {0x00, 0x00, 0x01};
    selected_tai.tAC = make_octet_string(tac, 3);
    ::ngap::add_ie(
        required.protocolIEs,
        ::ngap::make_ie(105 /* id-TargetID */, Criticality_reject, &asn_DEF_TargetID, &target_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_TargetID, &target_id);

    PDUSessionResourceListHORqd_t pdu_list{};
    auto* item = static_cast<PDUSessionResourceItemHORqd_t*>(
        std::calloc(1, sizeof(PDUSessionResourceItemHORqd_t)));
    item->pDUSessionID = pdu_session_id;
    // The transparent container is opaque to AMF -- it relays it to the target gNB verbatim. A
    // short, non-empty marker is honest here: this driver is not a real RRC stack and does not
    // pretend the bytes are a real HandoverPreparationInformation.
    const std::uint8_t opaque[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    HandoverRequiredTransfer_t required_transfer{};
    DirectForwardingPathAvailability_t direct =
        DirectForwardingPathAvailability_direct_path_available;
    if (direct_path) {
        required_transfer.directForwardingPathAvailability = &direct;
    }
    const auto required_transfer_bytes =
        ::ngap::encode_value(&asn_DEF_HandoverRequiredTransfer, &required_transfer);
    item->handoverRequiredTransfer =
        make_octet_string(required_transfer_bytes.data(), required_transfer_bytes.size());
    ASN_SEQUENCE_ADD(&pdu_list.list, item);
    ::ngap::add_ie(required.protocolIEs,
                   ::ngap::make_ie(61 /* id-PDUSessionResourceListHORqd */,
                                   Criticality_reject,
                                   &asn_DEF_PDUSessionResourceListHORqd,
                                   &pdu_list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceListHORqd, &pdu_list);

    SourceToTarget_TransparentContainer_t s2t = make_octet_string(opaque, 4);
    ::ngap::add_ie(required.protocolIEs,
                   ::ngap::make_ie(101 /* id-SourceToTarget-TransparentContainer */,
                                   Criticality_reject,
                                   &asn_DEF_SourceToTarget_TransparentContainer,
                                   &s2t));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_SourceToTarget_TransparentContainer, &s2t);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcHandoverPreparation;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_HandoverRequired;
    pdu.choice.initiatingMessage->value.choice.HandoverRequired = required;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

// --- ADR-0269: the target gNB's half of Handover Resource Allocation (TS 38.413 §8.4.3) -------

namespace {

// This target gNB's own DL N3 tunnel -- the endpoint it tells the core to send downlink user
// plane to once the UE arrives. Deliberately distinct from UPF's own N3 address so a transfer
// that ends up carrying the wrong side's tunnel is visible rather than plausible.

// The QoS flow this lab's SM policy establishes (PCF's own default 5QI flow, QFI 1) -- the flow a
// target gNB would be admitting here. Nothing in the current relay decodes it (see ADR-0269's own
// disclosure that AMF does not yet call SMF with HANDOVER_REQ_ACK), so this is honesty about what
// the message says, not a value any assertion depends on.
constexpr long kAdmittedQfi = 1;

// A real gTPTunnel CHOICE for this gNB's own DL endpoint, heap-allocated the way the generated
// codec expects so ASN_STRUCT_FREE_CONTENTS_ONLY owns it. Same shape as
// tests/integration/test_smf_n2sminfo_dispatch.cpp's own fill_gtp_tunnel, for the same reason.
void fill_tunnel(UPTransportLayerInformation_t& tnl,
                 std::uint32_t tunnel_id,
                 const std::array<std::uint8_t, 4>& ipv4) {
    tnl.present = UPTransportLayerInformation_PR_gTPTunnel;
    auto* tunnel = static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
    const std::uint8_t teid[4] = {static_cast<std::uint8_t>((tunnel_id >> 24) & 0xFF),
                                  static_cast<std::uint8_t>((tunnel_id >> 16) & 0xFF),
                                  static_cast<std::uint8_t>((tunnel_id >> 8) & 0xFF),
                                  static_cast<std::uint8_t>(tunnel_id & 0xFF)};
    tunnel->gTP_TEID = make_octet_string(teid, 4);
    tunnel->transportLayerAddress.buf = static_cast<std::uint8_t*>(std::malloc(4));
    std::memcpy(tunnel->transportLayerAddress.buf, ipv4.data(), 4);
    tunnel->transportLayerAddress.size = 4;
    tunnel->transportLayerAddress.bits_unused = 0;
    tnl.choice.gTPTunnel = tunnel;
}

// The real inner structure PDUSessionResourceAdmittedItem carries. Both fields written here are
// MANDATORY in the ASN.1 (specs/NGAP/ngap-17.9.asn:6454) -- dL-NGU-UP-TNLInformation and
// qosFlowSetupResponseList; everything else in it is OPTIONAL and omitted.
std::vector<std::uint8_t> encode_handover_request_acknowledge_transfer(bool takes_forwarded) {
    HandoverRequestAcknowledgeTransfer_t transfer{};
    fill_tunnel(::ngap::ensure(transfer.dL_NGU_UP_TNLInformation),
                NgapTestGnb::kTargetDlTeid,
                NgapTestGnb::kTargetIpv4);
    if (takes_forwarded) {
        fill_tunnel(::ngap::ensure(transfer.dLForwardingUP_TNLInformation),
                    NgapTestGnb::kTargetForwardingTeid,
                    NgapTestGnb::kTargetIpv4);
    }
    auto* flow = static_cast<QosFlowItemWithDataForwarding_t*>(
        std::calloc(1, sizeof(QosFlowItemWithDataForwarding_t)));
    flow->qosFlowIdentifier = kAdmittedQfi;
    if (takes_forwarded) {
        ::ngap::ensure(flow->dataForwardingAccepted) =
            DataForwardingAccepted_data_forwarding_accepted;
    }
    ASN_SEQUENCE_ADD(&::ngap::ensure(transfer.qosFlowSetupResponseList).list, flow);
    const auto bytes = ::ngap::encode_value(&asn_DEF_HandoverRequestAcknowledgeTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_HandoverRequestAcknowledgeTransfer, &transfer);
    return bytes;
}

void read_security_context(const ConcreteProtocolIE_Container* container,
                           long& ncc,
                           std::vector<std::uint8_t>& nh) {
    const auto* ie = ::ngap::find_ie(container, 93 /* id-SecurityContext */);
    if (ie == nullptr) {
        return;
    }
    auto* context =
        static_cast<SecurityContext_t*>(::ngap::decode_ie_value(&asn_DEF_SecurityContext, *ie));
    if (context != nullptr) {
        ncc = context->nextHopChainingCount;
        nh.assign(context->nextHopNH.buf, context->nextHopNH.buf + context->nextHopNH.size);
        ASN_STRUCT_FREE(asn_DEF_SecurityContext, context);
    }
}

std::optional<std::uint32_t> teid_of(const UPTransportLayerInformation_t* info) {
    if (info == nullptr || info->present != UPTransportLayerInformation_PR_gTPTunnel) {
        return std::nullopt;
    }
    std::uint32_t teid = 0;
    for (int i = 0; i < 4; ++i) {
        teid = (teid << 8) | info->choice.gTPTunnel->gTP_TEID.buf[i];
    }
    return teid;
}

std::vector<std::uint8_t> bytes_of(const OCTET_STRING_t& s) {
    return {s.buf, s.buf + s.size};
}

} // namespace

bool NgapTestGnb::parse_handover_request(const std::vector<std::uint8_t>& pdu_bytes,
                                         HandoverRequestInfo& out) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcHandoverResourceAllocation) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container = pdu->choice.initiatingMessage->value.choice.HandoverRequest.protocolIEs;

    bool ok = false;
    const auto* amf_id_ie = ::ngap::find_ie(container, 10 /* id-AMF-UE-NGAP-ID */);
    if (amf_id_ie != nullptr) {
        auto* amf_id = static_cast<AMF_UE_NGAP_ID_t*>(
            ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *amf_id_ie));
        if (amf_id != nullptr) {
            unsigned long value = 0;
            if (asn_INTEGER2ulong(amf_id, &value) == 0) {
                out.amf_ue_id = value;
                ok = true;
            }
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, amf_id);
        }
    }

    // The sessions AMF really prepared. An empty list is not an error here -- it is a real answer
    // (AMF sends no list at all when it could prepare none), and the caller's own assertion is a
    // better place to say so than a silent false.
    read_security_context(container, out.ncc, out.nh);
    out.pdu_session_ids.clear();
    const auto* setup_ie = ::ngap::find_ie(container, 73 /* id-PDUSessionResourceSetupListHOReq */);
    if (setup_ie != nullptr) {
        auto* setup_list = static_cast<PDUSessionResourceSetupListHOReq_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceSetupListHOReq, *setup_ie));
        if (setup_list != nullptr) {
            for (int i = 0; i < setup_list->list.count; ++i) {
                out.pdu_session_ids.push_back(
                    static_cast<std::uint8_t>(setup_list->list.array[i]->pDUSessionID));
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupListHOReq, setup_list);
        }
    }

    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return ok;
}

std::vector<std::uint8_t>
NgapTestGnb::build_handover_request_acknowledge(std::uint64_t amf_ue_id,
                                                std::uint32_t ran_ue_id,
                                                const std::vector<std::uint8_t>& pdu_session_ids,
                                                bool takes_forwarded) {
    HandoverRequestAcknowledge_t ack{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        ack.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        ack.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    // PDUSessionResourceAdmittedList is MANDATORY and SIZE(1..maxnoofPDUSessions) -- a zero-length
    // list would not be a legal encoding, so a caller with nothing to admit must send a
    // HandoverFailure instead. Returning empty bytes says that here rather than emitting an
    // out-of-constraint PDU that AMF would then fail to decode for a confusing reason.
    if (pdu_session_ids.empty()) {
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_HandoverRequestAcknowledge, &ack);
        return {};
    }
    const auto transfer = encode_handover_request_acknowledge_transfer(takes_forwarded);
    if (transfer.empty()) {
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_HandoverRequestAcknowledge, &ack);
        return {};
    }
    PDUSessionResourceAdmittedList_t admitted{};
    for (const std::uint8_t session_id : pdu_session_ids) {
        auto* item = static_cast<PDUSessionResourceAdmittedItem_t*>(
            std::calloc(1, sizeof(PDUSessionResourceAdmittedItem_t)));
        item->pDUSessionID = session_id;
        item->handoverRequestAcknowledgeTransfer =
            make_octet_string(transfer.data(), transfer.size());
        ASN_SEQUENCE_ADD(&admitted.list, item);
    }
    ::ngap::add_ie(ack.protocolIEs,
                   ::ngap::make_ie(53 /* id-PDUSessionResourceAdmittedList */,
                                   Criticality_ignore,
                                   &asn_DEF_PDUSessionResourceAdmittedList,
                                   &admitted));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceAdmittedList, &admitted);

    // Opaque to AMF by design (TS 38.413 §9.3.1.32) -- it relays these bytes to the source gNB
    // without decoding them, so a short marker is honest: this driver is not a real RRC stack and
    // does not pretend to produce a real HandoverCommand RRC container.
    const std::uint8_t opaque[4] = {0xCA, 0xFE, 0xBA, 0xBE};
    TargetToSource_TransparentContainer_t t2s = make_octet_string(opaque, 4);
    ::ngap::add_ie(ack.protocolIEs,
                   ::ngap::make_ie(106 /* id-TargetToSource-TransparentContainer */,
                                   Criticality_reject,
                                   &asn_DEF_TargetToSource_TransparentContainer,
                                   &t2s));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_TargetToSource_TransparentContainer, &t2s);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = kProcHandoverResourceAllocation;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_HandoverRequestAcknowledge;
    pdu.choice.successfulOutcome->value.choice.HandoverRequestAcknowledge = ack;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_ue_context_release_request(std::uint64_t amf_ue_id,
                                                                        std::uint32_t ran_ue_id,
                                                                        long radio_network_cause) {
    UEContextReleaseRequest_t req{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = radio_network_cause;
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(15 /* id-Cause */, Criticality_ignore, &asn_DEF_Cause, &cause));

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = 42; // id-UEContextReleaseRequest
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_UEContextReleaseRequest;
    pdu.choice.initiatingMessage->value.choice.UEContextReleaseRequest = req;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_ue_context_release_complete(std::uint64_t amf_ue_id,
                                                                         std::uint32_t ran_ue_id) {
    UEContextReleaseComplete_t complete{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        complete.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        complete.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = kProcUeContextRelease;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_UEContextReleaseComplete;
    pdu.choice.successfulOutcome->value.choice.UEContextReleaseComplete = complete;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

bool NgapTestGnb::parse_handover_command(const std::vector<std::uint8_t>& pdu_bytes,
                                         std::vector<std::uint8_t>& switched_pdu_session_ids) {
    switched_pdu_session_ids.clear();
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_successfulOutcome ||
        pdu->choice.successfulOutcome->procedureCode != kProcHandoverPreparation) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container = pdu->choice.successfulOutcome->value.choice.HandoverCommand.protocolIEs;
    const auto* list_ie = ::ngap::find_ie(container, 59 /* id-PDUSessionResourceHandoverList */);
    if (list_ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceHandoverList_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceHandoverList, *list_ie));
        if (list != nullptr) {
            for (int i = 0; i < list->list.count; ++i) {
                switched_pdu_session_ids.push_back(
                    static_cast<std::uint8_t>(list->list.array[i]->pDUSessionID));
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceHandoverList, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return true;
}

std::vector<std::uint8_t> NgapTestGnb::build_handover_cancel(std::uint64_t amf_ue_id,
                                                             std::uint32_t ran_ue_id) {
    HandoverCancel_t cancel{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        cancel.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        cancel.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    // handover-cancelled: the real, spec-defined cause for a source gNB abandoning a handover.
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = CauseRadioNetwork_handover_cancelled;
    ::ngap::add_ie(cancel.protocolIEs,
                   ::ngap::make_ie(15 /* id-Cause */, Criticality_ignore, &asn_DEF_Cause, &cause));

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcHandoverCancel;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_HandoverCancel;
    pdu.choice.initiatingMessage->value.choice.HandoverCancel = cancel;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

namespace {

// Mandatory on both InitialUEMessage and UplinkNASTransport. A real, structurally-valid NR CGI +
// TAI in this lab's own PLMN -- AMF logs it and does not act on it, so a fixed cell is honest.
void fill_user_location(UserLocationInformation_t& uli,
                        std::uint64_t nr_cell_id = 1,
                        std::uint8_t area = 1) {
    uli.present = UserLocationInformation_PR_userLocationInformationNR;
    auto* nr = static_cast<UserLocationInformationNR_t*>(
        std::calloc(1, sizeof(UserLocationInformationNR_t)));
    std::uint8_t plmn[3];
    encode_plmn_identity(kMcc, kMnc, plmn);
    auto& nr_cgi = ::ngap::ensure(nr->nR_CGI);
    nr_cgi.pLMNIdentity = make_octet_string(plmn, 3);
    nr_cgi.nRCellIdentity = make_bit_string_from_uint(nr_cell_id, 36);
    auto& tai = ::ngap::ensure(nr->tAI);
    tai.pLMNIdentity = make_octet_string(plmn, 3);
    const std::uint8_t tac[3] = {0x00, 0x00, area};
    tai.tAC = make_octet_string(tac, 3);
    uli.choice.userLocationInformationNR = nr;
}

} // namespace

std::vector<std::uint8_t> NgapTestGnb::build_initial_ue_message(
    std::uint32_t ran_ue_id, const std::vector<std::uint8_t>& nas_pdu, std::uint8_t area) {
    InitialUEMessage_t msg{};

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    NAS_PDU_t nas = make_octet_string(nas_pdu.data(), nas_pdu.size());
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(38 /* id-NAS-PDU */, Criticality_reject, &asn_DEF_NAS_PDU, &nas));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NAS_PDU, &nas);

    UserLocationInformation_t uli{};
    fill_user_location(uli, 1, area);
    ::ngap::add_ie(msg.protocolIEs,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_reject,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);

    RRCEstablishmentCause_t cause = RRCEstablishmentCause_mo_Signalling;
    ::ngap::add_ie(msg.protocolIEs,
                   ::ngap::make_ie(90 /* id-RRCEstablishmentCause */,
                                   Criticality_ignore,
                                   &asn_DEF_RRCEstablishmentCause,
                                   &cause));
    if (reduced_capability_ie != 0) {
        // ERedCapIndication, newer than our ASN.1, is encoded the same: the first of an
        // extensible enumeration with one value.
        RedCapIndication_t indication = RedCapIndication_redcap;
        ::ngap::add_ie(
            msg.protocolIEs,
            ::ngap::make_ie(
                reduced_capability_ie, Criticality_ignore, &asn_DEF_RedCapIndication, &indication));
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcInitialUeMessage;
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_InitialUEMessage;
    pdu.choice.initiatingMessage->value.choice.InitialUEMessage = msg;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_handover_failure(std::uint64_t amf_ue_id) {
    HandoverFailure_t failure{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        failure.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    // A real reason a target gNB refuses: it has no radio resources left in the target cell.
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = CauseRadioNetwork_no_radio_resources_available_in_target_cell;
    ::ngap::add_ie(failure.protocolIEs,
                   ::ngap::make_ie(15 /* id-Cause */, Criticality_ignore, &asn_DEF_Cause, &cause));

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome =
        static_cast<UnsuccessfulOutcome_t*>(std::calloc(1, sizeof(UnsuccessfulOutcome_t)));
    pdu.choice.unsuccessfulOutcome->procedureCode = kProcHandoverResourceAllocation;
    pdu.choice.unsuccessfulOutcome->criticality = Criticality_reject;
    pdu.choice.unsuccessfulOutcome->value.present = UnsuccessfulOutcome__value_PR_HandoverFailure;
    pdu.choice.unsuccessfulOutcome->value.choice.HandoverFailure = failure;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

bool NgapTestGnb::parse_handover_preparation_failure_cause(
    const std::vector<std::uint8_t>& pdu_bytes, long& radio_network_cause) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_unsuccessfulOutcome ||
        pdu->choice.unsuccessfulOutcome->procedureCode != kProcHandoverPreparation) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container =
        pdu->choice.unsuccessfulOutcome->value.choice.HandoverPreparationFailure.protocolIEs;
    bool ok = false;
    const auto* cause_ie = ::ngap::find_ie(container, 15 /* id-Cause */);
    if (cause_ie != nullptr) {
        auto* cause = static_cast<Cause_t*>(::ngap::decode_ie_value(&asn_DEF_Cause, *cause_ie));
        if (cause != nullptr) {
            if (cause->present == Cause_PR_radioNetwork) {
                radio_network_cause = cause->choice.radioNetwork;
                ok = true;
            }
            ASN_STRUCT_FREE(asn_DEF_Cause, cause);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return ok;
}

bool NgapTestGnb::parse_ue_context_release_command_nas_cause(
    const std::vector<std::uint8_t>& pdu_bytes, long& nas_cause) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcUeContextRelease) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container =
        pdu->choice.initiatingMessage->value.choice.UEContextReleaseCommand.protocolIEs;
    bool ok = false;
    const auto* cause_ie = ::ngap::find_ie(container, 15 /* id-Cause */);
    if (cause_ie != nullptr) {
        auto* cause = static_cast<Cause_t*>(::ngap::decode_ie_value(&asn_DEF_Cause, *cause_ie));
        if (cause != nullptr) {
            if (cause->present == Cause_PR_nas) {
                nas_cause = cause->choice.nas;
                ok = true;
            }
            ASN_STRUCT_FREE(asn_DEF_Cause, cause);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return ok;
}

std::optional<std::uint32_t>
NgapTestGnb::release_command_ran_ue_id(const std::vector<std::uint8_t>& pdu_bytes) {
    std::optional<std::uint32_t> out;
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu != nullptr && pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == kProcUeContextRelease) {
        const auto* ie = ::ngap::find_ie(
            pdu->choice.initiatingMessage->value.choice.UEContextReleaseCommand.protocolIEs,
            114 /* id-UE-NGAP-IDs */);
        auto* ids =
            ie == nullptr
                ? nullptr
                : static_cast<UE_NGAP_IDs_t*>(::ngap::decode_ie_value(&asn_DEF_UE_NGAP_IDs, *ie));
        if (ids != nullptr) {
            if (ids->present == UE_NGAP_IDs_PR_uE_NGAP_ID_pair) {
                out = static_cast<std::uint32_t>(ids->choice.uE_NGAP_ID_pair->rAN_UE_NGAP_ID);
            }
            ASN_STRUCT_FREE(asn_DEF_UE_NGAP_IDs, ids);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

std::vector<std::uint8_t> NgapTestGnb::build_handover_notify(std::uint64_t amf_ue_id,
                                                             std::uint32_t ran_ue_id,
                                                             std::uint64_t nr_cell_id) {
    HandoverNotify_t notify{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        notify.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        notify.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    UserLocationInformation_t uli{};
    fill_user_location(uli, nr_cell_id);
    ::ngap::add_ie(notify.protocolIEs,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_ignore,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcHandoverNotification;
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_HandoverNotify;
    pdu.choice.initiatingMessage->value.choice.HandoverNotify = notify;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_uplink_nas_transport(
    std::uint64_t amf_ue_id, std::uint32_t ran_ue_id, const std::vector<std::uint8_t>& nas_pdu) {
    UplinkNASTransport_t msg{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    NAS_PDU_t nas = make_octet_string(nas_pdu.data(), nas_pdu.size());
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(38 /* id-NAS-PDU */, Criticality_reject, &asn_DEF_NAS_PDU, &nas));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NAS_PDU, &nas);

    UserLocationInformation_t uli{};
    fill_user_location(uli);
    ::ngap::add_ie(msg.protocolIEs,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_ignore,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcUplinkNasTransport;
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_UplinkNASTransport;
    pdu.choice.initiatingMessage->value.choice.UplinkNASTransport = msg;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

bool NgapTestGnb::extract_downlink_nas(const std::vector<std::uint8_t>& pdu_bytes,
                                       DownlinkNas& out) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    bool ok = false;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == kProcPduSessionResourceSetup) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        PduSessionResourceSetupRequestInfo info;
        if (!parse_pdu_session_resource_setup_request(pdu_bytes, info) ||
            info.pdu_session_nas_pdu.empty()) {
            return false;
        }
        out.amf_ue_id = info.amf_ue_id;
        out.nas_pdu = info.pdu_session_nas_pdu;
        out.from_pdu_session_resource_setup = true;
        return true;
    }
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == kProcInitialContextSetup) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        InitialContextSetupRequestInfo info;
        if (!parse_initial_context_setup_request(pdu_bytes, info) || info.nas_pdu.empty()) {
            return false;
        }
        out.amf_ue_id = info.amf_ue_id;
        out.nas_pdu = info.nas_pdu;
        out.from_initial_context_setup = true;
        return true;
    }
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == kProcDownlinkNasTransport) {
        const auto& container =
            pdu->choice.initiatingMessage->value.choice.DownlinkNASTransport.protocolIEs;
        const auto* amf_id_ie = ::ngap::find_ie(container, 10 /* id-AMF-UE-NGAP-ID */);
        const auto* nas_ie = ::ngap::find_ie(container, 38 /* id-NAS-PDU */);
        if (amf_id_ie != nullptr && nas_ie != nullptr) {
            auto* amf_id = static_cast<AMF_UE_NGAP_ID_t*>(
                ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *amf_id_ie));
            auto* nas = static_cast<NAS_PDU_t*>(::ngap::decode_ie_value(&asn_DEF_NAS_PDU, *nas_ie));
            if (amf_id != nullptr && nas != nullptr) {
                unsigned long value = 0;
                asn_INTEGER2ulong(amf_id, &value);
                out.amf_ue_id = value;
                out.nas_pdu.assign(nas->buf, nas->buf + nas->size);
                ok = true;
            }
            if (amf_id != nullptr) {
                ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, amf_id);
            }
            if (nas != nullptr) {
                ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas);
            }
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return ok;
}

namespace {

std::vector<std::uint8_t> bytes_of(const std::uint8_t* buf, std::size_t size) {
    return buf == nullptr ? std::vector<std::uint8_t>{}
                          : std::vector<std::uint8_t>(buf, buf + size);
}

} // namespace

namespace {

// An IE that is an INTEGER in a native type.
template <typename T, typename Container>
std::optional<long> number_ie(const Container& container, long id, asn_TYPE_descriptor_t& type) {
    const auto* ie = ::ngap::find_ie(container, id);
    auto* v = ie == nullptr ? nullptr : static_cast<T*>(::ngap::decode_ie_value(&type, *ie));
    if (v == nullptr) {
        return std::nullopt;
    }
    const long out = static_cast<long>(*v);
    ASN_STRUCT_FREE(type, v);
    return out;
}

} // namespace

namespace {

template <typename IEs> std::optional<long> time_budget_of(const IEs& ies) { // id 326, 9.3.1.220
    const auto* ie = ::ngap::find_ie(ies, 326);
    auto* v = ie == nullptr ? nullptr
                            : static_cast<TimeSyncAssistanceInfo_t*>(
                                  ::ngap::decode_ie_value(&asn_DEF_TimeSyncAssistanceInfo, *ie));
    if (v == nullptr) {
        return std::nullopt;
    }
    std::optional<long> out;
    if (v->timeDistributionIndication ==
        TimeSyncAssistanceInfo__timeDistributionIndication_disabled) {
        out = 0;
    } else if (v->uUTimeSyncErrorBudget != nullptr) {
        out = *v->uUTimeSyncErrorBudget;
    }
    ASN_STRUCT_FREE(asn_DEF_TimeSyncAssistanceInfo, v);
    return out;
}

// What `read` finds in the UE CONTEXT MODIFICATION REQUEST for these two IDs.
template <typename Read>
std::optional<long> of_context_modification(const std::vector<std::uint8_t>& pdu_bytes,
                                            std::uint64_t amf_ue_id,
                                            std::uint32_t ran_ue_id,
                                            Read read) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<long> out;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == 40 /* id-UEContextModification */ &&
        pdu->choice.initiatingMessage->value.present ==
            InitiatingMessage__value_PR_UEContextModificationRequest) {
        const auto& ies =
            pdu->choice.initiatingMessage->value.choice.UEContextModificationRequest.protocolIEs;
        unsigned long id = 0;
        if (const auto* ie = ::ngap::find_ie(ies, 10); ie != nullptr) {
            auto* v = static_cast<AMF_UE_NGAP_ID_t*>(
                ::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *ie));
            if (v != nullptr) {
                asn_INTEGER2ulong(v, &id);
                ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, v);
            }
        }
        if (id == amf_ue_id &&
            number_ie<RAN_UE_NGAP_ID_t>(ies, 85, asn_DEF_RAN_UE_NGAP_ID) == long{ran_ue_id}) {
            out = read(ies);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

} // namespace

std::optional<long> NgapTestGnb::rfsp_of_context_modification(
    const std::vector<std::uint8_t>& pdu_bytes, std::uint64_t amf_ue_id, std::uint32_t ran_ue_id) {
    return of_context_modification(pdu_bytes, amf_ue_id, ran_ue_id, [](const auto& ies) {
        return number_ie<IndexToRFSP_t>(ies, 31, asn_DEF_IndexToRFSP);
    });
}

std::optional<long> NgapTestGnb::time_of_context_modification(
    const std::vector<std::uint8_t>& pdu_bytes, std::uint64_t amf_ue_id, std::uint32_t ran_ue_id) {
    return of_context_modification(
        pdu_bytes, amf_ue_id, ran_ue_id, [](const auto& ies) { return time_budget_of(ies); });
}

std::vector<std::uint8_t>
NgapTestGnb::build_context_modification_response(std::uint64_t amf_ue_id, std::uint32_t ran_ue_id) {
    UEContextModificationResponse_t answer{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, amf_ue_id);
    ::ngap::add_ie(answer.protocolIEs,
                   ::ngap::make_ie(10, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = ran_ue_id;
    ::ngap::add_ie(answer.protocolIEs,
                   ::ngap::make_ie(85, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = 40;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_UEContextModificationResponse;
    pdu.choice.successfulOutcome->value.choice.UEContextModificationResponse = answer;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

bool NgapTestGnb::parse_initial_context_setup_request(const std::vector<std::uint8_t>& pdu_bytes,
                                                      InitialContextSetupRequestInfo& out) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcInitialContextSetup ||
        pdu->choice.initiatingMessage->value.present !=
            InitiatingMessage__value_PR_InitialContextSetupRequest) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container =
        pdu->choice.initiatingMessage->value.choice.InitialContextSetupRequest.protocolIEs;
    // specs/NGAP/ngap-17.9.asn ProtocolIE-IDs: AllowedNSSAI 0, AMF-UE-NGAP-ID 10, GUAMI 28,
    // NAS-PDU 38, PDUSessionResourceSetupListCxtReq 71, RAN-UE-NGAP-ID 85, SecurityKey 94,
    // UEAggregateMaximumBitRate 110, UESecurityCapabilities 119.
    out.rfsp = number_ie<IndexToRFSP_t>(container, 31, asn_DEF_IndexToRFSP);
    out.time_budget = time_budget_of(container);
    if (const auto* ie = ::ngap::find_ie(container, 48 /* id-OldAMF */); ie != nullptr) {
        if (auto* v = static_cast<AMFName_t*>(::ngap::decode_ie_value(&asn_DEF_AMFName, *ie))) {
            out.old_amf.assign(reinterpret_cast<const char*>(v->buf), v->size);
            ASN_STRUCT_FREE(asn_DEF_AMFName, v);
        }
    }
    int mandatory = 0;
    if (const auto* ie = ::ngap::find_ie(container, 10); ie != nullptr) {
        auto* v =
            static_cast<AMF_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            unsigned long value = 0;
            if (asn_INTEGER2ulong(v, &value) == 0) {
                out.amf_ue_id = value;
                ++mandatory;
            }
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 85); ie != nullptr) {
        auto* v =
            static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            out.ran_ue_id = static_cast<std::uint32_t>(*v);
            ++mandatory;
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 28); ie != nullptr) {
        auto* g = static_cast<GUAMI_t*>(::ngap::decode_ie_value(&asn_DEF_GUAMI, *ie));
        if (g != nullptr) {
            out.plmn = bytes_of(g->pLMNIdentity.buf, g->pLMNIdentity.size);
            out.amf_region_id = bytes_of(g->aMFRegionID.buf, g->aMFRegionID.size);
            out.amf_set_id = bytes_of(g->aMFSetID.buf, g->aMFSetID.size);
            out.amf_pointer = bytes_of(g->aMFPointer.buf, g->aMFPointer.size);
            ++mandatory;
            ASN_STRUCT_FREE(asn_DEF_GUAMI, g);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 0); ie != nullptr) {
        auto* n = static_cast<AllowedNSSAI_t*>(::ngap::decode_ie_value(&asn_DEF_AllowedNSSAI, *ie));
        if (n != nullptr) {
            if (n->list.count >= 1 && n->list.array[0] != nullptr &&
                n->list.array[0]->s_NSSAI != nullptr) {
                const auto* s_nssai = n->list.array[0]->s_NSSAI;
                if (s_nssai->sST.size == 1) {
                    out.sst = s_nssai->sST.buf[0];
                }
                if (s_nssai->sD != nullptr && s_nssai->sD->size == 3) {
                    out.sd = std::array<std::uint8_t, 3>{
                        s_nssai->sD->buf[0], s_nssai->sD->buf[1], s_nssai->sD->buf[2]};
                }
                ++mandatory;
            }
            ASN_STRUCT_FREE(asn_DEF_AllowedNSSAI, n);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 119); ie != nullptr) {
        auto* c = static_cast<UESecurityCapabilities_t*>(
            ::ngap::decode_ie_value(&asn_DEF_UESecurityCapabilities, *ie));
        if (c != nullptr) {
            out.nr_encryption =
                bytes_of(c->nRencryptionAlgorithms.buf, c->nRencryptionAlgorithms.size);
            out.nr_integrity = bytes_of(c->nRintegrityProtectionAlgorithms.buf,
                                        c->nRintegrityProtectionAlgorithms.size);
            out.eutra_encryption =
                bytes_of(c->eUTRAencryptionAlgorithms.buf, c->eUTRAencryptionAlgorithms.size);
            out.eutra_integrity = bytes_of(c->eUTRAintegrityProtectionAlgorithms.buf,
                                           c->eUTRAintegrityProtectionAlgorithms.size);
            ++mandatory;
            ASN_STRUCT_FREE(asn_DEF_UESecurityCapabilities, c);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 94); ie != nullptr) {
        auto* k = static_cast<SecurityKey_t*>(::ngap::decode_ie_value(&asn_DEF_SecurityKey, *ie));
        if (k != nullptr) {
            out.security_key = bytes_of(k->buf, k->size);
            ++mandatory;
            ASN_STRUCT_FREE(asn_DEF_SecurityKey, k);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 38); ie != nullptr) {
        auto* nas = static_cast<NAS_PDU_t*>(::ngap::decode_ie_value(&asn_DEF_NAS_PDU, *ie));
        if (nas != nullptr) {
            out.nas_pdu = bytes_of(nas->buf, nas->size);
            ASN_STRUCT_FREE(asn_DEF_NAS_PDU, nas);
        }
    }
    out.has_ue_ambr = ::ngap::find_ie(container, 110) != nullptr;
    out.has_pdu_session_list = ::ngap::find_ie(container, 71) != nullptr;
    if (const auto* ie = ::ngap::find_ie(container, 71); ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceSetupListCxtReq_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceSetupListCxtReq, *ie));
        if (list != nullptr) {
            for (int i = 0; i < list->list.count; ++i) {
                const auto* item = list->list.array[i];
                if (item == nullptr) {
                    continue;
                }
                InitialContextSetupRequestInfo::PduSession session;
                session.pdu_session_id = static_cast<std::uint8_t>(item->pDUSessionID);
                if (item->s_NSSAI != nullptr && item->s_NSSAI->sST.size == 1) {
                    session.sst = item->s_NSSAI->sST.buf[0];
                    if (item->s_NSSAI->sD != nullptr && item->s_NSSAI->sD->size == 3) {
                        session.sd = std::array<std::uint8_t, 3>{item->s_NSSAI->sD->buf[0],
                                                                 item->s_NSSAI->sD->buf[1],
                                                                 item->s_NSSAI->sD->buf[2]};
                    }
                }
                session.has_nas_pdu = item->nAS_PDU != nullptr;
                session.setup_request_transfer =
                    bytes_of(item->pDUSessionResourceSetupRequestTransfer.buf,
                             item->pDUSessionResourceSetupRequestTransfer.size);
                out.pdu_sessions.push_back(std::move(session));
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupListCxtReq, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return mandatory == 6;
}

std::vector<std::uint8_t>
NgapTestGnb::build_initial_context_setup_response(std::uint64_t amf_ue_id,
                                                  std::uint32_t ran_ue_id,
                                                  const std::vector<PduSessionTransfer>& setup,
                                                  const std::vector<PduSessionTransfer>& failed) {
    InitialContextSetupResponse_t resp{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        resp.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        resp.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    auto set_octets = [](OCTET_STRING_t& o, const std::vector<std::uint8_t>& v) {
        o.buf = static_cast<std::uint8_t*>(std::malloc(v.empty() ? 1 : v.size()));
        if (!v.empty()) {
            std::memcpy(o.buf, v.data(), v.size());
        }
        o.size = v.size();
    };
    if (!setup.empty()) {
        PDUSessionResourceSetupListCxtRes_t list{};
        for (const auto& [psi, transfer] : setup) {
            auto* item = static_cast<PDUSessionResourceSetupItemCxtRes_t*>(
                std::calloc(1, sizeof(PDUSessionResourceSetupItemCxtRes_t)));
            item->pDUSessionID = psi;
            set_octets(item->pDUSessionResourceSetupResponseTransfer, transfer);
            ASN_SEQUENCE_ADD(&list.list, item);
        }
        ::ngap::add_ie(resp.protocolIEs,
                       ::ngap::make_ie(72 /* id-PDUSessionResourceSetupListCxtRes */,
                                       Criticality_ignore,
                                       &asn_DEF_PDUSessionResourceSetupListCxtRes,
                                       &list));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupListCxtRes, &list);
    }
    if (!failed.empty()) {
        PDUSessionResourceFailedToSetupListCxtRes_t list{};
        for (const auto& [psi, transfer] : failed) {
            auto* item = static_cast<PDUSessionResourceFailedToSetupItemCxtRes_t*>(
                std::calloc(1, sizeof(PDUSessionResourceFailedToSetupItemCxtRes_t)));
            item->pDUSessionID = psi;
            set_octets(item->pDUSessionResourceSetupUnsuccessfulTransfer, transfer);
            ASN_SEQUENCE_ADD(&list.list, item);
        }
        ::ngap::add_ie(resp.protocolIEs,
                       ::ngap::make_ie(55 /* id-PDUSessionResourceFailedToSetupListCxtRes */,
                                       Criticality_ignore,
                                       &asn_DEF_PDUSessionResourceFailedToSetupListCxtRes,
                                       &list));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceFailedToSetupListCxtRes, &list);
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = kProcInitialContextSetup;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_InitialContextSetupResponse;
    pdu.choice.successfulOutcome->value.choice.InitialContextSetupResponse = resp;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_initial_context_setup_failure(
    std::uint64_t amf_ue_id, std::uint32_t ran_ue_id, long radio_network_cause) {
    InitialContextSetupFailure_t fail{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        fail.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        fail.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = radio_network_cause;
    ::ngap::add_ie(fail.protocolIEs,
                   ::ngap::make_ie(15 /* id-Cause */, Criticality_ignore, &asn_DEF_Cause, &cause));

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome =
        static_cast<UnsuccessfulOutcome_t*>(std::calloc(1, sizeof(UnsuccessfulOutcome_t)));
    pdu.choice.unsuccessfulOutcome->procedureCode = kProcInitialContextSetup;
    pdu.choice.unsuccessfulOutcome->criticality = Criticality_reject;
    pdu.choice.unsuccessfulOutcome->value.present =
        UnsuccessfulOutcome__value_PR_InitialContextSetupFailure;
    pdu.choice.unsuccessfulOutcome->value.choice.InitialContextSetupFailure = fail;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

bool NgapTestGnb::parse_pdu_session_resource_setup_request(
    const std::vector<std::uint8_t>& pdu_bytes, PduSessionResourceSetupRequestInfo& out) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return false;
    }
    if (pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcPduSessionResourceSetup ||
        pdu->choice.initiatingMessage->value.present !=
            InitiatingMessage__value_PR_PDUSessionResourceSetupRequest) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return false;
    }
    const auto& container =
        pdu->choice.initiatingMessage->value.choice.PDUSessionResourceSetupRequest.protocolIEs;
    bool have_amf = false;
    bool have_ran = false;
    bool have_item = false;
    if (const auto* ie = ::ngap::find_ie(container, 10 /* id-AMF-UE-NGAP-ID */); ie != nullptr) {
        auto* v =
            static_cast<AMF_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            unsigned long value = 0;
            have_amf = asn_INTEGER2ulong(v, &value) == 0;
            out.amf_ue_id = value;
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 85 /* id-RAN-UE-NGAP-ID */); ie != nullptr) {
        auto* v =
            static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            out.ran_ue_id = static_cast<std::uint32_t>(*v);
            have_ran = true;
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(container, 74 /* id-PDUSessionResourceSetupListSUReq */);
        ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceSetupListSUReq_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceSetupListSUReq, *ie));
        if (list != nullptr) {
            if (list->list.count >= 1 && list->list.array[0] != nullptr) {
                const auto* item = list->list.array[0];
                out.pdu_session_id = item->pDUSessionID;
                const auto* s_nssai = item->s_NSSAI;
                if (s_nssai != nullptr && s_nssai->sST.size == 1) {
                    out.sst = s_nssai->sST.buf[0];
                }
                if (s_nssai != nullptr && s_nssai->sD != nullptr && s_nssai->sD->size == 3) {
                    out.sd = std::array<std::uint8_t, 3>{
                        s_nssai->sD->buf[0], s_nssai->sD->buf[1], s_nssai->sD->buf[2]};
                }
                if (item->pDUSessionNAS_PDU != nullptr) {
                    out.pdu_session_nas_pdu.assign(item->pDUSessionNAS_PDU->buf,
                                                   item->pDUSessionNAS_PDU->buf +
                                                       item->pDUSessionNAS_PDU->size);
                }
                out.setup_request_transfer.assign(
                    item->pDUSessionResourceSetupRequestTransfer.buf,
                    item->pDUSessionResourceSetupRequestTransfer.buf +
                        item->pDUSessionResourceSetupRequestTransfer.size);
                have_item = true;
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupListSUReq, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return have_amf && have_ran && have_item;
}

bool NgapTestGnb::parse_setup_request_transfer(const std::vector<std::uint8_t>& transfer,
                                               SetupRequestTransferInfo& out) {
    auto* t = static_cast<PDUSessionResourceSetupRequestTransfer_t*>(
        ::ngap::decode_value(&asn_DEF_PDUSessionResourceSetupRequestTransfer, transfer));
    if (t == nullptr) {
        return false;
    }
    bool have_tnl = false;
    bool have_qfi = false;
    // specs/NGAP/ngap-17.9.asn: id-UL-NGU-UP-TNLInformation 139, id-QosFlowSetupRequestList 136.
    if (const auto* ie = ::ngap::find_ie(t->protocolIEs, 139); ie != nullptr) {
        auto* tnl = static_cast<UPTransportLayerInformation_t*>(
            ::ngap::decode_ie_value(&asn_DEF_UPTransportLayerInformation, *ie));
        if (tnl != nullptr) {
            if (tnl->present == UPTransportLayerInformation_PR_gTPTunnel &&
                tnl->choice.gTPTunnel != nullptr && tnl->choice.gTPTunnel->gTP_TEID.size == 4 &&
                tnl->choice.gTPTunnel->transportLayerAddress.size == 4) {
                const auto* b = tnl->choice.gTPTunnel->gTP_TEID.buf;
                out.ul_teid = (static_cast<std::uint32_t>(b[0]) << 24) |
                              (static_cast<std::uint32_t>(b[1]) << 16) |
                              (static_cast<std::uint32_t>(b[2]) << 8) | b[3];
                std::memcpy(
                    out.ul_ipv4.data(), tnl->choice.gTPTunnel->transportLayerAddress.buf, 4);
                have_tnl = true;
            }
            ASN_STRUCT_FREE(asn_DEF_UPTransportLayerInformation, tnl);
        }
    }
    if (const auto* ie = ::ngap::find_ie(t->protocolIEs, 136); ie != nullptr) {
        auto* list = static_cast<QosFlowSetupRequestList_t*>(
            ::ngap::decode_ie_value(&asn_DEF_QosFlowSetupRequestList, *ie));
        if (list != nullptr) {
            if (list->list.count >= 1 && list->list.array[0] != nullptr) {
                out.qfi = list->list.array[0]->qosFlowIdentifier;
                have_qfi = true;
            }
            ASN_STRUCT_FREE(asn_DEF_QosFlowSetupRequestList, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupRequestTransfer, t);
    return have_tnl && have_qfi;
}

std::vector<std::uint8_t> NgapTestGnb::encode_setup_response_transfer(
    std::uint32_t dl_teid, const std::array<std::uint8_t, 4>& dl_ipv4, long qfi) {
    PDUSessionResourceSetupResponseTransfer_t transfer{};
    auto& per_tnl = ::ngap::ensure(transfer.dLQosFlowPerTNLInformation);
    auto& tnl = ::ngap::ensure(per_tnl.uPTransportLayerInformation);
    tnl.present = UPTransportLayerInformation_PR_gTPTunnel;
    auto* tunnel = static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
    const std::uint8_t teid[4] = {static_cast<std::uint8_t>((dl_teid >> 24) & 0xFF),
                                  static_cast<std::uint8_t>((dl_teid >> 16) & 0xFF),
                                  static_cast<std::uint8_t>((dl_teid >> 8) & 0xFF),
                                  static_cast<std::uint8_t>(dl_teid & 0xFF)};
    tunnel->gTP_TEID = make_octet_string(teid, 4);
    tunnel->transportLayerAddress.buf = static_cast<std::uint8_t*>(std::malloc(4));
    std::memcpy(tunnel->transportLayerAddress.buf, dl_ipv4.data(), 4);
    tunnel->transportLayerAddress.size = 4;
    tunnel->transportLayerAddress.bits_unused = 0;
    tnl.choice.gTPTunnel = tunnel;
    auto* flow =
        static_cast<AssociatedQosFlowItem_t*>(std::calloc(1, sizeof(AssociatedQosFlowItem_t)));
    flow->qosFlowIdentifier = qfi;
    ASN_SEQUENCE_ADD(&::ngap::ensure(per_tnl.associatedQosFlowList).list, flow);
    const auto bytes =
        ::ngap::encode_value(&asn_DEF_PDUSessionResourceSetupResponseTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupResponseTransfer, &transfer);
    return bytes;
}

std::vector<std::uint8_t> NgapTestGnb::build_pdu_session_resource_setup_response(
    std::uint64_t amf_ue_id,
    std::uint32_t ran_ue_id,
    long pdu_session_id,
    const std::vector<std::uint8_t>& response_transfer) {
    PDUSessionResourceSetupResponse_t rsp{};

    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, static_cast<unsigned long>(amf_ue_id));
    ::ngap::add_ie(
        rsp.protocolIEs,
        ::ngap::make_ie(
            10 /* id-AMF-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);

    RAN_UE_NGAP_ID_t ran_id = static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id);
    ::ngap::add_ie(
        rsp.protocolIEs,
        ::ngap::make_ie(
            85 /* id-RAN-UE-NGAP-ID */, Criticality_ignore, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));

    PDUSessionResourceSetupListSURes_t list{};
    auto* item = static_cast<PDUSessionResourceSetupItemSURes_t*>(
        std::calloc(1, sizeof(PDUSessionResourceSetupItemSURes_t)));
    item->pDUSessionID = pdu_session_id;
    item->pDUSessionResourceSetupResponseTransfer =
        make_octet_string(response_transfer.data(), response_transfer.size());
    ASN_SEQUENCE_ADD(&list.list, item);
    ::ngap::add_ie(rsp.protocolIEs,
                   ::ngap::make_ie(75 /* id-PDUSessionResourceSetupListSURes */,
                                   Criticality_ignore,
                                   &asn_DEF_PDUSessionResourceSetupListSURes,
                                   &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupListSURes, &list);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = kProcPduSessionResourceSetup;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_PDUSessionResourceSetupResponse;
    pdu.choice.successfulOutcome->value.choice.PDUSessionResourceSetupResponse = rsp;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

NgapTestGnb::PduSummary NgapTestGnb::summarize(const std::vector<std::uint8_t>& pdu_bytes) {
    PduSummary summary;
    if (pdu_bytes.empty()) {
        return summary;
    }
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return summary;
    }
    switch (pdu->present) {
        case NGAP_PDU_PR_initiatingMessage:
            summary.outcome = Outcome::Initiating;
            summary.procedure_code = pdu->choice.initiatingMessage->procedureCode;
            break;
        case NGAP_PDU_PR_successfulOutcome:
            summary.outcome = Outcome::Successful;
            summary.procedure_code = pdu->choice.successfulOutcome->procedureCode;
            break;
        case NGAP_PDU_PR_unsuccessfulOutcome:
            summary.outcome = Outcome::Unsuccessful;
            summary.procedure_code = pdu->choice.unsuccessfulOutcome->procedureCode;
            break;
        default:
            break;
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return summary;
}

std::optional<std::uint32_t>
NgapTestGnb::handover_command_forwarding_teid(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<std::uint32_t> teid;
    if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
        pdu->choice.successfulOutcome->procedureCode == kProcHandoverPreparation) {
        const auto* ie = ::ngap::find_ie(
            pdu->choice.successfulOutcome->value.choice.HandoverCommand.protocolIEs, 59);
        auto* list = ie == nullptr
                         ? nullptr
                         : static_cast<PDUSessionResourceHandoverList_t*>(::ngap::decode_ie_value(
                               &asn_DEF_PDUSessionResourceHandoverList, *ie));
        if (list != nullptr) {
            auto* transfer = static_cast<HandoverCommandTransfer_t*>(
                ::ngap::decode_value(&asn_DEF_HandoverCommandTransfer,
                                     bytes_of(list->list.array[0]->handoverCommandTransfer)));
            if (transfer != nullptr) {
                teid = teid_of(transfer->dLForwardingUP_TNLInformation);
                ASN_STRUCT_FREE(asn_DEF_HandoverCommandTransfer, transfer);
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceHandoverList, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return teid;
}

std::vector<std::uint8_t>
NgapTestGnb::build_path_switch_request(std::uint64_t amf_ue_id,
                                       std::uint32_t ran_ue_id,
                                       std::uint8_t pdu_session_id,
                                       std::uint32_t dl_teid,
                                       const std::array<std::uint8_t, 4>& dl_ipv4) {
    PathSwitchRequest_t request{};
    RAN_UE_NGAP_ID_t ran_id = ran_ue_id;
    ::ngap::add_ie(request.protocolIEs,
                   ::ngap::make_ie(85, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, amf_ue_id);
    ::ngap::add_ie(request.protocolIEs,
                   ::ngap::make_ie(100, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    UserLocationInformation_t uli{};
    fill_user_location(uli);
    ::ngap::add_ie(
        request.protocolIEs,
        ::ngap::make_ie(121, Criticality_ignore, &asn_DEF_UserLocationInformation, &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);
    UESecurityCapabilities_t caps{};
    caps.nRencryptionAlgorithms = make_bit_string_from_uint(0xE000, 16);
    caps.nRintegrityProtectionAlgorithms = make_bit_string_from_uint(0xE000, 16);
    caps.eUTRAencryptionAlgorithms = make_bit_string_from_uint(0, 16);
    caps.eUTRAintegrityProtectionAlgorithms = make_bit_string_from_uint(0, 16);
    ::ngap::add_ie(
        request.protocolIEs,
        ::ngap::make_ie(119, Criticality_ignore, &asn_DEF_UESecurityCapabilities, &caps));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UESecurityCapabilities, &caps);

    PathSwitchRequestTransfer_t transfer{};
    fill_tunnel(::ngap::ensure(transfer.dL_NGU_UP_TNLInformation), dl_teid, dl_ipv4);
    auto* flow = static_cast<QosFlowAcceptedItem_t*>(std::calloc(1, sizeof(QosFlowAcceptedItem_t)));
    flow->qosFlowIdentifier = kAdmittedQfi;
    ASN_SEQUENCE_ADD(&::ngap::ensure(transfer.qosFlowAcceptedList).list, flow);
    const auto transfer_bytes = ::ngap::encode_value(&asn_DEF_PathSwitchRequestTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PathSwitchRequestTransfer, &transfer);
    PDUSessionResourceToBeSwitchedDLList_t list{};
    auto* item = static_cast<PDUSessionResourceToBeSwitchedDLItem_t*>(
        std::calloc(1, sizeof(PDUSessionResourceToBeSwitchedDLItem_t)));
    item->pDUSessionID = pdu_session_id;
    item->pathSwitchRequestTransfer =
        make_octet_string(transfer_bytes.data(), transfer_bytes.size());
    ASN_SEQUENCE_ADD(&list.list, item);
    ::ngap::add_ie(
        request.protocolIEs,
        ::ngap::make_ie(
            76, Criticality_reject, &asn_DEF_PDUSessionResourceToBeSwitchedDLList, &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceToBeSwitchedDLList, &list);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcPathSwitchRequest;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_PathSwitchRequest;
    pdu.choice.initiatingMessage->value.choice.PathSwitchRequest = request;
    const auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::optional<NgapTestGnb::PathSwitchAcknowledgeInfo>
NgapTestGnb::parse_path_switch_acknowledge(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<PathSwitchAcknowledgeInfo> out;
    if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
        pdu->choice.successfulOutcome->procedureCode == kProcPathSwitchRequest) {
        out.emplace();
        const auto* ies =
            pdu->choice.successfulOutcome->value.choice.PathSwitchRequestAcknowledge.protocolIEs;
        read_security_context(ies, out->ncc, out->nh);
        if (const auto* ie = ::ngap::find_ie(ies, 85); ie != nullptr) {
            auto* id = static_cast<RAN_UE_NGAP_ID_t*>(
                ::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
            out->ran_ue_id = id == nullptr ? 0 : static_cast<std::uint32_t>(*id);
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, id);
        }
        const auto* ie = ::ngap::find_ie(ies, 77 /* id-PDUSessionResourceSwitchedList */);
        auto* list = ie == nullptr
                         ? nullptr
                         : static_cast<PDUSessionResourceSwitchedList_t*>(::ngap::decode_ie_value(
                               &asn_DEF_PDUSessionResourceSwitchedList, *ie));
        for (int i = 0; list != nullptr && i < list->list.count; ++i) {
            const auto* item = list->list.array[i];
            out->switched.push_back(static_cast<std::uint8_t>(item->pDUSessionID));
            auto* transfer = static_cast<PathSwitchRequestAcknowledgeTransfer_t*>(
                ::ngap::decode_value(&asn_DEF_PathSwitchRequestAcknowledgeTransfer,
                                     bytes_of(item->pathSwitchRequestAcknowledgeTransfer)));
            if (transfer != nullptr) {
                if (i == 0) {
                    out->ul_teid = teid_of(transfer->uL_NGU_UP_TNLInformation).value_or(0);
                }
                ASN_STRUCT_FREE(asn_DEF_PathSwitchRequestAcknowledgeTransfer, transfer);
            }
        }
        if (list != nullptr) {
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSwitchedList, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

std::optional<std::vector<std::uint8_t>>
NgapTestGnb::ssts_of_amf_configuration_update(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<std::vector<std::uint8_t>> out;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == 0 /* id-AMFConfigurationUpdate */) {
        const auto& message = pdu->choice.initiatingMessage->value.choice.AMFConfigurationUpdate;
        const auto* ie = ::ngap::find_ie(message.protocolIEs, 80 /* id-PLMNSupportList */);
        auto* list = ie == nullptr ? nullptr
                                   : static_cast<PLMNSupportList_t*>(
                                         ::ngap::decode_ie_value(&asn_DEF_PLMNSupportList, *ie));
        if (list != nullptr) {
            out.emplace();
            for (int i = 0; i < list->list.count; ++i) {
                const auto* slices = list->list.array[i]->sliceSupportList;
                for (int k = 0; slices != nullptr && k < slices->list.count; ++k) {
                    out->push_back(slices->list.array[k]->s_NSSAI->sST.buf[0]);
                }
            }
            ASN_STRUCT_FREE(asn_DEF_PLMNSupportList, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

std::vector<std::uint8_t> NgapTestGnb::build_amf_configuration_update_acknowledge() {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    pdu.choice.successfulOutcome->procedureCode = 0; // id-AMFConfigurationUpdate
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    pdu.choice.successfulOutcome->value.present =
        SuccessfulOutcome__value_PR_AMFConfigurationUpdateAcknowledge;
    // Without any IE; the container itself is there.
    pdu.choice.successfulOutcome->value.choice.AMFConfigurationUpdateAcknowledge.protocolIEs =
        static_cast<ConcreteProtocolIE_Container*>(
            std::calloc(1, sizeof(ConcreteProtocolIE_Container)));
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

} // namespace nf_test
