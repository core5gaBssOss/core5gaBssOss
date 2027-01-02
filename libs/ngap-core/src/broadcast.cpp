#include "ngap_core/broadcast.hpp"

#include <algorithm>
#include <utility>

#include "ngap_fields.hpp"

extern "C" {
#include <AllocationAndRetentionPriority.h>
#include <Cause.h>
#include <GBR-QosInformation.h>
#include <GTPTunnel.h>
#include <InitiatingMessage.h>
#include <MBS-QoSFlowsToBeSetupItem.h>
#include <MBS-QoSFlowsToBeSetupList.h>
#include <MBS-ServiceArea.h>
#include <MBS-ServiceAreaCellList.h>
#include <MBS-ServiceAreaInformation.h>
#include <MBS-ServiceAreaInformationItem.h>
#include <MBS-ServiceAreaInformationList.h>
#include <MBS-ServiceAreaTAIList.h>
#include <MBS-SessionFSAIDList.h>
#include <MBS-SessionID.h>
#include <MBS-SessionTNLInfo5GC.h>
#include <MBS-SessionTNLInfo5GCItem.h>
#include <MBS-SessionTNLInfo5GCList.h>
#include <MBS-SessionTNLInfoNGRAN.h>
#include <MBS-SessionTNLInfoNGRANItem.h>
#include <MBS-SessionTNLInfoNGRANList.h>
#include <MBSSessionSetupOrModRequestTransfer.h>
#include <MBSSessionSetupOrModResponseTransfer.h>
#include <NR-CGI.h>
#include <NonDynamic5QIDescriptor.h>
#include <QosCharacteristics.h>
#include <QosFlowLevelQosParameters.h>
#include <S-NSSAI.h>
#include <SharedNGU-MulticastTNLInformation.h>
#include <SuccessfulOutcome.h>
#include <TAI.h>
#include <UPTransportLayerInformation.h>
#include <UnsuccessfulOutcome.h>
}

