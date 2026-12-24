#include "non3gpp_gateway/n2_messages.hpp"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <AMFName.h>
#include <AMFSetID.h>
#include <AllocationAndRetentionPriority.h>
#include <AssociatedQosFlowItem.h>
#include <AssociatedQosFlowList.h>
#include <BroadcastPLMNItem.h>
#include <BroadcastPLMNList.h>
#include <Cause.h>
#include <DownlinkNASTransport.h>
#include <Dynamic5QIDescriptor.h>
#include <ErrorIndication.h>
#include <GBR-QosInformation.h>
#include <GTPTunnel.h>
#include <GUAMI.h>
#include <GlobalN3IWF-ID.h>
#include <GlobalRANNodeID.h>
#include <GlobalTNGF-ID.h>
#include <InitialContextSetupFailure.h>
#include <InitialContextSetupRequest.h>
#include <InitialContextSetupResponse.h>
#include <InitialUEMessage.h>
#include <InitiatingMessage.h>
#include <N3IWF-ID.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <NGSetupFailure.h>
#include <NGSetupRequest.h>
#include <NGSetupResponse.h>
#include <NonDynamic5QIDescriptor.h>
#include <PDUSessionResourceFailedToModifyItemModRes.h>
#include <PDUSessionResourceFailedToModifyListModRes.h>
#include <PDUSessionResourceFailedToSetupItemCxtRes.h>
#include <PDUSessionResourceFailedToSetupItemSURes.h>
#include <PDUSessionResourceFailedToSetupListCxtRes.h>
#include <PDUSessionResourceFailedToSetupListSURes.h>
#include <PDUSessionResourceItemCxtRelCpl.h>
#include <PDUSessionResourceItemCxtRelReq.h>
#include <PDUSessionResourceListCxtRelCpl.h>
#include <PDUSessionResourceListCxtRelReq.h>
#include <PDUSessionResourceModifyItemModReq.h>
#include <PDUSessionResourceModifyItemModRes.h>
#include <PDUSessionResourceModifyListModReq.h>
#include <PDUSessionResourceModifyListModRes.h>
#include <PDUSessionResourceModifyRequest.h>
#include <PDUSessionResourceModifyRequestTransfer.h>
#include <PDUSessionResourceModifyResponse.h>
#include <PDUSessionResourceModifyResponseTransfer.h>
#include <PDUSessionResourceModifyUnsuccessfulTransfer.h>
#include <PDUSessionResourceReleaseCommand.h>
#include <PDUSessionResourceReleaseResponse.h>
#include <PDUSessionResourceReleaseResponseTransfer.h>
#include <PDUSessionResourceReleasedItemRelRes.h>
#include <PDUSessionResourceReleasedListRelRes.h>
#include <PDUSessionResourceSetupItemCxtReq.h>
#include <PDUSessionResourceSetupItemCxtRes.h>
#include <PDUSessionResourceSetupItemSUReq.h>
#include <PDUSessionResourceSetupItemSURes.h>
#include <PDUSessionResourceSetupListCxtReq.h>
#include <PDUSessionResourceSetupListCxtRes.h>
#include <PDUSessionResourceSetupListSUReq.h>
#include <PDUSessionResourceSetupListSURes.h>
#include <PDUSessionResourceSetupRequest.h>
#include <PDUSessionResourceSetupRequestTransfer.h>
#include <PDUSessionResourceSetupResponse.h>
#include <PDUSessionResourceSetupResponseTransfer.h>
#include <PDUSessionResourceSetupUnsuccessfulTransfer.h>
#include <PDUSessionResourceToReleaseItemRelCmd.h>
#include <PDUSessionResourceToReleaseListRelCmd.h>
#include <PLMNIdentity.h>
#include <PLMNSupportItem.h>
#include <PLMNSupportList.h>
#include <PacketErrorRate.h>
#include <PagingDRX.h>
#include <ProtocolIE-Field.h>
#include <QosCharacteristics.h>
#include <QosFlowAddOrModifyRequestItem.h>
#include <QosFlowAddOrModifyRequestList.h>
#include <QosFlowAddOrModifyResponseItem.h>
#include <QosFlowAddOrModifyResponseList.h>
#include <QosFlowLevelQosParameters.h>
#include <QosFlowListWithCause.h>
#include <QosFlowPerTNLInformation.h>
#include <QosFlowSetupRequestItem.h>
#include <QosFlowSetupRequestList.h>
#include <QosFlowWithCauseItem.h>
#include <RAN-UE-NGAP-ID.h>
#include <RANNodeName.h>
#include <RRCEstablishmentCause.h>
#include <RelativeAMFCapacity.h>
#include <S-NSSAI.h>
#include <SecurityKey.h>
#include <ServedGUAMIItem.h>
#include <ServedGUAMIList.h>
#include <SliceSupportItem.h>
#include <SliceSupportList.h>
#include <SuccessfulOutcome.h>
#include <SupportedTAItem.h>
#include <SupportedTAList.h>
#include <TNGF-ID.h>
#include <UE-NGAP-ID-pair.h>
#include <UE-NGAP-IDs.h>
#include <UEContextReleaseCommand.h>
#include <UEContextReleaseComplete.h>
#include <UEContextReleaseRequest.h>
#include <UEContextRequest.h>
#include <UL-NGU-UP-TNLModifyItem.h>
#include <UL-NGU-UP-TNLModifyList.h>
#include <UPTransportLayerInformation.h>
#include <UnsuccessfulOutcome.h>
#include <UplinkNASTransport.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationN3IWF.h>
#include <UserLocationInformationTNGF.h>
}

