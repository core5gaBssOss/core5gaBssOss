#include "ngap_core/warning.hpp"

#include <algorithm>
#include <cstdlib>
#include <memory>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <BroadcastCancelledAreaList.h>
#include <BroadcastCompletedAreaList.h>
#include <CancelledCellsInEAI-NR-Item.h>
#include <CancelledCellsInEAI-NR.h>
#include <CancelledCellsInTAI-NR-Item.h>
#include <CancelledCellsInTAI-NR.h>
#include <CellIDBroadcastNR-Item.h>
#include <CellIDBroadcastNR.h>
#include <CellIDCancelledNR-Item.h>
#include <CellIDCancelledNR.h>
#include <CellIDListForRestart.h>
#include <CompletedCellsInEAI-NR-Item.h>
#include <CompletedCellsInEAI-NR.h>
#include <CompletedCellsInTAI-NR-Item.h>
#include <CompletedCellsInTAI-NR.h>
#include <ConcurrentWarningMessageInd.h>
#include <DataCodingScheme.h>
#include <EmergencyAreaIDBroadcastNR-Item.h>
#include <EmergencyAreaIDBroadcastNR.h>
#include <EmergencyAreaIDCancelledNR-Item.h>
#include <EmergencyAreaIDCancelledNR.h>
#include <EmergencyAreaIDList.h>
#include <GNB-ID.h>
#include <GlobalGNB-ID.h>
#include <GlobalRANNodeID.h>
#include <InitiatingMessage.h>
#include <MessageIdentifier.h>
#include <NR-CGI.h>
#include <NR-CGIList.h>
#include <NR-CGIListForWarning.h>
#include <NumberOfBroadcastsRequested.h>
#include <PWSFailedCellIDList.h>
#include <RepetitionPeriod.h>
#include <SerialNumber.h>
#include <SuccessfulOutcome.h>
#include <TAI.h>
#include <TAIBroadcastNR-Item.h>
#include <TAIBroadcastNR.h>
#include <TAICancelledNR-Item.h>
#include <TAICancelledNR.h>
#include <TAIListForWarning.h>
#include <WarningAreaList.h>
#include <WarningMessageContents.h>
#include <WarningType.h>
}

