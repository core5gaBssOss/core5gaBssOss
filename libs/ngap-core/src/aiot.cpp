#include "ngap_core/aiot.hpp"

#include <array>
#include <limits>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_fields.hpp"

extern "C" {
#include <AIOTFIdentifier.h>
#include <AIOTSessionReleaseCommandTransfer.h>
#include <AIOTSessionReleaseCompleteTransfer.h>
#include <AIOTSessionReleaseRequestTransfer.h>
#include <AIoT-CommandAssistanceInformation.h>
#include <AIoT-CorrelationIdentifier.h>
#include <AIoT-DeviceIdentificationRequested.h>
#include <AIoT-DeviceReportItem.h>
#include <AIoT-DeviceReportList.h>
#include <AIoT-FollowonCommandIndication.h>
#include <AIoT-InventoryAssistanceInformation.h>
#include <AIoT-NASPDU.h>
#include <AIoT-ReaderReportItem.h>
#include <AIoT-ReaderReportList.h>
#include <AIoT-RequestedAIoTAreaList.h>
#include <AIoT-RequestedReaderItem.h>
#include <AIoT-RequestedReaderList.h>
#include <AIoT-RequestedServiceAreaInformation.h>
#include <AIoT-SecurityInfo.h>
#include <AIoTAreaID.h>
#include <Cause.h>
#include <CommandFailureTransfer.h>
#include <CommandRequestTransfer.h>
#include <CommandResponseTransfer.h>
#include <GNB-ID.h>
#include <GlobalGNB-ID.h>
#include <InitiatingMessage.h>
#include <InventoryFailureTransfer.h>
#include <InventoryReportTransfer.h>
#include <InventoryRequestTransfer.h>
#include <InventoryResponseTransfer.h>
#include <RAN-AIOT-Device-NGAP-ID.h>
#include <SuccessfulOutcome.h>
#include <UnsuccessfulOutcome.h>
}