namespace non3gpp {
namespace {

using ngap::ensure;
using Container = ConcreteProtocolIE_Container_t;

// ProtocolIE-ID and ProcedureCode of specs/NGAP/ngap-17.9.asn.
constexpr long kIdAmfName = 1, kIdAmfSetId = 3, kIdAmfUeId = 10, kIdCause = 15, kIdDefaultDrx = 21,
               kIdRanNode = 27, kIdNas = 38, kIdFailedModify = 54, kIdFailedSetupCxt = 55,
               kIdFailedSetup = 58, kIdRelCpl = 60, kIdModifyReq = 64, kIdModifyRes = 65,
               kIdReleasedList = 70, kIdSetupCxtReq = 71, kIdSetupCxtRes = 72, kIdSetupReq = 74,
               kIdSetupRes = 75, kIdToRelease = 79, kIdPlmnSupport = 80, kIdRanName = 82,
               kIdRanUeId = 85, kIdCapacity = 86, kIdEstablishment = 90, kIdSecurityKey = 94,
               kIdGuamis = 96, kIdTaList = 102, kIdContextRequest = 112, kIdUeIds = 114,
               kIdLocation = 121, kIdRelReq = 133, kIdFlowsModify = 135, kIdFlowsSetup = 136,
               kIdFlowsRelease = 137, kIdUplinkTunnel = 139, kIdUplinkTunnelModify = 140,
               kIdSelectedPlmn = 174, kIdGlobalTngf = 240, kIdLocationTngf = 244;
constexpr long kProcDownlinkNas = 4, kProcErrorIndication = 9, kProcContextSetup = 14,
               kProcInitialUe = 15, kProcNgSetup = 21, kProcSessionModify = 26,
               kProcSessionRelease = 28, kProcSessionSetup = 29, kProcContextRelease = 41,
               kProcContextReleaseRequest = 42, kProcUplinkNas = 46;

struct Free {
    const asn_TYPE_descriptor_t* type;
    void operator()(void* p) const { ASN_STRUCT_FREE(*type, p); }
};
template <typename T> using Decoded = std::unique_ptr<T, Free>;

template <typename T>
Decoded<T> get(const Container* container, long id, const asn_TYPE_descriptor_t& type) {
    const auto* ie = ngap::find_ie(container, id);
    return Decoded<T>(ie ? static_cast<T*>(ngap::decode_ie_value(&type, *ie)) : nullptr,
                      Free{&type});
}
template <typename T>
Decoded<T> get(const OCTET_STRING_t& data, const asn_TYPE_descriptor_t& type) {
    return Decoded<T>(static_cast<T*>(ngap::decode_value(&type, {data.buf, data.buf + data.size})),
                      Free{&type});
}
template <typename T> T* make() {
    auto* p = static_cast<T*>(std::calloc(1, sizeof(T)));
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}

template <typename String> void set(String& out, const std::uint8_t* data, std::size_t size) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(size ? size : 1));
    if (out.buf == nullptr) {
        throw std::bad_alloc();
    }
    std::memcpy(out.buf, data, size);
    out.size = static_cast<decltype(out.size)>(size);
}
template <typename String, typename Data> void set(String& out, const Data& data) {
    set(out, reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
}
std::array<std::uint8_t, 4> octets(std::uint32_t v) {
    return {static_cast<std::uint8_t>(v >> 24),
            static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 8),
            static_cast<std::uint8_t>(v)};
}
Bytes bytes(const OCTET_STRING_t& s) {
    return s.buf ? Bytes(s.buf, s.buf + s.size) : Bytes{};
}
template <std::size_t N> bool copy(const OCTET_STRING_t& s, std::array<std::uint8_t, N>& out) {
    if (s.size != N) {
        return false;
    }
    std::memcpy(out.data(), s.buf, N);
    return true;
}