namespace ngap::broadcast {

using namespace fields;
using fields::Bytes;

namespace {

// ProtocolIE-ID, TS 38.413 9.4.7 (specs/NGAP/ngap-17.9.asn).
constexpr long kCause = 15;
constexpr long kSlice = 148;
constexpr long kFlows = 297;
constexpr long kServiceArea = 298;
constexpr long kSessionId = 299;
constexpr long kSetupFailureTransfer = 314;
constexpr long kSetupRequestTransfer = 315;
constexpr long kSetupResponseTransfer = 316;
constexpr long kModificationFailureTransfer = 348;
constexpr long kModificationRequestTransfer = 349;
constexpr long kModificationResponseTransfer = 350;
constexpr long kTunnelInfo5gc = 352;
constexpr long kFrequencyAreas = 357;
constexpr long kReleaseResponseTransfer = 358;

constexpr std::uint64_t kMostBitRate = 4'000'000'000'000;
constexpr std::size_t kMostFlows = 64, kMostFrequencyAreas = 64, kMostAreas = 256;
constexpr std::size_t kMostTais = 1024, kMostCells = 8192;

Bytes three(std::uint32_t value) {
    return {static_cast<std::uint8_t>(value >> 16),
            static_cast<std::uint8_t>(value >> 8),
            static_cast<std::uint8_t>(value)};
}
Bytes four(std::uint32_t value) {
    auto out = three(value);
    out.insert(out.begin(), static_cast<std::uint8_t>(value >> 24));
    return out;
}
std::uint32_t number(const OCTET_STRING_t& in) {
    std::uint32_t out = 0;
    for (std::size_t i = 0; i < in.size && i < 4; ++i) {
        out = out << 8 | in.buf[i];
    }
    return out;
}
using fields::number;

bool is_address(const Bytes& address) {
    return address.size() == 4 || address.size() == 16;
}
void fill_address(BIT_STRING_t& out, const Bytes& address) { // TS 38.414: v4 or v6
    out.buf = static_cast<std::uint8_t*>(std::calloc(1, address.size()));
    std::ranges::copy(address, out.buf);
    out.size = address.size();
    out.bits_unused = 0;
}
Bytes address_of(const BIT_STRING_t& in) {
    return {in.buf, in.buf + in.size};
}

// Frees what it points to.
template <typename T> std::shared_ptr<T> owned(void* value, asn_TYPE_descriptor_t& type) {
    return {static_cast<T*>(value), [&type](T* p) {
                if (p != nullptr) {
                    ASN_STRUCT_FREE(type, p);
                }
            }};
}

// --- session, area ---

bool usable(const SessionId& id) {
    return fields::usable(id.plmn) && id.service <= 0xFFFFFF &&
           (!id.nid.has_value() || *id.nid >> 44 == 0);
}
// The TMGI of TS 23.003 15.2: MBS Service ID, then the network as in TS 24.008 10.5.6.13.
void add_session(ConcreteProtocolIE_Container_t*& ies, const SessionId& id) {
    MBS_SessionID_t out{};
    auto tmgi = three(id.service);
    const auto network = octets_of(id.plmn);
    tmgi.insert(tmgi.end(), network.begin(), network.end());
    fill(out.tMGI, tmgi);
    if (id.nid.has_value()) {
        fill(ensure(out.nID), *id.nid, 44);
    }
    add(ies, kSessionId, Criticality_reject, asn_DEF_MBS_SessionID, out);
}
std::optional<SessionId> session_of(const ConcreteProtocolIE_Container_t* ies) {
    const auto in = decoded<MBS_SessionID_t>(ies, kSessionId, asn_DEF_MBS_SessionID);
    if (in == nullptr || in->tMGI.size != 6) {
        return std::nullopt;
    }
    OCTET_STRING_t network{};
    network.buf = in->tMGI.buf + 3; // not its own
    network.size = 3;
    SessionId out{.plmn = plmn_of(network), .service = number(in->tMGI) >> 8};
    if (in->nID != nullptr) {
        out.nid = number(*in->nID);
    }
    return out;
}

bool usable(const std::vector<Area>& areas) {
    return !areas.empty() && areas.size() <= kMostAreas &&
           std::ranges::all_of(areas, [&](const Area& area) {
               return (area.session.has_value() || areas.size() == 1) &&
                      !(area.tais.empty() && area.cells.empty()) && area.tais.size() <= kMostTais &&
                      area.cells.size() <= kMostCells &&
                      std::ranges::all_of(area.tais,
                                          [](const Tai& tai) {
                                              return fields::usable(tai.plmn) &&
                                                     tai.tac <= 0xFFFFFF;
                                          }) &&
                      std::ranges::all_of(area.cells, [](const Cell& cell) {
                          return fields::usable(cell.plmn) && cell.id >> 36 == 0;
                      });
           });
}
void fill_area(MBS_ServiceAreaInformation_t& out, const Area& area) {
    for (const auto& tai : area.tais) {
        auto* item = allocate<TAI_t>();
        fill(item->pLMNIdentity, octets_of(tai.plmn));
        fill(item->tAC, three(tai.tac));
        ASN_SEQUENCE_ADD(&ensure(out.mBS_ServiceAreaTAIList).list, item);
    }
    for (const auto& cell : area.cells) {
        auto* item = allocate<NR_CGI_t>();
        fill(item->pLMNIdentity, octets_of(cell.plmn));
        fill(item->nRCellIdentity, cell.id, 36);
        ASN_SEQUENCE_ADD(&ensure(out.mBS_ServiceAreaCellList).list, item);
    }
}
void add_areas(ConcreteProtocolIE_Container_t*& ies, const std::vector<Area>& areas) {
    MBS_ServiceArea_t out{};
    if (areas.front().session.has_value()) {
        out.present = MBS_ServiceArea_PR_locationdependent;
        for (const auto& area : areas) {
            auto* item = allocate<MBS_ServiceAreaInformationItem_t>();
            item->mBS_AreaSessionID = *area.session;
            fill_area(ensure(item->mBS_ServiceAreaInformation), area);
            ASN_SEQUENCE_ADD(&ensure(out.choice.locationdependent).list, item);
        }
    } else {
        out.present = MBS_ServiceArea_PR_locationindependent;
        fill_area(ensure(out.choice.locationindependent), areas.front());
    }
    add(ies, kServiceArea, Criticality_reject, asn_DEF_MBS_ServiceArea, out);
}
Area area_of(const MBS_ServiceAreaInformation_t* in) {
    Area out;
    if (in == nullptr) {
        return out;
    }
    if (const auto* tais = in->mBS_ServiceAreaTAIList; tais != nullptr) {
        for (int i = 0; i < tais->list.count; ++i) {
            const auto& tai = *tais->list.array[i];
            out.tais.push_back({plmn_of(tai.pLMNIdentity), number(tai.tAC)});
        }
    }
    if (const auto* cells = in->mBS_ServiceAreaCellList; cells != nullptr) {
        for (int i = 0; i < cells->list.count; ++i) {
            const auto& cell = *cells->list.array[i];
            out.cells.push_back({plmn_of(cell.pLMNIdentity), number(cell.nRCellIdentity)});
        }
    }
    return out;
}
std::vector<Area> areas_of(const ConcreteProtocolIE_Container_t* ies) {
    const auto in = decoded<MBS_ServiceArea_t>(ies, kServiceArea, asn_DEF_MBS_ServiceArea);
    std::vector<Area> out;
    if (in != nullptr && in->present == MBS_ServiceArea_PR_locationindependent) {
        out.push_back(area_of(in->choice.locationindependent));
    } else if (in != nullptr && in->present == MBS_ServiceArea_PR_locationdependent &&
               in->choice.locationdependent != nullptr) {
        const auto& list = in->choice.locationdependent->list;
        for (int i = 0; i < list.count; ++i) {
            out.push_back(area_of(list.array[i]->mBS_ServiceAreaInformation));
            out.back().session = static_cast<std::uint16_t>(list.array[i]->mBS_AreaSessionID);
        }
    }
    return out;
}

// --- quality ---

bool usable(const QosFlow& flow) {
    return flow.id <= 63 && flow.priority >= 1 && flow.priority <= 15 &&
           flow.most <= kMostBitRate && flow.guaranteed <= flow.most &&
           flow.window_ms.value_or(0) <= 4095;
}
void add_flow(MBS_QoSFlowsToBeSetupList_t& out, const QosFlow& flow) {
    auto* item = allocate<MBS_QoSFlowsToBeSetupItem_t>();
    item->mBSqosFlowIdentifier = flow.id;
    auto& quality = ensure(item->mBSqosFlowLevelQosParameters);
    auto& kind = ensure(quality.qosCharacteristics);
    kind.present = QosCharacteristics_PR_nonDynamic5QI;
    auto& five_qi = ensure(kind.choice.nonDynamic5QI);
    five_qi.fiveQI = flow.five_qi;
    if (flow.window_ms.has_value()) {
        ensure(five_qi.averagingWindow) = *flow.window_ms;
    }
    auto& priority = ensure(quality.allocationAndRetentionPriority);
    priority.priorityLevelARP = flow.priority;
    priority.pre_emptionCapability = flow.may_preempt
                                         ? Pre_emptionCapability_may_trigger_pre_emption
                                         : Pre_emptionCapability_shall_not_trigger_pre_emption;
    priority.pre_emptionVulnerability = flow.preemptable
                                            ? Pre_emptionVulnerability_pre_emptable
                                            : Pre_emptionVulnerability_not_pre_emptable;
    if (flow.guaranteed != 0) { // nothing goes up in a broadcast
        auto& rates = ensure(quality.gBR_QosInformation);
        asn_uint642INTEGER(&rates.maximumFlowBitRateDL, flow.most);
        asn_uint642INTEGER(&rates.guaranteedFlowBitRateDL, flow.guaranteed);
        asn_uint642INTEGER(&rates.maximumFlowBitRateUL, 0);
        asn_uint642INTEGER(&rates.guaranteedFlowBitRateUL, 0);
    }
    ASN_SEQUENCE_ADD(&out.list, item);
}
std::optional<QosFlow> flow_of(const MBS_QoSFlowsToBeSetupItem_t& in) {
    const auto* quality = in.mBSqosFlowLevelQosParameters;
    if (quality == nullptr || quality->qosCharacteristics == nullptr ||
        quality->qosCharacteristics->present != QosCharacteristics_PR_nonDynamic5QI ||
        quality->allocationAndRetentionPriority == nullptr) {
        return std::nullopt;
    }
    const auto& five_qi = *quality->qosCharacteristics->choice.nonDynamic5QI;
    const auto& priority = *quality->allocationAndRetentionPriority;
    QosFlow out{.id = static_cast<std::uint8_t>(in.mBSqosFlowIdentifier),
                .five_qi = static_cast<std::uint8_t>(five_qi.fiveQI),
                .priority = static_cast<std::uint8_t>(priority.priorityLevelARP),
                .may_preempt =
                    priority.pre_emptionCapability == Pre_emptionCapability_may_trigger_pre_emption,
                .preemptable =
                    priority.pre_emptionVulnerability == Pre_emptionVulnerability_pre_emptable};
    if (five_qi.averagingWindow != nullptr) {
        out.window_ms = static_cast<std::uint16_t>(*five_qi.averagingWindow);
    }
    if (const auto* rates = quality->gBR_QosInformation; rates != nullptr) {
        asn_INTEGER2uint64(&rates->maximumFlowBitRateDL, &out.most);
        asn_INTEGER2uint64(&rates->guaranteedFlowBitRateDL, &out.guaranteed);
    }
    return out;
}

// --- user plane ---

template <typename T> bool one_or_by_area(const std::vector<T>& list) {
    return list.size() <= kMostAreas && std::ranges::all_of(list, [&](const T& one) {
               return one.session.has_value() || list.size() == 1;
           });
}
void fill_multicast(SharedNGU_MulticastTNLInformation_t& out, const Multicast& in) {
    fill_address(out.iP_MulticastAddress, in.group);
    fill_address(out.iP_SourceAddress, in.source);
    fill(out.gTP_TEID, four(in.teid));
}
Multicast multicast_of(const SharedNGU_MulticastTNLInformation_t& in) {
    return {.group = address_of(in.iP_MulticastAddress),
            .source = address_of(in.iP_SourceAddress),
            .teid = number(in.gTP_TEID)};
}
void fill_tunnel(UPTransportLayerInformation_t& out, const Tunnel& in) {
    out.present = UPTransportLayerInformation_PR_gTPTunnel;
    auto& tunnel = ensure(out.choice.gTPTunnel);
    fill_address(tunnel.transportLayerAddress, in.address);
    fill(tunnel.gTP_TEID, four(in.teid));
}
std::optional<Tunnel> tunnel_of(const UPTransportLayerInformation_t* in) {
    if (in == nullptr || in->present != UPTransportLayerInformation_PR_gTPTunnel) {
        return std::nullopt;
    }
    return Tunnel{.address = address_of(in->choice.gTPTunnel->transportLayerAddress),
                  .teid = number(in->choice.gTPTunnel->gTP_TEID)};
}

// The IE that has the transfer of a message; 0: it has none.
long transfer_of(long procedure, Kind kind) {
    if (procedure == kSetup) {
        return kind == Kind::Request ? kSetupRequestTransfer
               : kind == Kind::Done  ? kSetupResponseTransfer
                                     : kSetupFailureTransfer;
    }
    if (procedure == kModification) {
        return kind == Kind::Request ? kModificationRequestTransfer
               : kind == Kind::Done  ? kModificationResponseTransfer
                                     : kModificationFailureTransfer;
    }
    return procedure == kRelease && kind == Kind::Done ? kReleaseResponseTransfer : 0;
}

} // namespace

Bytes encode(const Wanted& transfer) {
    if (transfer.flows.empty() || transfer.flows.size() > kMostFlows ||
        !std::ranges::all_of(transfer.flows, [](const QosFlow& flow) { return usable(flow); }) ||
        transfer.frequency_areas.size() > kMostFrequencyAreas ||
        !std::ranges::all_of(transfer.frequency_areas,
                             [](std::uint32_t id) { return id <= 0xFFFFFF; }) ||
        !one_or_by_area(transfer.multicast) ||
        !std::ranges::all_of(transfer.multicast, [](const Multicast& one) {
            return is_address(one.group) && is_address(one.source);
        })) {
        return {};
    }
    MBSSessionSetupOrModRequestTransfer_t out{};
    auto& ies = out.protocolIEs;
    if (!transfer.multicast.empty()) {
        MBS_SessionTNLInfo5GC_t info{};
        if (transfer.multicast.front().session.has_value()) {
            info.present = MBS_SessionTNLInfo5GC_PR_locationdependent;
            for (const auto& one : transfer.multicast) {
                auto* item = allocate<MBS_SessionTNLInfo5GCItem_t>();
                item->mBS_AreaSessionID = *one.session;
                fill_multicast(ensure(item->sharedNGU_MulticastTNLInformation), one);
                ASN_SEQUENCE_ADD(&ensure(info.choice.locationdependent).list, item);
            }
        } else {
            info.present = MBS_SessionTNLInfo5GC_PR_locationindependent;
            fill_multicast(ensure(info.choice.locationindependent), transfer.multicast.front());
        }
        add(ies, kTunnelInfo5gc, Criticality_reject, asn_DEF_MBS_SessionTNLInfo5GC, info);
    }
    MBS_QoSFlowsToBeSetupList_t flows{};
    for (const auto& flow : transfer.flows) {
        add_flow(flows, flow);
    }
    add(ies, kFlows, Criticality_reject, asn_DEF_MBS_QoSFlowsToBeSetupList, flows);
    if (!transfer.frequency_areas.empty()) {
        MBS_SessionFSAIDList_t list{};
        for (const auto id : transfer.frequency_areas) {
            auto* item = allocate<MBS_SessionFSAID_t>();
            fill(*item, three(id));
            ASN_SEQUENCE_ADD(&list.list, item);
        }
        add(ies, kFrequencyAreas, Criticality_ignore, asn_DEF_MBS_SessionFSAIDList, list);
    }
    auto bytes = encode_value(&asn_DEF_MBSSessionSetupOrModRequestTransfer, &out);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_MBSSessionSetupOrModRequestTransfer, &out);
    return bytes;
}