namespace ngap::aiot {

using namespace fields;

namespace {

// ProtocolIE-ID, TS 38.413 V19.4.0 9.4.7.
constexpr long kCause = 15;
constexpr long kFirstTransfer = 456; // in the order of Kind, to 465
constexpr long kCorrelation = 466;
constexpr long kAiotf = 467;
constexpr long kWhom = 468;
constexpr long kWhere = 469;
constexpr long kInventoryAssistance = 470;
constexpr long kCommandFollows = 471;
constexpr long kDevice = 472;
constexpr long kCommandAssistance = 473;
constexpr long kNas = 474;
constexpr long kSecurity = 496;

constexpr std::size_t kMostReaders = 65535;
constexpr std::size_t kMostAreas = 256;

struct Row {
    long procedure;
    NGAP_PDU_PR outcome;
    const char* name;
};
constexpr std::array<Row, 10> kRows{{
    {82, NGAP_PDU_PR_initiatingMessage, "INVENTORY_REQUEST"},
    {82, NGAP_PDU_PR_successfulOutcome, "INVENTORY_REPONSE"},
    {82, NGAP_PDU_PR_unsuccessfulOutcome, "INVENTORY_FAILURE"},
    {83, NGAP_PDU_PR_initiatingMessage, "INVENTORY_REPORT"},
    {84, NGAP_PDU_PR_initiatingMessage, "COMMAND_REQUEST"},
    {84, NGAP_PDU_PR_successfulOutcome, "COMMAND_RESPONSE"},
    {84, NGAP_PDU_PR_unsuccessfulOutcome, "COMMAND_FAILURE"},
    {85, NGAP_PDU_PR_initiatingMessage, "AIOT_SESSION_RELEASE_COMMAND"},
    {85, NGAP_PDU_PR_successfulOutcome, "AIOT_SESSION_RELEASE_COMPLETE"},
    {86, NGAP_PDU_PR_initiatingMessage, "AIOT_SESSION_RELEASE_REQUEST"},
}};
const Row& row(Kind kind) {
    return kRows.at(static_cast<std::size_t>(kind));
}

// An object of the generated code with everything in it.
template <typename T> class Owned {
public:
    explicit Owned(asn_TYPE_descriptor_t& type) : type_(type) {}
    ~Owned() { ASN_STRUCT_FREE_CONTENTS_ONLY(type_, &value_); }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    T* operator->() { return &value_; }
    T& operator*() { return value_; }
    Bytes octets() const { return encode_value(&type_, &value_); }

private:
    asn_TYPE_descriptor_t& type_;
    T value_{};
};
template <typename T>
std::shared_ptr<T> decoded_value(asn_TYPE_descriptor_t& type, const Bytes& octets) {
    return {static_cast<T*>(decode_value(&type, octets)), [&type](T* p) {
                if (p != nullptr) {
                    ASN_STRUCT_FREE(type, p);
                }
            }};
}

Bytes octets_in(const OCTET_STRING_t& in) {
    return {in.buf, in.buf + in.size};
}
template <typename T> T* copy_of(T value) {
    auto* out = allocate<T>();
    *out = value;
    return out;
}

// Integers that are extensible: a value outside of the root is one of a later release.
template <typename T> bool within(long value, long least = 0) {
    return value >= least && value <= static_cast<long>(std::numeric_limits<T>::max());
}

bool put(Cause_t& out, const Cause& cause) {
    out.present = static_cast<Cause_PR>(cause.group);
    switch (out.present) {
        case Cause_PR_radioNetwork:
            out.choice.radioNetwork = cause.value;
            return true;
        case Cause_PR_transport:
            out.choice.transport = cause.value;
            return true;
        case Cause_PR_nas:
            out.choice.nas = cause.value;
            return true;
        case Cause_PR_protocol:
            out.choice.protocol = cause.value;
            return true;
        case Cause_PR_misc:
            out.choice.misc = cause.value;
            return true;
        default:
            out.present = Cause_PR_NOTHING;
            return false;
    }
}
std::optional<Cause> cause_of(const Cause_t* in) {
    if (in == nullptr) {
        return std::nullopt;
    }
    switch (in->present) {
        case Cause_PR_radioNetwork:
            return Cause{Cause::kRadioNetwork, in->choice.radioNetwork};
        case Cause_PR_transport:
            return Cause{Cause::kTransport, in->choice.transport};
        case Cause_PR_nas:
            return Cause{Cause::kNas, in->choice.nas};
        case Cause_PR_protocol:
            return Cause{Cause::kProtocol, in->choice.protocol};
        case Cause_PR_misc:
            return Cause{Cause::kMisc, in->choice.misc};
        default:
            return std::nullopt;
    }
}

bool put(GlobalGNB_ID_t& out, const GnbId& gnb) {
    if (!usable(gnb.plmn) || gnb.bits < 22 || gnb.bits > 32 ||
        (gnb.bits < 32 && gnb.value >> gnb.bits != 0)) {
        return false;
    }
    fill(out.pLMNIdentity, octets_of(gnb.plmn));
    auto& id = ensure(out.gNB_ID);
    id.present = GNB_ID_PR_gNB_ID;
    fill(id.choice.gNB_ID, gnb.value, gnb.bits);
    return true;
}
std::optional<GnbId> gnb_of(const GlobalGNB_ID_t* in) {
    if (in == nullptr || in->gNB_ID == nullptr || in->gNB_ID->present != GNB_ID_PR_gNB_ID) {
        return std::nullopt;
    }
    const auto& bits = in->gNB_ID->choice.gNB_ID;
    return GnbId{plmn_of(in->pLMNIdentity),
                 static_cast<std::uint32_t>(number(bits)),
                 static_cast<int>(bits.size * 8) - bits.bits_unused};
}

std::optional<std::uint16_t> correlation_in(const ConcreteProtocolIE_Container_t* ies) {
    const auto id = decoded<AIoT_CorrelationIdentifier_t>(
        ies, kCorrelation, asn_DEF_AIoT_CorrelationIdentifier);
    if (id == nullptr || !within<std::uint16_t>(*id)) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(*id);
}
std::optional<std::uint32_t> device_in(const ConcreteProtocolIE_Container_t* ies) {
    const auto id =
        decoded<RAN_AIOT_Device_NGAP_ID_t>(ies, kDevice, asn_DEF_RAN_AIOT_Device_NGAP_ID);
    return id == nullptr ? std::nullopt : std::optional(static_cast<std::uint32_t>(*id));
}

Bytes coded(const InventoryRequest& in) {
    const bool all = in.whom.whom == Identification::kAll;
    if (in.rand_n.size() != 16 || in.readers.size() > kMostReaders ||
        in.areas.size() > kMostAreas || in.report_octets == 0 || in.devices == 0 ||
        in.tenth_seconds == 0 ||
        (!all && (in.whom.count == 0 || (in.whom.count + 7) / 8 != in.whom.octets.size()))) {
        return {};
    }
    Owned<InventoryRequestTransfer_t> out(asn_DEF_InventoryRequestTransfer);
    auto& ies = out->protocolIEs;
    add(ies,
        kCorrelation,
        Criticality_reject,
        asn_DEF_AIoT_CorrelationIdentifier,
        AIoT_CorrelationIdentifier_t{in.correlation});

    AIoT_DeviceIdentificationRequested_t whom{};
    whom.present = all ? AIoT_DeviceIdentificationRequested_PR_allDevices
                   : in.whom.whom == Identification::kSingle
                       ? AIoT_DeviceIdentificationRequested_PR_singleDevice
                       : AIoT_DeviceIdentificationRequested_PR_groupDevices;
    if (!all) {
        auto& bits = in.whom.whom == Identification::kSingle ? whom.choice.singleDevice
                                                             : whom.choice.groupDevices;
        bits.size = in.whom.octets.size();
        bits.buf = static_cast<std::uint8_t*>(std::calloc(1, bits.size));
        std::ranges::copy(in.whom.octets, bits.buf);
        bits.bits_unused = static_cast<int>(bits.size * 8 - in.whom.count);
    }
    add(ies, kWhom, Criticality_reject, asn_DEF_AIoT_DeviceIdentificationRequested, whom);

    AIoT_RequestedServiceAreaInformation_t where{};
    bool good = true;
    for (const auto& reader : in.readers) {
        auto* item = allocate<AIoT_RequestedReaderItem_t>();
        good = put(ensure(item->globalgNB_ID), reader.gnb) && reader.index != 0 && good;
        item->readerIndex = reader.index;
        ASN_SEQUENCE_ADD(&ensure(where.requestedReaderList).list, item);
    }
    for (const auto& area : in.areas) {
        auto* item = allocate<AIoTAreaID_t>();
        good = good && usable(area.plmn) && area.code <= 0xFFFFFF;
        if (good) {
            fill(item->pLMNidentity, octets_of(area.plmn));
            fill(item->aIoTAreaCode,
                 Bytes{static_cast<std::uint8_t>(area.code >> 16),
                       static_cast<std::uint8_t>(area.code >> 8),
                       static_cast<std::uint8_t>(area.code)});
        }
        ASN_SEQUENCE_ADD(&ensure(where.requestedAIoTAreaList).list, item);
    }
    if (!good) {
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AIoT_RequestedServiceAreaInformation, &where);
        return {};
    }
    add(ies, kWhere, Criticality_reject, asn_DEF_AIoT_RequestedServiceAreaInformation, where);