// Adds an IE whose value is built by `fill`, and frees the value.
template <typename T, typename Fill>
void add(Container*& out, long id, long criticality, const asn_TYPE_descriptor_t& type, Fill fill) {
    T value{};
    fill(value);
    ngap::add_ie(out, ngap::make_ie(id, criticality, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}
void add_ids(Container*& out, Ids ids, long criticality) {
    add<AMF_UE_NGAP_ID_t>(out, kIdAmfUeId, criticality, asn_DEF_AMF_UE_NGAP_ID, [&](auto& v) {
        asn_ulong2INTEGER(&v, ids.amf);
    });
    add<RAN_UE_NGAP_ID_t>(
        out, kIdRanUeId, criticality, asn_DEF_RAN_UE_NGAP_ID, [&](auto& v) { v = ids.ran; });
}
void set_cause(Cause_t& out, long cause) {
    out.present = Cause_PR_radioNetwork;
    out.choice.radioNetwork = cause;
}
void add_cause(Container*& out, long cause) {
    add<Cause_t>(
        out, kIdCause, Criticality_ignore, asn_DEF_Cause, [&](auto& v) { set_cause(v, cause); });
}
void set_address(TransportLayerAddress_t& out, std::uint32_t ip) {
    set(out, octets(ip));
    out.bits_unused = 0;
}
void add_location(Container*& out, const Node& node, const Location& at, long criticality) {
    add<UserLocationInformation_t>(
        out, kIdLocation, criticality, asn_DEF_UserLocationInformation, [&](auto& v) {
            const std::array<std::uint8_t, 2> port{static_cast<std::uint8_t>(at.port >> 8),
                                                   static_cast<std::uint8_t>(at.port)};
            if (!node.trusted) {
                v.present = UserLocationInformation_PR_userLocationInformationN3IWF;
                auto& n3iwf = ensure(v.choice.userLocationInformationN3IWF);
                set_address(n3iwf.iPAddress, at.ip);
                set(n3iwf.portNumber, port);
                return;
            }
            v.present = UserLocationInformation_PR_choice_Extensions;
            auto& extension = ensure(v.choice.choice_Extensions);
            extension.id = kIdLocationTngf;
            extension.criticality = Criticality_ignore;
            extension.value.present =
                UserLocationInformation_ExtIEs__value_PR_UserLocationInformationTNGF;
            auto& tngf = extension.value.choice.UserLocationInformationTNGF;
            set(tngf.tNAP_ID, at.tnap_id);
            set_address(tngf.iPAddress, at.ip);
            if (at.port != 0) {
                set(ensure(tngf.portNumber), port);
            }
        });
}
void add_nas(Container*& out, const Bytes& nas) {
    add<NAS_PDU_t>(out, kIdNas, Criticality_reject, asn_DEF_NAS_PDU, [&](auto& v) { set(v, nas); });
}

Bytes finish(NGAP_PDU_t& pdu) {
    auto out = ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    if (out.empty()) {
        throw std::logic_error("an NGAP message could not be encoded");
    }
    return out;
}
// NOLINTBEGIN(cppcoreguidelines-macro-usage): the generated names differ only in the message
#define NON3GPP_NGAP(Direction, direction, Message, procedure, crit, message)                      \
    [&] {                                                                                          \
        NGAP_PDU_t pdu{};                                                                          \
        pdu.present = NGAP_PDU_PR_##direction;                                                     \
        auto& body = ensure(pdu.choice.direction);                                                 \
        body.procedureCode = procedure;                                                            \
        body.criticality = crit;                                                                   \
        body.value.present = Direction##__value_PR_##Message;                                      \
        body.value.choice.Message = message;                                                       \
        return finish(pdu);                                                                        \
    }()
// NOLINTEND(cppcoreguidelines-macro-usage)

void set_tunnel(UPTransportLayerInformation_t& out, const Tunnel& tunnel) {
    out.present = UPTransportLayerInformation_PR_gTPTunnel;
    auto& gtp = ensure(out.choice.gTPTunnel);
    set_address(gtp.transportLayerAddress, tunnel.ip);
    set(gtp.gTP_TEID, octets(tunnel.teid));
}
std::optional<Tunnel> tunnel(const UPTransportLayerInformation_t* info) {
    if (info == nullptr || info->present != UPTransportLayerInformation_PR_gTPTunnel ||
        info->choice.gTPTunnel == nullptr) {
        return std::nullopt;
    }
    const auto& gtp = *info->choice.gTPTunnel;
    // 4 octets, or 20 with an IPv6 address after them (TS 38.414 5.1).
    if ((gtp.transportLayerAddress.size != 4 && gtp.transportLayerAddress.size != 20) ||
        gtp.gTP_TEID.size != 4) {
        return std::nullopt;
    }
    return Tunnel{.ip = ike::get32({gtp.transportLayerAddress.buf, 4}, 0),
                  .teid = ike::get32({gtp.gTP_TEID.buf, 4}, 0)};
}

void set_failed_flows(QosFlowListWithCause_t*& out, const SessionResult& result) {
    for (const auto qfi : result.failed_flows) {
        auto* item = make<QosFlowWithCauseItem_t>();
        item->qosFlowIdentifier = qfi;
        set_cause(ensure(item->cause), result.cause);
        ASN_SEQUENCE_ADD(&ensure(out).list, item);
    }
}
Bytes setup_transfer(const SessionResult& result) {
    PDUSessionResourceSetupResponseTransfer_t transfer{};
    auto& flows = ensure(transfer.dLQosFlowPerTNLInformation);
    set_tunnel(ensure(flows.uPTransportLayerInformation), *result.downlink);
    ensure(flows.associatedQosFlowList);
    for (const auto qfi : result.flows) {
        auto* item = make<AssociatedQosFlowItem_t>();
        item->qosFlowIdentifier = qfi;
        ASN_SEQUENCE_ADD(&flows.associatedQosFlowList->list, item);
    }
    set_failed_flows(transfer.qosFlowFailedToSetupList, result);
    auto out = ngap::encode_value(&asn_DEF_PDUSessionResourceSetupResponseTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupResponseTransfer, &transfer);
    return out;
}
Bytes setup_failure_transfer(long cause) {
    PDUSessionResourceSetupUnsuccessfulTransfer_t transfer{};
    set_cause(ensure(transfer.cause), cause);
    auto out = ngap::encode_value(&asn_DEF_PDUSessionResourceSetupUnsuccessfulTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupUnsuccessfulTransfer, &transfer);
    return out;
}

// The lists of the sessions that are there and of those that failed.
template <typename OkList, typename OkItem, typename FailedList, typename FailedItem>
void add_setup_results(Container*& out,
                       const std::vector<SessionResult>& sessions,
                       long id_ok,
                       const asn_TYPE_descriptor_t& ok_type,
                       long id_failed,
                       const asn_TYPE_descriptor_t& failed_type) {
    const auto list =
        [&]<typename List, typename Item>(long id, const asn_TYPE_descriptor_t& type, bool ok) {
            add<List>(out, id, Criticality_ignore, type, [&](auto& v) {
                for (const auto& session : sessions) {
                    if (session.downlink.has_value() != ok) {
                        continue;
                    }
                    auto* item = make<Item>();
                    item->pDUSessionID = session.id;
                    if constexpr (std::is_same_v<Item, OkItem>) {
                        set(item->pDUSessionResourceSetupResponseTransfer, setup_transfer(session));
                    } else {
                        set(item->pDUSessionResourceSetupUnsuccessfulTransfer,
                            setup_failure_transfer(session.cause));
                    }
                    ASN_SEQUENCE_ADD(&v.list, item);
                }
            });
        };
    std::size_t good = 0;
    for (const auto& session : sessions) {
        good += session.downlink.has_value();
    }
    if (good > 0) {
        list.template operator()<OkList, OkItem>(id_ok, ok_type, true);
    }
    if (good < sessions.size()) {
        list.template operator()<FailedList, FailedItem>(id_failed, failed_type, false);
    }
}

// TS 23.501 V19.8.0 table 5.7.4-1: resource type, priority, delay (ms), error rate, window (ms).
ike::eap::QosInfo::Characteristics standard_qos(long five_qi) {
    struct Row {
        long five_qi;
        std::uint8_t type, priority;
        std::uint16_t delay;
        std::uint8_t exponent;
    };
    static constexpr std::array<Row, 18> kRows{{
        {1, 0, 20, 100, 2},
        {2, 0, 40, 150, 3},
        {3, 0, 30, 50, 3},
        {4, 0, 50, 300, 6},
        {65, 0, 7, 75, 2},
        {66, 0, 20, 100, 2},
        {67, 0, 15, 100, 3},
        {75, 0, 25, 50, 2},
        {71, 0, 56, 150, 6},
        {72, 0, 56, 300, 4},
        {73, 0, 56, 300, 8},
        {74, 0, 56, 500, 8},
        {76, 0, 56, 500, 4},
        {5, 2, 10, 100, 6},
        {6, 2, 60, 300, 6},
        {7, 2, 70, 100, 3},
        {8, 2, 80, 300, 6},
        {9, 2, 90, 300, 6},
    }};
    ike::eap::QosInfo::Characteristics out; // of 5QI 9 for one that is not in the table
    out.priority = 90;
    for (const auto& row : kRows) {
        if (row.five_qi == five_qi) {
            out.resource_type = row.type;
            out.priority = row.priority;
            out.delay_budget_half_ms = static_cast<std::uint16_t>(row.delay * 2);
            out.error_exponent = row.exponent;
        }
    }
    return out;
}
std::uint64_t rate(const BitRate_t& v) {
    unsigned long out = 0;
    return asn_INTEGER2ulong(&v, &out) == 0 ? out : 0;
}
ike::eap::QosInfo::Characteristics characteristics(const QosFlowLevelQosParameters_t* p) {
    if (p == nullptr || p->qosCharacteristics == nullptr) {
        return standard_qos(9);
    }
    ike::eap::QosInfo::Characteristics out;
    const auto& q = *p->qosCharacteristics;
    if (q.present == QosCharacteristics_PR_nonDynamic5QI && q.choice.nonDynamic5QI != nullptr) {
        const auto& d = *q.choice.nonDynamic5QI;
        out = standard_qos(d.fiveQI);
        if (d.priorityLevelQos != nullptr) {
            out.priority = static_cast<std::uint8_t>(*d.priorityLevelQos);
        }
    } else if (q.present == QosCharacteristics_PR_dynamic5QI && q.choice.dynamic5QI != nullptr) {
        const auto& d = *q.choice.dynamic5QI;
        out.resource_type =
            p->gBR_QosInformation == nullptr                                                 ? 2
            : d.delayCritical != nullptr && *d.delayCritical == DelayCritical_delay_critical ? 1
                                                                                             : 0;
        out.priority = static_cast<std::uint8_t>(d.priorityLevelQos);
        out.delay_budget_half_ms = static_cast<std::uint16_t>(d.packetDelayBudget);
        if (d.packetErrorRate != nullptr) {
            out.error_scalar = static_cast<std::uint8_t>(d.packetErrorRate->pERScalar);
            out.error_exponent = static_cast<std::uint8_t>(d.packetErrorRate->pERExponent);
        }
        if (d.averagingWindow != nullptr) { // in ms
            out.averaging_window_half_ms = static_cast<std::uint16_t>(*d.averagingWindow * 2);
        }
        if (d.maximumDataBurstVolume != nullptr) {
            out.burst_octets = static_cast<std::uint16_t>(*d.maximumDataBurstVolume);
        }
    }
    if (p->gBR_QosInformation != nullptr) {
        out.mfbr_dl = rate(p->gBR_QosInformation->maximumFlowBitRateDL);
        out.mfbr_ul = rate(p->gBR_QosInformation->maximumFlowBitRateUL);
        out.gfbr_dl = rate(p->gBR_QosInformation->guaranteedFlowBitRateDL);
        out.gfbr_ul = rate(p->gBR_QosInformation->guaranteedFlowBitRateUL);
    }
    return out;
}

// False when the transfer is not readable or has something that is needed missing.
bool read_setup_transfer(const OCTET_STRING_t& data, SessionRequest& out) {
    const auto transfer = get<PDUSessionResourceSetupRequestTransfer_t>(
        data, asn_DEF_PDUSessionResourceSetupRequestTransfer);
    if (!transfer) {
        return false;
    }
    const Container* ies = transfer->protocolIEs;
    out.uplink = tunnel(get<UPTransportLayerInformation_t>(
                            ies, kIdUplinkTunnel, asn_DEF_UPTransportLayerInformation)
                            .get());
    const auto flows =
        get<QosFlowSetupRequestList_t>(ies, kIdFlowsSetup, asn_DEF_QosFlowSetupRequestList);
    if (!out.uplink || !flows) {
        return false;
    }
    for (int i = 0; i < flows->list.count; ++i) {
        const auto& item = *flows->list.array[i];
        out.flows.push_back({.qfi = static_cast<std::uint8_t>(item.qosFlowIdentifier),
                             .qos = characteristics(item.qosFlowLevelQosParameters)});
    }
    return !out.flows.empty();
}
bool read_modify_transfer(const OCTET_STRING_t& data, SessionRequest& out) {
    const auto transfer = get<PDUSessionResourceModifyRequestTransfer_t>(
        data, asn_DEF_PDUSessionResourceModifyRequestTransfer);
    if (!transfer) {
        return false;
    }
    const Container* ies = transfer->protocolIEs;
    if (const auto tunnels = get<UL_NGU_UP_TNLModifyList_t>(
            ies, kIdUplinkTunnelModify, asn_DEF_UL_NGU_UP_TNLModifyList);
        tunnels && tunnels->list.count > 0) {
        out.uplink = tunnel(tunnels->list.array[0]->uL_NGU_UP_TNLInformation);
    }
    if (const auto flows = get<QosFlowAddOrModifyRequestList_t>(
            ies, kIdFlowsModify, asn_DEF_QosFlowAddOrModifyRequestList)) {
        for (int i = 0; i < flows->list.count; ++i) {
            const auto& item = *flows->list.array[i];
            out.flows.push_back({.qfi = static_cast<std::uint8_t>(item.qosFlowIdentifier),
                                 .qos = characteristics(item.qosFlowLevelQosParameters)});
        }
    }
    if (const auto flows =
            get<QosFlowListWithCause_t>(ies, kIdFlowsRelease, asn_DEF_QosFlowListWithCause)) {
        for (int i = 0; i < flows->list.count; ++i) {
            out.flows_to_release.push_back(
                static_cast<std::uint8_t>(flows->list.array[i]->qosFlowIdentifier));
        }
    }
    return true;
}
template <typename List> void read_setup_list(const List* list, std::vector<SessionRequest>& out) {
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        const auto& item = *list->list.array[i];
        SessionRequest request{.id = static_cast<std::uint8_t>(item.pDUSessionID),
                               .nas = {},
                               .uplink = {},
                               .flows = {},
                               .flows_to_release = {}};
        if constexpr (requires { item.pDUSessionNAS_PDU; }) {
            if (item.pDUSessionNAS_PDU != nullptr) {
                request.nas = bytes(*item.pDUSessionNAS_PDU);
            }
        } else if (item.nAS_PDU != nullptr) {
            request.nas = bytes(*item.nAS_PDU);
        }
        if (!read_setup_transfer(item.pDUSessionResourceSetupRequestTransfer, request)) {
            request.uplink.reset(); // the session is refused, the others go on
        }
        out.push_back(std::move(request));
    }
}

std::string cause_text(const Container* ies) {
    const auto cause = get<Cause_t>(ies, kIdCause, asn_DEF_Cause);
    if (!cause) {
        return "no cause";
    }
    switch (cause->present) {
        case Cause_PR_radioNetwork:
            return "radioNetwork " + std::to_string(cause->choice.radioNetwork);
        case Cause_PR_transport:
            return "transport " + std::to_string(cause->choice.transport);
        case Cause_PR_nas:
            return "nas " + std::to_string(cause->choice.nas);
        case Cause_PR_protocol:
            return "protocol " + std::to_string(cause->choice.protocol);
        case Cause_PR_misc:
            return "misc " + std::to_string(cause->choice.misc);
        default:
            return "another cause";
    }
}
void read_ids(const Container* ies, Downlink& out) {
    if (const auto id = get<AMF_UE_NGAP_ID_t>(ies, kIdAmfUeId, asn_DEF_AMF_UE_NGAP_ID)) {
        unsigned long value = 0;
        asn_INTEGER2ulong(id.get(), &value);
        out.amf_ue_id = value;
    }
    if (const auto id = get<RAN_UE_NGAP_ID_t>(ies, kIdRanUeId, asn_DEF_RAN_UE_NGAP_ID)) {
        out.ran_ue_id = static_cast<std::uint32_t>(*id);
    }
}
void read_nas(const Container* ies, Downlink& out) {
    if (const auto nas = get<NAS_PDU_t>(ies, kIdNas, asn_DEF_NAS_PDU)) {
        out.nas = bytes(*nas);
    }
}
void read_slices(const SliceSupportList_t* list, std::vector<Snssai>& out) {
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        const auto* s = list->list.array[i]->s_NSSAI;
        if (s == nullptr || s->sST.size != 1) {
            continue;
        }
        Snssai slice{.sst = s->sST.buf[0], .sd = {}};
        if (s->sD != nullptr) {
            std::array<std::uint8_t, 3> sd{};
            if (copy(*s->sD, sd)) {
                slice.sd = sd;
            }
        }
        out.push_back(slice);
    }
}
void read_amf(const Container* ies, AmfInfo& out) {
    if (const auto name = get<AMFName_t>(ies, kIdAmfName, asn_DEF_AMFName)) {
        out.name.assign(reinterpret_cast<const char*>(name->buf), name->size);
    }
    if (const auto capacity =
            get<RelativeAMFCapacity_t>(ies, kIdCapacity, asn_DEF_RelativeAMFCapacity)) {
        out.capacity = *capacity;
    }
    if (const auto list = get<ServedGUAMIList_t>(ies, kIdGuamis, asn_DEF_ServedGUAMIList)) {
        for (int i = 0; i < list->list.count; ++i) {
            const auto* g = list->list.array[i]->gUAMI;
            if (g == nullptr || g->pLMNIdentity.size != 3 || g->aMFRegionID.size != 1 ||
                g->aMFSetID.size != 2 || g->aMFPointer.size != 1) {
                continue;
            }
            Bytes guami = bytes(g->pLMNIdentity);
            guami.push_back(g->aMFRegionID.buf[0]);
            guami.push_back(g->aMFSetID.buf[0]);
            guami.push_back(
                static_cast<std::uint8_t>((g->aMFSetID.buf[1] & 0xC0) | g->aMFPointer.buf[0] >> 2));
            out.guamis.push_back(std::move(guami));
        }
    }
    if (const auto list = get<PLMNSupportList_t>(ies, kIdPlmnSupport, asn_DEF_PLMNSupportList)) {
        for (int i = 0; i < list->list.count; ++i) {
            AmfInfo::Plmn plmn;
            if (copy(list->list.array[i]->pLMNIdentity, plmn.plmn)) {
                read_slices(list->list.array[i]->sliceSupportList, plmn.slices);
                out.plmns.push_back(std::move(plmn));
            }
        }
    }
}

} // namespace