std::optional<Wanted> read_wanted(const Bytes& transfer) {
    const auto in = owned<MBSSessionSetupOrModRequestTransfer_t>(
        decode_value(&asn_DEF_MBSSessionSetupOrModRequestTransfer, transfer),
        asn_DEF_MBSSessionSetupOrModRequestTransfer);
    if (in == nullptr) {
        return std::nullopt;
    }
    const auto flows = decoded<MBS_QoSFlowsToBeSetupList_t>(
        in->protocolIEs, kFlows, asn_DEF_MBS_QoSFlowsToBeSetupList);
    if (flows == nullptr) {
        return std::nullopt;
    }
    Wanted out;
    for (int i = 0; i < flows->list.count; ++i) {
        const auto flow = flow_of(*flows->list.array[i]);
        if (!flow.has_value()) {
            return std::nullopt;
        }
        out.flows.push_back(*flow);
    }
    const auto info = decoded<MBS_SessionTNLInfo5GC_t>(
        in->protocolIEs, kTunnelInfo5gc, asn_DEF_MBS_SessionTNLInfo5GC);
    if (info != nullptr && info->present == MBS_SessionTNLInfo5GC_PR_locationindependent) {
        out.multicast.push_back(multicast_of(*info->choice.locationindependent));
    } else if (info != nullptr && info->present == MBS_SessionTNLInfo5GC_PR_locationdependent) {
        const auto& list = info->choice.locationdependent->list;
        for (int i = 0; i < list.count; ++i) {
            out.multicast.push_back(
                multicast_of(*list.array[i]->sharedNGU_MulticastTNLInformation));
            out.multicast.back().session =
                static_cast<std::uint16_t>(list.array[i]->mBS_AreaSessionID);
        }
    }
    if (const auto ids = decoded<MBS_SessionFSAIDList_t>(
            in->protocolIEs, kFrequencyAreas, asn_DEF_MBS_SessionFSAIDList)) {
        for (int i = 0; i < ids->list.count; ++i) {
            out.frequency_areas.push_back(number(*ids->list.array[i]));
        }
    }
    return out;
}