    AIoT_InventoryAssistanceInformation_t assistance{};
    assistance.expectedD2RMsgSize = in.report_octets;
    if (in.devices.has_value()) {
        assistance.approximateNoofTargetDevices = copy_of<long>(*in.devices);
    }
    if (in.tenth_seconds.has_value()) {
        assistance.timeInterval = copy_of<long>(*in.tenth_seconds);
    }
    add(ies,
        kInventoryAssistance,
        Criticality_reject,
        asn_DEF_AIoT_InventoryAssistanceInformation,
        assistance);
    if (in.command_follows) {
        add(ies,
            kCommandFollows,
            Criticality_reject,
            asn_DEF_AIoT_FollowonCommandIndication,
            AIoT_FollowonCommandIndication_t{AIoT_FollowonCommandIndication_true});
    }
    AIoT_SecurityInfo_t security{};
    security.present = AIoT_SecurityInfo_PR_a_IoT_RAND_n;
    security.choice.a_IoT_RAND_n.size = in.rand_n.size();
    security.choice.a_IoT_RAND_n.buf = static_cast<std::uint8_t*>(std::calloc(1, in.rand_n.size()));
    std::ranges::copy(in.rand_n, security.choice.a_IoT_RAND_n.buf);
    add(ies, kSecurity, Criticality_reject, asn_DEF_AIoT_SecurityInfo, security);
    return out.octets();
}

std::optional<Transfer> inventory_request(const Bytes& octets) {
    const auto in =
        decoded_value<InventoryRequestTransfer_t>(asn_DEF_InventoryRequestTransfer, octets);
    if (in == nullptr) {
        return std::nullopt;
    }
    const auto* ies = in->protocolIEs;
    const auto correlation = correlation_in(ies);
    const auto whom = decoded<AIoT_DeviceIdentificationRequested_t>(
        ies, kWhom, asn_DEF_AIoT_DeviceIdentificationRequested);
    const auto where = decoded<AIoT_RequestedServiceAreaInformation_t>(
        ies, kWhere, asn_DEF_AIoT_RequestedServiceAreaInformation);
    const auto assistance = decoded<AIoT_InventoryAssistanceInformation_t>(
        ies, kInventoryAssistance, asn_DEF_AIoT_InventoryAssistanceInformation);
    const auto security = decoded<AIoT_SecurityInfo_t>(ies, kSecurity, asn_DEF_AIoT_SecurityInfo);
    if (!correlation.has_value() || whom == nullptr || where == nullptr || assistance == nullptr ||
        security == nullptr || security->present != AIoT_SecurityInfo_PR_a_IoT_RAND_n ||
        security->choice.a_IoT_RAND_n.size != 16 ||
        !within<std::uint16_t>(assistance->expectedD2RMsgSize, 1)) {
        return std::nullopt;
    }
    InventoryRequest out;
    out.correlation = *correlation;
    if (whom->present == AIoT_DeviceIdentificationRequested_PR_singleDevice ||
        whom->present == AIoT_DeviceIdentificationRequested_PR_groupDevices) {
        const bool single = whom->present == AIoT_DeviceIdentificationRequested_PR_singleDevice;
        const auto& bits = single ? whom->choice.singleDevice : whom->choice.groupDevices;
        out.whom = {single ? Identification::kSingle : Identification::kGroup,
                    {bits.buf, bits.buf + bits.size},
                    bits.size * 8 - static_cast<std::size_t>(bits.bits_unused)};
    } else if (whom->present != AIoT_DeviceIdentificationRequested_PR_allDevices) {
        return std::nullopt;
    }
    for (int i = 0;
         where->requestedReaderList != nullptr && i < where->requestedReaderList->list.count;
         ++i) {
        const auto& item = *where->requestedReaderList->list.array[i];
        const auto gnb = gnb_of(item.globalgNB_ID);
        if (!gnb.has_value() || !within<std::uint16_t>(item.readerIndex, 1)) {
            return std::nullopt;
        }
        out.readers.push_back({*gnb, static_cast<std::uint16_t>(item.readerIndex)});
    }
    for (int i = 0;
         where->requestedAIoTAreaList != nullptr && i < where->requestedAIoTAreaList->list.count;
         ++i) {
        const auto& item = *where->requestedAIoTAreaList->list.array[i];
        if (item.aIoTAreaCode.size != 3) {
            return std::nullopt;
        }
        const auto* code = item.aIoTAreaCode.buf;
        out.areas.push_back({plmn_of(item.pLMNidentity),
                             static_cast<std::uint32_t>(code[0] << 16 | code[1] << 8 | code[2])});
    }
    out.report_octets = static_cast<std::uint16_t>(assistance->expectedD2RMsgSize);
    if (const auto* devices = assistance->approximateNoofTargetDevices;
        devices != nullptr && within<std::uint16_t>(*devices, 1)) {
        out.devices = static_cast<std::uint16_t>(*devices);
    }
    if (const auto* time = assistance->timeInterval;
        time != nullptr && within<std::uint16_t>(*time, 1)) {
        out.tenth_seconds = static_cast<std::uint16_t>(*time);
    }
    out.command_follows = find_ie(ies, kCommandFollows) != nullptr;
    const auto& rand = security->choice.a_IoT_RAND_n;
    out.rand_n.assign(rand.buf, rand.buf + rand.size);
    return out;
}

Bytes coded(const InventoryReport& in) {
    Owned<InventoryReportTransfer_t> out(asn_DEF_InventoryReportTransfer);
    out->correlationIdentifier = in.correlation;
    if (!put(ensure(out->globalgNB_ID), in.gnb) || in.readers.size() > kMostReaders) {
        return {};
    }
    for (const auto& reader : in.readers) {
        if (reader.index == 0 || reader.devices.empty()) {
            return {};
        }
        auto* item = allocate<AIoT_ReaderReportItem_t>();
        ASN_SEQUENCE_ADD(&ensure(out->readerReportList).list, item);
        item->readerIndex = reader.index;
        for (const auto& device : reader.devices) {
            auto* entry = allocate<AIoT_DeviceReportItem_t>();
            fill(entry->aIoT_NASPDU, device.nas);
            if (device.id.has_value()) {
                entry->rAN_AIOT_Device_NGAP_ID = copy_of<RAN_AIOT_Device_NGAP_ID_t>(*device.id);
            }
            ASN_SEQUENCE_ADD(&ensure(item->deviceReportList).list, entry);
        }
    }
    if (in.complete) {
        out->inventoryCompleteIndication = copy_of<long>(0); // true
    }
    return out.octets();
}
std::optional<Transfer> inventory_report(const Bytes& octets) {
    const auto in =
        decoded_value<InventoryReportTransfer_t>(asn_DEF_InventoryReportTransfer, octets);
    if (in == nullptr || !within<std::uint16_t>(in->correlationIdentifier)) {
        return std::nullopt;
    }
    const auto gnb = gnb_of(in->globalgNB_ID);
    if (!gnb.has_value()) {
        return std::nullopt;
    }
    InventoryReport out;
    out.correlation = static_cast<std::uint16_t>(in->correlationIdentifier);
    out.gnb = *gnb;
    for (int i = 0; in->readerReportList != nullptr && i < in->readerReportList->list.count; ++i) {
        const auto& item = *in->readerReportList->list.array[i];
        if (!within<std::uint16_t>(item.readerIndex, 1)) {
            return std::nullopt;
        }
        auto& reader = out.readers.emplace_back();
        reader.index = static_cast<std::uint16_t>(item.readerIndex);
        for (int k = 0; item.deviceReportList != nullptr && k < item.deviceReportList->list.count;
             ++k) {
            const auto& entry = *item.deviceReportList->list.array[k];
            auto& device = reader.devices.emplace_back();
            device.nas = octets_in(entry.aIoT_NASPDU);
            if (entry.rAN_AIOT_Device_NGAP_ID != nullptr) {
                device.id = static_cast<std::uint32_t>(*entry.rAN_AIOT_Device_NGAP_ID);
            }
        }
    }
    out.complete = in->inventoryCompleteIndication != nullptr;
    return out;
}

Bytes coded(const CommandRequest& in) {
    if (in.response_octets == 0) {
        return {};
    }
    Owned<CommandRequestTransfer_t> out(asn_DEF_CommandRequestTransfer);
    auto& ies = out->protocolIEs;
    add(ies,
        kCorrelation,
        Criticality_reject,
        asn_DEF_AIoT_CorrelationIdentifier,
        AIoT_CorrelationIdentifier_t{in.correlation});
    add(ies,
        kDevice,
        Criticality_reject,
        asn_DEF_RAN_AIOT_Device_NGAP_ID,
        RAN_AIOT_Device_NGAP_ID_t{in.device});
    AIoT_NASPDU_t nas{};
    fill(nas, in.nas);
    add(ies, kNas, Criticality_reject, asn_DEF_AIoT_NASPDU, nas);
    AIoT_CommandAssistanceInformation_t assistance{};
    assistance.estimateofExpectedD2RMsgSize = in.response_octets;
    add(ies,
        kCommandAssistance,
        Criticality_reject,
        asn_DEF_AIoT_CommandAssistanceInformation,
        assistance);
    return out.octets();
}
std::optional<Transfer> command_request(const Bytes& octets) {
    const auto in = decoded_value<CommandRequestTransfer_t>(asn_DEF_CommandRequestTransfer, octets);
    if (in == nullptr) {
        return std::nullopt;
    }
    const auto correlation = correlation_in(in->protocolIEs);
    const auto device = device_in(in->protocolIEs);
    const auto nas = decoded<AIoT_NASPDU_t>(in->protocolIEs, kNas, asn_DEF_AIoT_NASPDU);
    const auto assistance = decoded<AIoT_CommandAssistanceInformation_t>(
        in->protocolIEs, kCommandAssistance, asn_DEF_AIoT_CommandAssistanceInformation);
    if (!correlation.has_value() || !device.has_value() || nas == nullptr ||
        assistance == nullptr ||
        !within<std::uint16_t>(assistance->estimateofExpectedD2RMsgSize, 1)) {
        return std::nullopt;
    }
    return CommandRequest{*correlation,
                          *device,
                          octets_in(*nas),
                          static_cast<std::uint16_t>(assistance->estimateofExpectedD2RMsgSize)};
}

Bytes coded(const CommandResponse& in) {
    Owned<CommandResponseTransfer_t> out(asn_DEF_CommandResponseTransfer);
    out->correlationIdentifier = in.correlation;
    out->rAN_AIOT_Device_NGAP_ID = in.device;
    fill(out->aIoT_NASPDU, in.nas);
    return out.octets();
}
std::optional<Transfer> command_response(const Bytes& octets) {
    const auto in =
        decoded_value<CommandResponseTransfer_t>(asn_DEF_CommandResponseTransfer, octets);
    if (in == nullptr || !within<std::uint16_t>(in->correlationIdentifier)) {
        return std::nullopt;
    }
    return CommandResponse{static_cast<std::uint16_t>(in->correlationIdentifier),
                           static_cast<std::uint32_t>(in->rAN_AIOT_Device_NGAP_ID),
                           octets_in(in->aIoT_NASPDU)};
}

template <typename T> Bytes coded_done(asn_TYPE_descriptor_t& type, const Done& in) {
    Owned<T> out(type);
    out->correlationIdentifier = in.correlation;
    return out.octets();
}
template <typename T>
std::optional<Transfer> done(asn_TYPE_descriptor_t& type, const Bytes& octets) {
    const auto in = decoded_value<T>(type, octets);
    if (in == nullptr || !within<std::uint16_t>(in->correlationIdentifier)) {
        return std::nullopt;
    }
    return Done{static_cast<std::uint16_t>(in->correlationIdentifier)};
}

// Of the three transfers with a cause that are no lists of IEs.
template <typename T> Bytes coded_because(asn_TYPE_descriptor_t& type, const Because& in) {
    Owned<T> out(type);
    out->correlationIdentifier = in.correlation;
    if constexpr (requires { out->rAN_AIOT_Device_NGAP_ID; }) {
        out->rAN_AIOT_Device_NGAP_ID = in.device.value_or(0);
    }
    return put(ensure(out->cause), in.cause) ? out.octets() : Bytes{};
}
template <typename T>
std::optional<Transfer> because(asn_TYPE_descriptor_t& type, const Bytes& octets) {
    const auto in = decoded_value<T>(type, octets);
    if (in == nullptr || !within<std::uint16_t>(in->correlationIdentifier)) {
        return std::nullopt;
    }
    const auto cause = cause_of(in->cause);
    if (!cause.has_value()) {
        return std::nullopt;
    }
    Because out{static_cast<std::uint16_t>(in->correlationIdentifier), std::nullopt, *cause};
    if constexpr (requires { in->rAN_AIOT_Device_NGAP_ID; }) {
        out.device = static_cast<std::uint32_t>(in->rAN_AIOT_Device_NGAP_ID);
    }
    return out;
}

Bytes coded_release(const Because& in) {
    Owned<AIOTSessionReleaseCommandTransfer_t> out(asn_DEF_AIOTSessionReleaseCommandTransfer);
    add(out->protocolIEs,
        kCorrelation,
        Criticality_reject,
        asn_DEF_AIoT_CorrelationIdentifier,
        AIoT_CorrelationIdentifier_t{in.correlation});
    Cause_t cause{};
    if (!put(cause, in.cause)) {
        return {};
    }
    add(out->protocolIEs, kCause, Criticality_ignore, asn_DEF_Cause, cause);
    return out.octets();
}
std::optional<Transfer> release(const Bytes& octets) {
    const auto in = decoded_value<AIOTSessionReleaseCommandTransfer_t>(
        asn_DEF_AIOTSessionReleaseCommandTransfer, octets);
    if (in == nullptr) {
        return std::nullopt;
    }
    const auto correlation = correlation_in(in->protocolIEs);
    const auto cause = cause_of(decoded<Cause_t>(in->protocolIEs, kCause, asn_DEF_Cause).get());
    if (!correlation.has_value() || !cause.has_value()) {
        return std::nullopt;
    }
    return Because{*correlation, std::nullopt, *cause};
}

bool of_command(Kind kind) {
    return kind == Kind::CommandRequest || kind == Kind::CommandResponse ||
           kind == Kind::CommandFailure;
}
bool of_failure(Kind kind) {
    return kind == Kind::InventoryFailure || kind == Kind::CommandFailure;
}

// The list of IEs of this message in the generated code, which has a member for each.
template <typename Pdu> auto* list_of(Pdu& pdu, Kind kind) {
    ConcreteProtocolIE_Container_t** out = nullptr;
    const auto take = [&](auto* outcome, auto present, auto&& member) {
        if (outcome != nullptr && outcome->value.present == present) {
            out = &member(outcome->value.choice).protocolIEs;
        }
    };
#define NGAP_AIOT_TAKE(OUTCOME, TYPE, MESSAGE)                                                     \
    take(pdu.choice.OUTCOME, TYPE##__value_PR_##MESSAGE, [](auto& choice) -> auto& {               \
        return choice.MESSAGE;                                                                     \
    });                                                                                            \
    break
    switch (kind) {
        case Kind::InventoryRequest:
            NGAP_AIOT_TAKE(initiatingMessage, InitiatingMessage, InventoryRequest);
        case Kind::InventoryResponse:
            NGAP_AIOT_TAKE(successfulOutcome, SuccessfulOutcome, InventoryResponse);
        case Kind::InventoryFailure:
            NGAP_AIOT_TAKE(unsuccessfulOutcome, UnsuccessfulOutcome, InventoryFailure);
        case Kind::InventoryReport:
            NGAP_AIOT_TAKE(initiatingMessage, InitiatingMessage, InventoryReport);
        case Kind::CommandRequest:
            NGAP_AIOT_TAKE(initiatingMessage, InitiatingMessage, CommandRequest);
        case Kind::CommandResponse:
            NGAP_AIOT_TAKE(successfulOutcome, SuccessfulOutcome, CommandResponse);
        case Kind::CommandFailure:
            NGAP_AIOT_TAKE(unsuccessfulOutcome, UnsuccessfulOutcome, CommandFailure);
        case Kind::SessionReleaseCommand:
            NGAP_AIOT_TAKE(initiatingMessage, InitiatingMessage, AIOTSessionReleaseCommand);
        case Kind::SessionReleaseComplete:
            NGAP_AIOT_TAKE(successfulOutcome, SuccessfulOutcome, AIOTSessionReleaseComplete);
        case Kind::SessionReleaseRequest:
            NGAP_AIOT_TAKE(initiatingMessage, InitiatingMessage, AIOTSessionReleaseRequest);
    }
#undef NGAP_AIOT_TAKE
    return out;
}

} // namespace