std::array<std::uint8_t, 3> plmn_octets(const std::string& mcc, const std::string& mnc) {
    const auto digits = [](const std::string& s) {
        return s.find_first_not_of("0123456789") == std::string::npos;
    };
    if (mcc.size() != 3 || mnc.size() < 2 || mnc.size() > 3 || !digits(mcc) || !digits(mnc)) {
        throw std::invalid_argument("not a PLMN: " + mcc + "/" + mnc);
    }
    const auto d = [](char c) { return static_cast<unsigned>(c - '0'); };
    const unsigned third = mnc.size() == 3 ? d(mnc[2]) : 15U;
    return {static_cast<std::uint8_t>(d(mcc[1]) << 4 | d(mcc[0])),
            static_cast<std::uint8_t>(third << 4 | d(mcc[2])),
            static_cast<std::uint8_t>(d(mnc[1]) << 4 | d(mnc[0]))};
}

std::optional<Downlink> decode_downlink(const Bytes& data) {
    const Decoded<NGAP_PDU_t> pdu(ngap::decode_pdu(data), Free{&asn_DEF_NGAP_PDU});
    if (!pdu) {
        return std::nullopt;
    }
    Downlink out;
    using Kind = Downlink::Kind;
    if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
        const auto& message = *pdu->choice.successfulOutcome;
        out.procedure = message.procedureCode;
        if (message.value.present == SuccessfulOutcome__value_PR_NGSetupResponse) {
            out.kind = Kind::SetupAccepted;
            read_amf(message.value.choice.NGSetupResponse.protocolIEs, out.amf);
        }
        return out;
    }
    if (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome) {
        const auto& message = *pdu->choice.unsuccessfulOutcome;
        out.procedure = message.procedureCode;
        if (message.value.present == UnsuccessfulOutcome__value_PR_NGSetupFailure) {
            out.kind = Kind::SetupRefused;
            out.cause = cause_text(message.value.choice.NGSetupFailure.protocolIEs);
        }
        return out;
    }
    if (pdu->present != NGAP_PDU_PR_initiatingMessage) {
        return std::nullopt;
    }
    const auto& message = *pdu->choice.initiatingMessage;
    const auto& value = message.value;
    out.procedure = message.procedureCode;
    switch (value.present) {
        case InitiatingMessage__value_PR_DownlinkNASTransport: {
            const Container* ies = value.choice.DownlinkNASTransport.protocolIEs;
            out.kind = Kind::Nas;
            read_ids(ies, out);
            read_nas(ies, out);
            break;
        }
        case InitiatingMessage__value_PR_InitialContextSetupRequest: {
            const Container* ies = value.choice.InitialContextSetupRequest.protocolIEs;
            out.kind = Kind::ContextSetup;
            read_ids(ies, out);
            read_nas(ies, out);
            if (const auto key = get<SecurityKey_t>(ies, kIdSecurityKey, asn_DEF_SecurityKey);
                key && key->size == 32) {
                out.key.assign(key->buf, key->buf + 32);
            }
            read_setup_list(get<PDUSessionResourceSetupListCxtReq_t>(
                                ies, kIdSetupCxtReq, asn_DEF_PDUSessionResourceSetupListCxtReq)
                                .get(),
                            out.sessions);
            break;
        }
        case InitiatingMessage__value_PR_PDUSessionResourceSetupRequest: {
            const Container* ies = value.choice.PDUSessionResourceSetupRequest.protocolIEs;
            out.kind = Kind::SessionSetup;
            read_ids(ies, out);
            read_nas(ies, out);
            read_setup_list(get<PDUSessionResourceSetupListSUReq_t>(
                                ies, kIdSetupReq, asn_DEF_PDUSessionResourceSetupListSUReq)
                                .get(),
                            out.sessions);
            break;
        }
        case InitiatingMessage__value_PR_PDUSessionResourceModifyRequest: {
            const Container* ies = value.choice.PDUSessionResourceModifyRequest.protocolIEs;
            out.kind = Kind::SessionModify;
            read_ids(ies, out);
            const auto list = get<PDUSessionResourceModifyListModReq_t>(
                ies, kIdModifyReq, asn_DEF_PDUSessionResourceModifyListModReq);
            for (int i = 0; list && i < list->list.count; ++i) {
                const auto& item = *list->list.array[i];
                SessionRequest request{.id = static_cast<std::uint8_t>(item.pDUSessionID),
                                       .nas = item.nAS_PDU ? bytes(*item.nAS_PDU) : Bytes{},
                                       .uplink = {},
                                       .flows = {},
                                       .flows_to_release = {}};
                read_modify_transfer(item.pDUSessionResourceModifyRequestTransfer, request);
                out.sessions.push_back(std::move(request));
            }
            break;
        }
        case InitiatingMessage__value_PR_PDUSessionResourceReleaseCommand: {
            const Container* ies = value.choice.PDUSessionResourceReleaseCommand.protocolIEs;
            out.kind = Kind::SessionRelease;
            read_ids(ies, out);
            read_nas(ies, out);
            const auto list = get<PDUSessionResourceToReleaseListRelCmd_t>(
                ies, kIdToRelease, asn_DEF_PDUSessionResourceToReleaseListRelCmd);
            for (int i = 0; list && i < list->list.count; ++i) {
                out.released_sessions.push_back(
                    static_cast<std::uint8_t>(list->list.array[i]->pDUSessionID));
            }
            break;
        }
        case InitiatingMessage__value_PR_UEContextReleaseCommand: {
            const Container* ies = value.choice.UEContextReleaseCommand.protocolIEs;
            out.kind = Kind::ContextRelease;
            out.cause = cause_text(ies);
            const auto ids = get<UE_NGAP_IDs_t>(ies, kIdUeIds, asn_DEF_UE_NGAP_IDs);
            unsigned long amf_id = 0;
            if (ids && ids->present == UE_NGAP_IDs_PR_uE_NGAP_ID_pair &&
                ids->choice.uE_NGAP_ID_pair != nullptr) {
                asn_INTEGER2ulong(&ids->choice.uE_NGAP_ID_pair->aMF_UE_NGAP_ID, &amf_id);
                out.ran_ue_id =
                    static_cast<std::uint32_t>(ids->choice.uE_NGAP_ID_pair->rAN_UE_NGAP_ID);
            } else if (ids && ids->present == UE_NGAP_IDs_PR_aMF_UE_NGAP_ID) {
                asn_INTEGER2ulong(&ids->choice.aMF_UE_NGAP_ID, &amf_id);
            }
            out.amf_ue_id = amf_id;
            break;
        }
        case InitiatingMessage__value_PR_ErrorIndication: {
            const Container* ies = value.choice.ErrorIndication.protocolIEs;
            out.kind = Kind::ErrorIndication;
            out.cause = cause_text(ies);
            read_ids(ies, out);
            break;
        }
        default:
            break;
    }
    return out;
}