namespace ngap::warning {

namespace {

// ProtocolIE-ID, TS 38.413 9.4.7 (specs/NGAP/ngap-17.9.asn).
constexpr long kBroadcastCancelledAreaList = 12;
constexpr long kBroadcastCompletedAreaList = 13;
constexpr long kCellIdListForRestart = 16;
constexpr long kConcurrentWarningMessageInd = 17;
constexpr long kDataCodingScheme = 20;
constexpr long kGlobalRanNodeId = 27;
constexpr long kMessageIdentifier = 35;
constexpr long kNumberOfBroadcastsRequested = 47;
constexpr long kPwsFailedCellIdList = 81;
constexpr long kRepetitionPeriod = 87;
constexpr long kSerialNumber = 95;
constexpr long kWarningAreaList = 122;
constexpr long kWarningMessageContents = 123;
constexpr long kWarningType = 125;

using Bytes = std::vector<std::uint8_t>;

void fill(OCTET_STRING_t& out, const Bytes& octets) {
    OCTET_STRING_fromBuf(
        &out, reinterpret_cast<const char*>(octets.data()), static_cast<int>(octets.size()));
}

// The low `bits` of `value`, left-justified in whole octets.
void fill(BIT_STRING_t& out, std::uint64_t value, int bits) {
    const int octets = (bits + 7) / 8;
    out.buf = static_cast<std::uint8_t*>(std::calloc(1, static_cast<std::size_t>(octets)));
    out.size = static_cast<std::size_t>(octets);
    out.bits_unused = octets * 8 - bits;
    value <<= out.bits_unused;
    for (int i = octets - 1; i >= 0; --i, value >>= 8) {
        out.buf[i] = static_cast<std::uint8_t>(value);
    }
}
std::uint64_t number(const BIT_STRING_t& in) {
    std::uint64_t out = 0;
    for (std::size_t i = 0; i < in.size && i < 8; ++i) {
        out = out << 8 | in.buf[i];
    }
    return out >> in.bits_unused;
}

bool digits(const std::string& text, std::size_t least, std::size_t most) {
    return text.size() >= least && text.size() <= most &&
           std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}
bool usable(const Plmn& plmn) {
    return digits(plmn.mcc, 3, 3) && digits(plmn.mnc, 2, 3);
}

// 9.3.3.5
Bytes octets_of(const Plmn& plmn) {
    const auto digit = [](char c) { return static_cast<std::uint8_t>(c - '0'); };
    const bool three = plmn.mnc.size() == 3;
    const auto last = [&](std::size_t i) { return digit(plmn.mnc[three ? i + 1 : i]); };
    return {static_cast<std::uint8_t>(digit(plmn.mcc[1]) << 4 | digit(plmn.mcc[0])),
            static_cast<std::uint8_t>((three ? digit(plmn.mnc[0]) : 0xF) << 4 | digit(plmn.mcc[2])),
            static_cast<std::uint8_t>(last(1) << 4 | last(0))};
}
Plmn plmn_of(const OCTET_STRING_t& in) {
    if (in.size != 3) {
        return {};
    }
    const auto digit = [&](int octet, int shift) {
        return static_cast<char>('0' + ((in.buf[octet] >> shift) & 0xF));
    };
    Plmn out{{digit(0, 0), digit(0, 4), digit(1, 0)}, {digit(2, 0), digit(2, 4)}};
    if (in.buf[1] >> 4 != 0xF) {
        out.mnc.insert(out.mnc.begin(), digit(1, 4));
    }
    return out;
}

template <typename T> T* allocate() {
    return static_cast<T*>(std::calloc(1, sizeof(T)));
}

// Adds the IE and frees `value`.
template <typename T>
void add(ConcreteProtocolIE_Container_t*& ies,
         long id,
         long criticality,
         asn_TYPE_descriptor_t& type,
         T value) {
    add_ie(ies, make_ie(id, criticality, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}

void add_identity(ConcreteProtocolIE_Container_t*& ies,
                  std::uint16_t message_id,
                  std::uint16_t serial) {
    for (const auto& [id, value] :
         {std::pair{kMessageIdentifier, message_id}, std::pair{kSerialNumber, serial}}) {
        BIT_STRING_t bits{};
        fill(bits, value, 16);
        add(ies, id, Criticality_reject, asn_DEF_MessageIdentifier, bits); // both SIZE(16)
    }
}

// False: an area that cannot be coded.
bool add_area(ConcreteProtocolIE_Container_t*& ies, const Area& area) {
    if (std::holds_alternative<std::monostate>(area)) {
        return true;
    }
    WarningAreaList_t list{};
    bool good = true;
    if (const auto* tais = std::get_if<std::vector<Tai>>(&area)) {
        list.present = WarningAreaList_PR_tAIListForWarning;
        auto& out = ensure(list.choice.tAIListForWarning);
        for (const auto& tai : *tais) {
            good = good && usable(tai.plmn) && tai.tac <= 0xFFFFFF;
            if (good) {
                auto* item = allocate<TAI_t>();
                fill(item->pLMNIdentity, octets_of(tai.plmn));
                fill(item->tAC,
                     Bytes{static_cast<std::uint8_t>(tai.tac >> 16),
                           static_cast<std::uint8_t>(tai.tac >> 8),
                           static_cast<std::uint8_t>(tai.tac)});
                ASN_SEQUENCE_ADD(&out.list, item);
            }
        }
        good = good && !tais->empty();
    } else if (const auto* cells = std::get_if<std::vector<Cell>>(&area)) {
        list.present = WarningAreaList_PR_nR_CGIListForWarning;
        auto& out = ensure(list.choice.nR_CGIListForWarning);
        for (const auto& cell : *cells) {
            good = good && usable(cell.plmn) && cell.id >> 36 == 0;
            if (good) {
                auto* item = allocate<NR_CGI_t>();
                fill(item->pLMNIdentity, octets_of(cell.plmn));
                fill(item->nRCellIdentity, cell.id, 36);
                ASN_SEQUENCE_ADD(&out.list, item);
            }
        }
        good = good && !cells->empty();
    } else {
        const auto& areas = std::get<std::vector<EmergencyArea>>(area);
        list.present = WarningAreaList_PR_emergencyAreaIDList;
        auto& out = ensure(list.choice.emergencyAreaIDList);
        for (const auto& [id] : areas) {
            good = good && id <= 0xFFFFFF;
            auto* item = allocate<EmergencyAreaID_t>();
            fill(*item,
                 Bytes{static_cast<std::uint8_t>(id >> 16),
                       static_cast<std::uint8_t>(id >> 8),
                       static_cast<std::uint8_t>(id)});
            ASN_SEQUENCE_ADD(&out.list, item);
        }
        good = good && !areas.empty();
    }
    add(ies, kWarningAreaList, Criticality_ignore, asn_DEF_WarningAreaList, list);
    return good;
}

Bytes finish(long procedure, InitiatingMessage__value value, bool good) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = allocate<InitiatingMessage_t>();
    pdu.choice.initiatingMessage->procedureCode = procedure;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value = value;
    auto out = good ? encode_pdu(pdu) : Bytes{};
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return out;
}

template <typename T>
std::shared_ptr<T>
decoded(const ConcreteProtocolIE_Container_t* ies, long id, asn_TYPE_descriptor_t& type) {
    const auto* ie = find_ie(ies, id);
    return {ie == nullptr ? nullptr : static_cast<T*>(decode_ie_value(&type, *ie)), [&type](T* p) {
                if (p != nullptr) {
                    ASN_STRUCT_FREE(type, p);
                }
            }};
}

Cell cell_of(const NR_CGI_t& in) {
    return {plmn_of(in.pLMNIdentity), number(in.nRCellIdentity)};
}

// The cells of a list whose items have an nR_CGI.
template <typename List> void take_cells(const List* list, std::vector<Cell>& out) {
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        if (const auto* cgi = list->list.array[i]->nR_CGI; cgi != nullptr) {
            out.push_back(cell_of(*cgi));
        }
    }
}

void take_completed(const BroadcastCompletedAreaList_t& list, std::vector<Cell>& out) {
    if (list.present == BroadcastCompletedAreaList_PR_cellIDBroadcastNR) {
        take_cells(list.choice.cellIDBroadcastNR, out);
    } else if (list.present == BroadcastCompletedAreaList_PR_tAIBroadcastNR) {
        const auto& tais = list.choice.tAIBroadcastNR->list;
        for (int i = 0; i < tais.count; ++i) {
            take_cells(tais.array[i]->completedCellsInTAI_NR, out);
        }
    } else if (list.present == BroadcastCompletedAreaList_PR_emergencyAreaIDBroadcastNR) {
        const auto& areas = list.choice.emergencyAreaIDBroadcastNR->list;
        for (int i = 0; i < areas.count; ++i) {
            take_cells(areas.array[i]->completedCellsInEAI_NR, out);
        }
    }
}
void take_cancelled(const BroadcastCancelledAreaList_t& list, std::vector<Cell>& out) {
    if (list.present == BroadcastCancelledAreaList_PR_cellIDCancelledNR) {
        take_cells(list.choice.cellIDCancelledNR, out);
    } else if (list.present == BroadcastCancelledAreaList_PR_tAICancelledNR) {
        const auto& tais = list.choice.tAICancelledNR->list;
        for (int i = 0; i < tais.count; ++i) {
            take_cells(tais.array[i]->cancelledCellsInTAI_NR, out);
        }
    } else if (list.present == BroadcastCancelledAreaList_PR_emergencyAreaIDCancelledNR) {
        const auto& areas = list.choice.emergencyAreaIDCancelledNR->list;
        for (int i = 0; i < areas.count; ++i) {
            take_cells(areas.array[i]->cancelledCellsInEAI_NR, out);
        }
    }
}
void take_list(const NR_CGIList_t* list, std::vector<Cell>& out) {
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        out.push_back(cell_of(*list->list.array[i]));
    }
}

std::optional<GnbId> gnb_of(const GlobalRANNodeID_t& in) {
    if (in.present != GlobalRANNodeID_PR_globalGNB_ID || in.choice.globalGNB_ID == nullptr ||
        in.choice.globalGNB_ID->gNB_ID == nullptr ||
        in.choice.globalGNB_ID->gNB_ID->present != GNB_ID_PR_gNB_ID) {
        return std::nullopt; // an ng-eNB
    }
    const auto& bits = in.choice.globalGNB_ID->gNB_ID->choice.gNB_ID;
    return GnbId{plmn_of(in.choice.globalGNB_ID->pLMNIdentity),
                 static_cast<std::uint32_t>(number(bits)),
                 static_cast<int>(bits.size * 8) - bits.bits_unused};
}

} // namespace