long procedure_of(Kind kind) {
    return row(kind).procedure;
}
const char* name_of(Kind kind) {
    return row(kind).name;
}
std::optional<Kind> kind_of(const std::string& name) {
    for (std::size_t i = 0; i < kRows.size(); ++i) {
        if (name == kRows.at(i).name) {
            return static_cast<Kind>(i);
        }
    }
    return std::nullopt;
}

Bytes encode(const Message& message) {
    if (message.aiotf.size() < 16 || message.transfer.empty() ||
        message.device.has_value() != of_command(message.kind) ||
        message.cause.has_value() != of_failure(message.kind)) {
        return {};
    }
    Owned<NGAP_PDU_t> pdu(asn_DEF_NGAP_PDU);
    const auto procedure = row(message.kind).procedure;
    pdu->present = row(message.kind).outcome;
    const auto begin = [&](auto*& member, auto present) {
        auto& out = ensure(member);
        out.procedureCode = procedure;
        out.criticality = Criticality_reject; // of all five, 9.4.3
        out.value.present = present;
    };
    switch (message.kind) {
        case Kind::InventoryRequest:
            begin(pdu->choice.initiatingMessage, InitiatingMessage__value_PR_InventoryRequest);
            break;
        case Kind::InventoryResponse:
            begin(pdu->choice.successfulOutcome, SuccessfulOutcome__value_PR_InventoryResponse);
            break;
        case Kind::InventoryFailure:
            begin(pdu->choice.unsuccessfulOutcome, UnsuccessfulOutcome__value_PR_InventoryFailure);
            break;
        case Kind::InventoryReport:
            begin(pdu->choice.initiatingMessage, InitiatingMessage__value_PR_InventoryReport);
            break;
        case Kind::CommandRequest:
            begin(pdu->choice.initiatingMessage, InitiatingMessage__value_PR_CommandRequest);
            break;
        case Kind::CommandResponse:
            begin(pdu->choice.successfulOutcome, SuccessfulOutcome__value_PR_CommandResponse);
            break;
        case Kind::CommandFailure:
            begin(pdu->choice.unsuccessfulOutcome, UnsuccessfulOutcome__value_PR_CommandFailure);
            break;
        case Kind::SessionReleaseCommand:
            begin(pdu->choice.initiatingMessage,
                  InitiatingMessage__value_PR_AIOTSessionReleaseCommand);
            break;
        case Kind::SessionReleaseComplete:
            begin(pdu->choice.successfulOutcome,
                  SuccessfulOutcome__value_PR_AIOTSessionReleaseComplete);
            break;
        case Kind::SessionReleaseRequest:
            begin(pdu->choice.initiatingMessage,
                  InitiatingMessage__value_PR_AIOTSessionReleaseRequest);
            break;
    }
    auto& ies = *list_of(*pdu, message.kind);
    // 9.4.4: what the peer does with an IE that it does not know.
    const long ies_criticality =
        of_failure(message.kind) || message.kind == Kind::SessionReleaseComplete
            ? Criticality_ignore
            : Criticality_reject;
    AIOTFIdentifier_t aiotf{};
    fill(aiotf, Bytes(message.aiotf.begin(), message.aiotf.end()));
    add(ies, kAiotf, ies_criticality, asn_DEF_AIOTFIdentifier, aiotf);
    add(ies,
        kCorrelation,
        ies_criticality,
        asn_DEF_AIoT_CorrelationIdentifier,
        AIoT_CorrelationIdentifier_t{message.correlation});
    if (message.device.has_value()) {
        add(ies,
            kDevice,
            ies_criticality,
            asn_DEF_RAN_AIOT_Device_NGAP_ID,
            RAN_AIOT_Device_NGAP_ID_t{*message.device});
    }
    OCTET_STRING_t transfer{};
    fill(transfer, message.transfer);
    add(ies,
        kFirstTransfer + static_cast<long>(message.kind),
        ies_criticality,
        asn_DEF_OCTET_STRING,
        transfer);
    if (message.cause.has_value()) {
        Cause_t cause{};
        if (!put(cause, *message.cause)) {
            return {};
        }
        add(ies, kCause, Criticality_ignore, asn_DEF_Cause, cause);
    }
    return encode_pdu(*pdu);
}