Bytes ng_setup_request(const Node& node) {
    NGSetupRequest_t message{};
    add<GlobalRANNodeID_t>(
        message.protocolIEs, kIdRanNode, Criticality_reject, asn_DEF_GlobalRANNodeID, [&](auto& v) {
            if (!node.trusted) {
                v.present = GlobalRANNodeID_PR_globalN3IWF_ID;
                auto& global = ensure(v.choice.globalN3IWF_ID);
                set(global.pLMNIdentity, node.plmn);
                auto& id = ensure(global.n3IWF_ID);
                id.present = N3IWF_ID_PR_n3IWF_ID;
                set(id.choice.n3IWF_ID, octets(node.id << 16).data(), 2);
                return;
            }
            v.present = GlobalRANNodeID_PR_choice_Extensions;
            auto& extension = ensure(v.choice.choice_Extensions);
            extension.id = kIdGlobalTngf;
            extension.criticality = Criticality_reject;
            extension.value.present = GlobalRANNodeID_ExtIEs__value_PR_GlobalTNGF_ID;
            auto& global = extension.value.choice.GlobalTNGF_ID;
            set(global.pLMNIdentity, node.plmn);
            auto& id = ensure(global.tNGF_ID);
            id.present = TNGF_ID_PR_tNGF_ID;
            set(id.choice.tNGF_ID, octets(node.id));
        });
    if (!node.name.empty()) {
        add<RANNodeName_t>(
            message.protocolIEs, kIdRanName, Criticality_ignore, asn_DEF_RANNodeName, [&](auto& v) {
                set(v, node.name);
            });
    }
    add<SupportedTAList_t>(
        message.protocolIEs, kIdTaList, Criticality_reject, asn_DEF_SupportedTAList, [&](auto& v) {
            for (const auto& area : node.areas) {
                auto* item = make<SupportedTAItem_t>();
                set(item->tAC, area.tac);
                auto* plmn = make<BroadcastPLMNItem_t>();
                set(plmn->pLMNIdentity, node.plmn);
                for (const auto& slice : area.slices) {
                    auto* support = make<SliceSupportItem_t>();
                    auto& s = ensure(support->s_NSSAI);
                    set(s.sST, &slice.sst, 1);
                    if (slice.sd) {
                        set(ensure(s.sD), *slice.sd);
                    }
                    ASN_SEQUENCE_ADD(&ensure(plmn->tAISliceSupportList).list, support);
                }
                ASN_SEQUENCE_ADD(&ensure(item->broadcastPLMNList).list, plmn);
                ASN_SEQUENCE_ADD(&v.list, item);
            }
        });
    // Mandatory; TS 29.413 5.3: the AMF ignores it.
    add<PagingDRX_t>(
        message.protocolIEs, kIdDefaultDrx, Criticality_ignore, asn_DEF_PagingDRX, [&](auto& v) {
            v = PagingDRX_v128;
        });
    return NON3GPP_NGAP(InitiatingMessage,
                        initiatingMessage,
                        NGSetupRequest,
                        kProcNgSetup,
                        Criticality_reject,
                        message);
}