Bytes encode(const WriteReplace& request) {
    if (request.repetition_seconds > 131071 || request.contents.size() > 9600 ||
        request.contents.empty() == request.coding.has_value()) {
        return {};
    }
    InitiatingMessage__value value{};
    value.present = InitiatingMessage__value_PR_WriteReplaceWarningRequest;
    auto& ies = value.choice.WriteReplaceWarningRequest.protocolIEs;
    add_identity(ies, request.message_id, request.serial);
    const bool good = add_area(ies, request.area);
    add(ies,
        kRepetitionPeriod,
        Criticality_reject,
        asn_DEF_RepetitionPeriod,
        RepetitionPeriod_t{request.repetition_seconds});
    add(ies,
        kNumberOfBroadcastsRequested,
        Criticality_reject,
        asn_DEF_NumberOfBroadcastsRequested,
        NumberOfBroadcastsRequested_t{request.broadcasts});
    if (request.etws_type.has_value()) {
        WarningType_t type{};
        fill(type,
             Bytes{static_cast<std::uint8_t>(*request.etws_type >> 8),
                   static_cast<std::uint8_t>(*request.etws_type)});
        add(ies, kWarningType, Criticality_ignore, asn_DEF_WarningType, type);
    }
    if (request.coding.has_value()) {
        DataCodingScheme_t coding{};
        fill(coding, *request.coding, 8);
        add(ies, kDataCodingScheme, Criticality_ignore, asn_DEF_DataCodingScheme, coding);
        WarningMessageContents_t contents{};
        fill(contents, request.contents);
        add(ies,
            kWarningMessageContents,
            Criticality_ignore,
            asn_DEF_WarningMessageContents,
            contents);
    }
    if (request.concurrent) {
        add(ies,
            kConcurrentWarningMessageInd,
            Criticality_reject,
            asn_DEF_ConcurrentWarningMessageInd,
            ConcurrentWarningMessageInd_t{ConcurrentWarningMessageInd_true});
    }
    return finish(kWriteReplace, value, good);
}