Bytes encode_tunnels(const std::vector<Tunnel>& tunnels) {
    if (!one_or_by_area(tunnels) ||
        !std::ranges::all_of(tunnels, [](const Tunnel& one) { return is_address(one.address); })) {
        return {};
    }
    MBSSessionSetupOrModResponseTransfer_t out{};
    if (!tunnels.empty()) {
        auto& info = ensure(out.mBS_SessionTNLInfoNGRAN);
        if (tunnels.front().session.has_value()) {
            info.present = MBS_SessionTNLInfoNGRAN_PR_locationdependent;
            for (const auto& one : tunnels) {
                auto* item = allocate<MBS_SessionTNLInfoNGRANItem_t>();
                item->mBS_AreaSessionID = *one.session;
                fill_tunnel(ensure(item->sharedNGU_UnicastTNLInformation), one);
                ASN_SEQUENCE_ADD(&ensure(info.choice.locationdependent).list, item);
            }
        } else {
            info.present = MBS_SessionTNLInfoNGRAN_PR_locationindependent;
            fill_tunnel(ensure(info.choice.locationindependent), tunnels.front());
        }
    }
    auto bytes = encode_value(&asn_DEF_MBSSessionSetupOrModResponseTransfer, &out);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_MBSSessionSetupOrModResponseTransfer, &out);
    return bytes;
}