Bytes initial_ue_message(const Node& node,
                         std::uint32_t ran_ue_id,
                         const Bytes& nas,
                         const Location& location,
                         std::uint8_t cause,
                         const std::optional<Bytes>& selected_plmn,
                         const std::optional<Bytes>& guami) {
    InitialUEMessage_t message{};
    add<RAN_UE_NGAP_ID_t>(
        message.protocolIEs, kIdRanUeId, Criticality_reject, asn_DEF_RAN_UE_NGAP_ID, [&](auto& v) {
            v = ran_ue_id;
        });
    add_nas(message.protocolIEs, nas);
    add_location(message.protocolIEs, node, location, Criticality_reject);
    add<RRCEstablishmentCause_t>(message.protocolIEs,
                                 kIdEstablishment,
                                 Criticality_ignore,
                                 asn_DEF_RRCEstablishmentCause,
                                 [&](auto& v) {
                                     switch (cause) { // TS 24.502 table 9.2.2-1
                                         case 0:
                                             v = RRCEstablishmentCause_emergency;
                                             break;
                                         case 1:
                                             v = RRCEstablishmentCause_highPriorityAccess;
                                             break;
                                         case 3:
                                             v = RRCEstablishmentCause_mo_Signalling;
                                             break;
                                         case 8:
                                             v = RRCEstablishmentCause_mps_PriorityAccess;
                                             break;
                                         case 9:
                                             v = RRCEstablishmentCause_mcs_PriorityAccess;
                                             break;
                                         case 10:
                                             v = RRCEstablishmentCause_mo_SMS;
                                             break;
                                         case 11:
                                             v = RRCEstablishmentCause_mo_VoiceCall;
                                             break;
                                         case 12:
                                             v = RRCEstablishmentCause_mo_VideoCall;
                                             break;
                                         default:
                                             v = RRCEstablishmentCause_mo_Data;
                                     }
                                 });
    if (guami && guami->size() == 6) {
        add<AMFSetID_t>(
            message.protocolIEs, kIdAmfSetId, Criticality_ignore, asn_DEF_AMFSetID, [&](auto& v) {
                const std::array<std::uint8_t, 2> set_id{
                    (*guami)[4], static_cast<std::uint8_t>((*guami)[5] & 0xC0)};
                set(v, set_id);
                v.bits_unused = 6;
            });
    }
    // The gateway always needs the context: without its key there is no IPsec.
    add<UEContextRequest_t>(message.protocolIEs,
                            kIdContextRequest,
                            Criticality_ignore,
                            asn_DEF_UEContextRequest,
                            [&](auto& v) { v = UEContextRequest_requested; });
    if (selected_plmn && selected_plmn->size() == 3) {
        add<PLMNIdentity_t>(message.protocolIEs,
                            kIdSelectedPlmn,
                            Criticality_ignore,
                            asn_DEF_PLMNIdentity,
                            [&](auto& v) { set(v, *selected_plmn); });
    }
    return NON3GPP_NGAP(InitiatingMessage,
                        initiatingMessage,
                        InitialUEMessage,
                        kProcInitialUe,
                        Criticality_ignore,
                        message);
}