std::optional<Message> read(const Bytes& bytes) {
    const std::shared_ptr<NGAP_PDU_t> pdu(decode_pdu(bytes), [](NGAP_PDU_t* p) {
        if (p != nullptr) {
            ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, p);
        }
    });
    if (pdu == nullptr) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < kRows.size(); ++i) {
        const auto kind = static_cast<Kind>(i);
        if (kRows.at(i).outcome != pdu->present) {
            continue;
        }
        auto* list = list_of(*pdu, kind);
        if (list == nullptr) {
            continue;
        }
        const auto* ies = *list;
        const auto aiotf = decoded<AIOTFIdentifier_t>(ies, kAiotf, asn_DEF_AIOTFIdentifier);
        const auto correlation = correlation_in(ies);
        const auto transfer = decoded<OCTET_STRING_t>(
            ies, kFirstTransfer + static_cast<long>(kind), asn_DEF_OCTET_STRING);
        if (aiotf == nullptr || !correlation.has_value() || transfer == nullptr) {
            return std::nullopt;
        }
        Message out{kind,
                    std::string(aiotf->buf, aiotf->buf + aiotf->size),
                    *correlation,
                    std::nullopt,
                    std::nullopt,
                    octets_in(*transfer)};
        if (of_command(kind)) {
            out.device = device_in(ies);
        }
        if (of_failure(kind)) {
            out.cause = cause_of(decoded<Cause_t>(ies, kCause, asn_DEF_Cause).get());
        }
        if (out.device.has_value() != of_command(kind) ||
            out.cause.has_value() != of_failure(kind)) {
            return std::nullopt;
        }
        return out;
    }
    return std::nullopt;
}