std::optional<std::vector<Tunnel>> read_tunnels(const Bytes& transfer) {
    const auto in = owned<MBSSessionSetupOrModResponseTransfer_t>(
        decode_value(&asn_DEF_MBSSessionSetupOrModResponseTransfer, transfer),
        asn_DEF_MBSSessionSetupOrModResponseTransfer);
    if (in == nullptr) {
        return std::nullopt;
    }
    std::vector<Tunnel> out;
    const auto* info = in->mBS_SessionTNLInfoNGRAN;
    if (info != nullptr && info->present == MBS_SessionTNLInfoNGRAN_PR_locationindependent) {
        if (const auto tunnel = tunnel_of(info->choice.locationindependent)) {
            out.push_back(*tunnel);
        }
    } else if (info != nullptr && info->present == MBS_SessionTNLInfoNGRAN_PR_locationdependent) {
        const auto& list = info->choice.locationdependent->list;
        for (int i = 0; i < list.count; ++i) {
            if (auto tunnel = tunnel_of(list.array[i]->sharedNGU_UnicastTNLInformation)) {
                tunnel->session = static_cast<std::uint16_t>(list.array[i]->mBS_AreaSessionID);
                out.push_back(*tunnel);
            }
        }
    }
    return out;
}

Bytes encode(const Message& message) {
    const bool setup = message.procedure == kSetup;
    const bool request = message.kind == Kind::Request;
    const auto transfer = transfer_of(message.procedure, message.kind);
    const bool has_area = request && !message.areas.empty();
    if (!usable(message.session) || (has_area && !usable(message.areas)) ||
        (setup && request &&
         (!message.slice.has_value() || !has_area || message.transfer.empty())) ||
        (message.slice.has_value() && message.slice->sd.value_or(0) > 0xFFFFFF) ||
        (transfer == 0 && !message.transfer.empty())) {
        return {};
    }
    ConcreteProtocolIE_Container_t* ies = nullptr;
    add_session(ies, message.session);
    if (setup && request) {
        S_NSSAI_t slice{};
        fill(slice.sST, Bytes{message.slice->sst});
        if (message.slice->sd.has_value()) {
            fill(ensure(slice.sD), three(*message.slice->sd));
        }
        add(ies, kSlice, Criticality_reject, asn_DEF_S_NSSAI, slice);
    }
    if (has_area) {
        add_areas(ies, message.areas);
    }
    if (!message.transfer.empty()) {
        OCTET_STRING_t octets{};
        fill(octets, message.transfer);
        add(ies,
            transfer,
            message.kind == Kind::Failed || message.procedure == kRelease ? Criticality_ignore
                                                                          : Criticality_reject,
            asn_DEF_OCTET_STRING,
            octets);
    }
    const bool needs_cause =
        message.kind == Kind::Failed ||
        (request && (message.procedure == kRelease || message.procedure == kReleaseRequired));
    if (needs_cause) {
        Cause_t cause{};
        cause.present = Cause_PR_radioNetwork;
        cause.choice.radioNetwork = message.radio_cause.value_or(CauseRadioNetwork_unspecified);
        add(ies, kCause, Criticality_ignore, asn_DEF_Cause, cause);
    }

    NGAP_PDU_t pdu{};
    bool known = true;
    const auto start = [&](auto*& part, auto present) -> auto& {
        pdu.present = present;
        part = allocate<std::remove_reference_t<decltype(*part)>>();
        part->procedureCode = message.procedure;
        part->criticality = Criticality_reject;
        return part->value;
    };
    if (request) {
        auto& value = start(pdu.choice.initiatingMessage, NGAP_PDU_PR_initiatingMessage);
        if (setup) {
            value.present = InitiatingMessage__value_PR_BroadcastSessionSetupRequest;
            value.choice.BroadcastSessionSetupRequest.protocolIEs = ies;
        } else if (message.procedure == kModification) {
            value.present = InitiatingMessage__value_PR_BroadcastSessionModificationRequest;
            value.choice.BroadcastSessionModificationRequest.protocolIEs = ies;
        } else if (message.procedure == kRelease) {
            value.present = InitiatingMessage__value_PR_BroadcastSessionReleaseRequest;
            value.choice.BroadcastSessionReleaseRequest.protocolIEs = ies;
        } else if (message.procedure == kReleaseRequired) {
            value.present = InitiatingMessage__value_PR_BroadcastSessionReleaseRequired;
            value.choice.BroadcastSessionReleaseRequired.protocolIEs = ies;
        } else {
            known = false;
        }
    } else if (message.kind == Kind::Done) {
        auto& value = start(pdu.choice.successfulOutcome, NGAP_PDU_PR_successfulOutcome);
        if (setup) {
            value.present = SuccessfulOutcome__value_PR_BroadcastSessionSetupResponse;
            value.choice.BroadcastSessionSetupResponse.protocolIEs = ies;
        } else if (message.procedure == kModification) {
            value.present = SuccessfulOutcome__value_PR_BroadcastSessionModificationResponse;
            value.choice.BroadcastSessionModificationResponse.protocolIEs = ies;
        } else if (message.procedure == kRelease) {
            value.present = SuccessfulOutcome__value_PR_BroadcastSessionReleaseResponse;
            value.choice.BroadcastSessionReleaseResponse.protocolIEs = ies;
        } else {
            known = false;
        }
    } else {
        auto& value = start(pdu.choice.unsuccessfulOutcome, NGAP_PDU_PR_unsuccessfulOutcome);
        if (setup) {
            value.present = UnsuccessfulOutcome__value_PR_BroadcastSessionSetupFailure;
            value.choice.BroadcastSessionSetupFailure.protocolIEs = ies;
        } else if (message.procedure == kModification) {
            value.present = UnsuccessfulOutcome__value_PR_BroadcastSessionModificationFailure;
            value.choice.BroadcastSessionModificationFailure.protocolIEs = ies;
        } else {
            known = false;
        }
    }
    auto out = known ? encode_pdu(pdu) : Bytes{};
    if (!known) {
        ASN_STRUCT_FREE(asn_DEF_ConcreteProtocolIE_Container, ies);
    }
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return out;
}