Bytes encode_cancel(std::uint16_t message_id, std::uint16_t serial, const Area& area) {
    InitiatingMessage__value value{};
    value.present = InitiatingMessage__value_PR_PWSCancelRequest;
    auto& ies = value.choice.PWSCancelRequest.protocolIEs;
    add_identity(ies, message_id, serial);
    const bool good = add_area(ies, area);
    return finish(kPwsCancel, value, good);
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
    Message out;
    const ConcreteProtocolIE_Container_t* ies = nullptr;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage) {
        const auto& value = pdu->choice.initiatingMessage->value;
        out.procedure = pdu->choice.initiatingMessage->procedureCode;
        if (value.present == InitiatingMessage__value_PR_WriteReplaceWarningRequest) {
            ies = value.choice.WriteReplaceWarningRequest.protocolIEs;
            out.request = true;
        } else if (value.present == InitiatingMessage__value_PR_PWSCancelRequest) {
            ies = value.choice.PWSCancelRequest.protocolIEs;
            out.request = true;
        } else if (value.present == InitiatingMessage__value_PR_PWSRestartIndication) {
            ies = value.choice.PWSRestartIndication.protocolIEs;
        } else if (value.present == InitiatingMessage__value_PR_PWSFailureIndication) {
            ies = value.choice.PWSFailureIndication.protocolIEs;
        }
    } else if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
        const auto& value = pdu->choice.successfulOutcome->value;
        out.procedure = pdu->choice.successfulOutcome->procedureCode;
        if (value.present == SuccessfulOutcome__value_PR_WriteReplaceWarningResponse) {
            ies = value.choice.WriteReplaceWarningResponse.protocolIEs;
        } else if (value.present == SuccessfulOutcome__value_PR_PWSCancelResponse) {
            ies = value.choice.PWSCancelResponse.protocolIEs;
        }
    }
    if (ies == nullptr) {
        return std::nullopt;
    }
    if (out.procedure == kPwsRestart || out.procedure == kPwsFailure) {
        const auto node =
            decoded<GlobalRANNodeID_t>(ies, kGlobalRanNodeId, asn_DEF_GlobalRANNodeID);
        if (node == nullptr) {
            return std::nullopt;
        }
        out.gnb = gnb_of(*node);
        const auto restarted = decoded<CellIDListForRestart_t>(
            ies, kCellIdListForRestart, asn_DEF_CellIDListForRestart);
        if (restarted != nullptr &&
            restarted->present == CellIDListForRestart_PR_nR_CGIListforRestart) {
            take_list(restarted->choice.nR_CGIListforRestart, out.cells);
        }
        const auto failed =
            decoded<PWSFailedCellIDList_t>(ies, kPwsFailedCellIdList, asn_DEF_PWSFailedCellIDList);
        if (failed != nullptr && failed->present == PWSFailedCellIDList_PR_nR_CGI_PWSFailedList) {
            take_list(failed->choice.nR_CGI_PWSFailedList, out.cells);
        }
        return out;
    }
    const auto id =
        decoded<MessageIdentifier_t>(ies, kMessageIdentifier, asn_DEF_MessageIdentifier);
    const auto serial = decoded<SerialNumber_t>(ies, kSerialNumber, asn_DEF_SerialNumber);
    if (id == nullptr || serial == nullptr) {
        return std::nullopt;
    }
    out.message_id = static_cast<std::uint16_t>(number(*id));
    out.serial = static_cast<std::uint16_t>(number(*serial));
    if (const auto completed = decoded<BroadcastCompletedAreaList_t>(
            ies, kBroadcastCompletedAreaList, asn_DEF_BroadcastCompletedAreaList)) {
        out.has_area_list = true;
        take_completed(*completed, out.cells);
    }
    if (const auto cancelled = decoded<BroadcastCancelledAreaList_t>(
            ies, kBroadcastCancelledAreaList, asn_DEF_BroadcastCancelledAreaList)) {
        out.has_area_list = true;
        take_cancelled(*cancelled, out.cells);
    }
    return out;
}

} // namespace ngap::warning