Bytes encode_transfer(Kind kind, const Transfer& transfer) {
    const auto when = [&]<typename T>(const T*, auto&& code) {
        const auto* value = std::get_if<T>(&transfer);
        return value == nullptr ? Bytes{} : code(*value);
    };
    constexpr const Done* kDone = nullptr;
    constexpr const Because* kBecause = nullptr;
    switch (kind) {
        case Kind::InventoryRequest:
            return when(static_cast<const InventoryRequest*>(nullptr),
                        [](const auto& t) { return coded(t); });
        case Kind::InventoryReport:
            return when(static_cast<const InventoryReport*>(nullptr),
                        [](const auto& t) { return coded(t); });
        case Kind::CommandRequest:
            return when(static_cast<const CommandRequest*>(nullptr),
                        [](const auto& t) { return coded(t); });
        case Kind::CommandResponse:
            return when(static_cast<const CommandResponse*>(nullptr),
                        [](const auto& t) { return coded(t); });
        case Kind::InventoryResponse:
            return when(kDone, [](const auto& t) {
                return coded_done<InventoryResponseTransfer_t>(asn_DEF_InventoryResponseTransfer,
                                                               t);
            });
        case Kind::SessionReleaseComplete:
            return when(kDone, [](const auto& t) {
                return coded_done<AIOTSessionReleaseCompleteTransfer_t>(
                    asn_DEF_AIOTSessionReleaseCompleteTransfer, t);
            });
        case Kind::InventoryFailure:
            return when(kBecause, [](const auto& t) {
                return coded_because<InventoryFailureTransfer_t>(asn_DEF_InventoryFailureTransfer,
                                                                 t);
            });
        case Kind::CommandFailure:
            return when(kBecause, [](const auto& t) {
                return coded_because<CommandFailureTransfer_t>(asn_DEF_CommandFailureTransfer, t);
            });
        case Kind::SessionReleaseRequest:
            return when(kBecause, [](const auto& t) {
                return coded_because<AIOTSessionReleaseRequestTransfer_t>(
                    asn_DEF_AIOTSessionReleaseRequestTransfer, t);
            });
        case Kind::SessionReleaseCommand:
            return when(kBecause, [](const auto& t) { return coded_release(t); });
    }
    return {};
}