std::optional<Message> read(const Bytes& bytes) {
    const auto pdu = owned<NGAP_PDU_t>(decode_pdu(bytes), asn_DEF_NGAP_PDU);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    Message out;
    const ConcreteProtocolIE_Container_t* ies = nullptr;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage) {
        const auto& value = pdu->choice.initiatingMessage->value;
        out.procedure = pdu->choice.initiatingMessage->procedureCode;
        if (value.present == InitiatingMessage__value_PR_BroadcastSessionSetupRequest) {
            ies = value.choice.BroadcastSessionSetupRequest.protocolIEs;
        } else if (value.present ==
                   InitiatingMessage__value_PR_BroadcastSessionModificationRequest) {
            ies = value.choice.BroadcastSessionModificationRequest.protocolIEs;
        } else if (value.present == InitiatingMessage__value_PR_BroadcastSessionReleaseRequest) {
            ies = value.choice.BroadcastSessionReleaseRequest.protocolIEs;
        } else if (value.present == InitiatingMessage__value_PR_BroadcastSessionReleaseRequired) {
            ies = value.choice.BroadcastSessionReleaseRequired.protocolIEs;
        }
    } else if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
        const auto& value = pdu->choice.successfulOutcome->value;
        out.procedure = pdu->choice.successfulOutcome->procedureCode;
        out.kind = Kind::Done;
        if (value.present == SuccessfulOutcome__value_PR_BroadcastSessionSetupResponse) {
            ies = value.choice.BroadcastSessionSetupResponse.protocolIEs;
        } else if (value.present ==
                   SuccessfulOutcome__value_PR_BroadcastSessionModificationResponse) {
            ies = value.choice.BroadcastSessionModificationResponse.protocolIEs;
        } else if (value.present == SuccessfulOutcome__value_PR_BroadcastSessionReleaseResponse) {
            ies = value.choice.BroadcastSessionReleaseResponse.protocolIEs;
        }
    } else if (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome) {
        const auto& value = pdu->choice.unsuccessfulOutcome->value;
        out.procedure = pdu->choice.unsuccessfulOutcome->procedureCode;
        out.kind = Kind::Failed;
        if (value.present == UnsuccessfulOutcome__value_PR_BroadcastSessionSetupFailure) {
            ies = value.choice.BroadcastSessionSetupFailure.protocolIEs;
        } else if (value.present ==
                   UnsuccessfulOutcome__value_PR_BroadcastSessionModificationFailure) {
            ies = value.choice.BroadcastSessionModificationFailure.protocolIEs;
        }
    }
    const auto session = ies == nullptr ? std::nullopt : session_of(ies);
    if (!session.has_value()) {
        return std::nullopt;
    }
    out.session = *session;
    if (const auto slice = decoded<S_NSSAI_t>(ies, kSlice, asn_DEF_S_NSSAI)) {
        out.slice = Slice{.sst = static_cast<std::uint8_t>(number(slice->sST))};
        if (slice->sD != nullptr) {
            out.slice->sd = number(*slice->sD);
        }
    }
    out.areas = areas_of(ies);
    if (const auto id = transfer_of(out.procedure, out.kind); id != 0) {
        if (const auto octets = decoded<OCTET_STRING_t>(ies, id, asn_DEF_OCTET_STRING)) {
            out.transfer.assign(octets->buf, octets->buf + octets->size);
        }
    }
    if (const auto cause = decoded<Cause_t>(ies, kCause, asn_DEF_Cause);
        cause != nullptr && cause->present == Cause_PR_radioNetwork) {
        out.radio_cause = cause->choice.radioNetwork;
    }
    return out;
}

} // namespace ngap::broadcast