Bytes uplink_nas_transport(const Node& node, Ids ids, const Bytes& nas, const Location& location) {
    UplinkNASTransport_t message{};
    add_ids(message.protocolIEs, ids, Criticality_reject);
    add_nas(message.protocolIEs, nas);
    add_location(message.protocolIEs, node, location, Criticality_ignore);
    return NON3GPP_NGAP(InitiatingMessage,
                        initiatingMessage,
                        UplinkNASTransport,
                        kProcUplinkNas,
                        Criticality_ignore,
                        message);
}

Bytes context_setup_response(Ids ids, const std::vector<SessionResult>& sessions) {
    InitialContextSetupResponse_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    add_setup_results<PDUSessionResourceSetupListCxtRes_t,
                      PDUSessionResourceSetupItemCxtRes_t,
                      PDUSessionResourceFailedToSetupListCxtRes_t,
                      PDUSessionResourceFailedToSetupItemCxtRes_t>(
        message.protocolIEs,
        sessions,
        kIdSetupCxtRes,
        asn_DEF_PDUSessionResourceSetupListCxtRes,
        kIdFailedSetupCxt,
        asn_DEF_PDUSessionResourceFailedToSetupListCxtRes);
    return NON3GPP_NGAP(SuccessfulOutcome,
                        successfulOutcome,
                        InitialContextSetupResponse,
                        kProcContextSetup,
                        Criticality_reject,
                        message);
}

Bytes context_setup_failure(Ids ids, long cause) {
    InitialContextSetupFailure_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    add_cause(message.protocolIEs, cause);
    return NON3GPP_NGAP(UnsuccessfulOutcome,
                        unsuccessfulOutcome,
                        InitialContextSetupFailure,
                        kProcContextSetup,
                        Criticality_reject,
                        message);
}

Bytes session_setup_response(Ids ids, const std::vector<SessionResult>& sessions) {
    PDUSessionResourceSetupResponse_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    add_setup_results<PDUSessionResourceSetupListSURes_t,
                      PDUSessionResourceSetupItemSURes_t,
                      PDUSessionResourceFailedToSetupListSURes_t,
                      PDUSessionResourceFailedToSetupItemSURes_t>(
        message.protocolIEs,
        sessions,
        kIdSetupRes,
        asn_DEF_PDUSessionResourceSetupListSURes,
        kIdFailedSetup,
        asn_DEF_PDUSessionResourceFailedToSetupListSURes);
    return NON3GPP_NGAP(SuccessfulOutcome,
                        successfulOutcome,
                        PDUSessionResourceSetupResponse,
                        kProcSessionSetup,
                        Criticality_reject,
                        message);
}