std::optional<Transfer> read_transfer(Kind kind, const Bytes& octets) {
    switch (kind) {
        case Kind::InventoryRequest:
            return inventory_request(octets);
        case Kind::InventoryReport:
            return inventory_report(octets);
        case Kind::CommandRequest:
            return command_request(octets);
        case Kind::CommandResponse:
            return command_response(octets);
        case Kind::InventoryResponse:
            return done<InventoryResponseTransfer_t>(asn_DEF_InventoryResponseTransfer, octets);
        case Kind::SessionReleaseComplete:
            return done<AIOTSessionReleaseCompleteTransfer_t>(
                asn_DEF_AIOTSessionReleaseCompleteTransfer, octets);
        case Kind::InventoryFailure:
            return because<InventoryFailureTransfer_t>(asn_DEF_InventoryFailureTransfer, octets);
        case Kind::CommandFailure:
            return because<CommandFailureTransfer_t>(asn_DEF_CommandFailureTransfer, octets);
        case Kind::SessionReleaseRequest:
            return because<AIOTSessionReleaseRequestTransfer_t>(
                asn_DEF_AIOTSessionReleaseRequestTransfer, octets);
        case Kind::SessionReleaseCommand:
            return release(octets);
    }
    return std::nullopt;
}

} // namespace ngap::aiot