Bytes session_modify_response(Ids ids, const std::vector<SessionResult>& sessions) {
    PDUSessionResourceModifyResponse_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    const auto any = [&](bool ok) {
        for (const auto& session : sessions) {
            if (session.downlink.has_value() == ok) {
                return true;
            }
        }
        return false;
    };
    if (any(true)) {
        add<PDUSessionResourceModifyListModRes_t>(
            message.protocolIEs,
            kIdModifyRes,
            Criticality_ignore,
            asn_DEF_PDUSessionResourceModifyListModRes,
            [&](auto& v) {
                for (const auto& session : sessions) {
                    if (!session.downlink) {
                        continue;
                    }
                    PDUSessionResourceModifyResponseTransfer_t transfer{};
                    for (const auto qfi : session.flows) {
                        auto* flow = make<QosFlowAddOrModifyResponseItem_t>();
                        flow->qosFlowIdentifier = qfi;
                        ASN_SEQUENCE_ADD(&ensure(transfer.qosFlowAddOrModifyResponseList).list,
                                         flow);
                    }
                    set_failed_flows(transfer.qosFlowFailedToAddOrModifyList, session);
                    auto* item = make<PDUSessionResourceModifyItemModRes_t>();
                    item->pDUSessionID = session.id;
                    set(item->pDUSessionResourceModifyResponseTransfer,
                        ngap::encode_value(&asn_DEF_PDUSessionResourceModifyResponseTransfer,
                                           &transfer));
                    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceModifyResponseTransfer,
                                                  &transfer);
                    ASN_SEQUENCE_ADD(&v.list, item);
                }
            });
    }
    if (any(false)) {
        add<PDUSessionResourceFailedToModifyListModRes_t>(
            message.protocolIEs,
            kIdFailedModify,
            Criticality_ignore,
            asn_DEF_PDUSessionResourceFailedToModifyListModRes,
            [&](auto& v) {
                for (const auto& session : sessions) {
                    if (session.downlink) {
                        continue;
                    }
                    PDUSessionResourceModifyUnsuccessfulTransfer_t transfer{};
                    set_cause(ensure(transfer.cause), session.cause);
                    auto* item = make<PDUSessionResourceFailedToModifyItemModRes_t>();
                    item->pDUSessionID = session.id;
                    set(item->pDUSessionResourceModifyUnsuccessfulTransfer,
                        ngap::encode_value(&asn_DEF_PDUSessionResourceModifyUnsuccessfulTransfer,
                                           &transfer));
                    ASN_STRUCT_FREE_CONTENTS_ONLY(
                        asn_DEF_PDUSessionResourceModifyUnsuccessfulTransfer, &transfer);
                    ASN_SEQUENCE_ADD(&v.list, item);
                }
            });
    }
    return NON3GPP_NGAP(SuccessfulOutcome,
                        successfulOutcome,
                        PDUSessionResourceModifyResponse,
                        kProcSessionModify,
                        Criticality_reject,
                        message);
}

Bytes session_release_response(Ids ids, const std::vector<std::uint8_t>& sessions) {
    PDUSessionResourceReleaseResponse_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    PDUSessionResourceReleaseResponseTransfer_t transfer{};
    const auto encoded =
        ngap::encode_value(&asn_DEF_PDUSessionResourceReleaseResponseTransfer, &transfer);
    add<PDUSessionResourceReleasedListRelRes_t>(
        message.protocolIEs,
        kIdReleasedList,
        Criticality_ignore,
        asn_DEF_PDUSessionResourceReleasedListRelRes,
        [&](auto& v) {
            for (const auto id : sessions) {
                auto* item = make<PDUSessionResourceReleasedItemRelRes_t>();
                item->pDUSessionID = id;
                set(item->pDUSessionResourceReleaseResponseTransfer, encoded);
                ASN_SEQUENCE_ADD(&v.list, item);
            }
        });
    return NON3GPP_NGAP(SuccessfulOutcome,
                        successfulOutcome,
                        PDUSessionResourceReleaseResponse,
                        kProcSessionRelease,
                        Criticality_reject,
                        message);
}

Bytes context_release_request(Ids ids, const std::vector<std::uint8_t>& sessions, long cause) {
    UEContextReleaseRequest_t message{};
    add_ids(message.protocolIEs, ids, Criticality_reject);
    if (!sessions.empty()) {
        add<PDUSessionResourceListCxtRelReq_t>(
            message.protocolIEs,
            kIdRelReq,
            Criticality_reject,
            asn_DEF_PDUSessionResourceListCxtRelReq,
            [&](auto& v) {
                for (const auto id : sessions) {
                    auto* item = make<PDUSessionResourceItemCxtRelReq_t>();
                    item->pDUSessionID = id;
                    ASN_SEQUENCE_ADD(&v.list, item);
                }
            });
    }
    add_cause(message.protocolIEs, cause);
    return NON3GPP_NGAP(InitiatingMessage,
                        initiatingMessage,
                        UEContextReleaseRequest,
                        kProcContextReleaseRequest,
                        Criticality_ignore,
                        message);
}

Bytes context_release_complete(Ids ids, const std::vector<std::uint8_t>& sessions) {
    UEContextReleaseComplete_t message{};
    add_ids(message.protocolIEs, ids, Criticality_ignore);
    if (!sessions.empty()) {
        add<PDUSessionResourceListCxtRelCpl_t>(
            message.protocolIEs,
            kIdRelCpl,
            Criticality_reject,
            asn_DEF_PDUSessionResourceListCxtRelCpl,
            [&](auto& v) {
                for (const auto id : sessions) {
                    auto* item = make<PDUSessionResourceItemCxtRelCpl_t>();
                    item->pDUSessionID = id;
                    ASN_SEQUENCE_ADD(&v.list, item);
                }
            });
    }
    return NON3GPP_NGAP(SuccessfulOutcome,
                        successfulOutcome,
                        UEContextReleaseComplete,
                        kProcContextRelease,
                        Criticality_reject,
                        message);
}

Bytes error_indication(std::optional<std::uint64_t> amf_ue_id,
                       std::optional<std::uint32_t> ran_ue_id,
                       long cause) {
    ErrorIndication_t message{};
    if (amf_ue_id) {
        add<AMF_UE_NGAP_ID_t>(message.protocolIEs,
                              kIdAmfUeId,
                              Criticality_ignore,
                              asn_DEF_AMF_UE_NGAP_ID,
                              [&](auto& v) { asn_ulong2INTEGER(&v, *amf_ue_id); });
    }
    if (ran_ue_id) {
        add<RAN_UE_NGAP_ID_t>(message.protocolIEs,
                              kIdRanUeId,
                              Criticality_ignore,
                              asn_DEF_RAN_UE_NGAP_ID,
                              [&](auto& v) { v = *ran_ue_id; });
    }
    add_cause(message.protocolIEs, cause);
    return NON3GPP_NGAP(InitiatingMessage,
                        initiatingMessage,
                        ErrorIndication,
                        kProcErrorIndication,
                        Criticality_ignore,
                        message);
}

} // namespace non3gpp
