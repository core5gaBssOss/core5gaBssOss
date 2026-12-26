#pragma once

// What a gNB sends in the warning message transmission procedures of NGAP, for tests (ADR-0910).

#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/warning.hpp"

extern "C" {
#include <BroadcastCancelledAreaList.h>
#include <BroadcastCompletedAreaList.h>
#include <CellIDBroadcastNR-Item.h>
#include <CellIDBroadcastNR.h>
#include <CellIDCancelledNR-Item.h>
#include <CellIDCancelledNR.h>
#include <CellIDListForRestart.h>
#include <GNB-ID.h>
#include <GlobalGNB-ID.h>
#include <GlobalRANNodeID.h>
#include <InitiatingMessage.h>
#include <MessageIdentifier.h>
#include <NGAP-PDU.h>
#include <NR-CGI.h>
#include <NR-CGIList.h>
#include <SuccessfulOutcome.h>
}

namespace nf_test {

template <typename T> T* zeroed() {
    return static_cast<T*>(std::calloc(1, sizeof(T)));
}

// PLMN 999/70, that of all tests. The cells are 36 bits.
inline OCTET_STRING_t warning_plmn() {
    const char octets[] = {'\x99', '\xf9', '\x07'};
    OCTET_STRING_t out{};
    OCTET_STRING_fromBuf(&out, octets, 3);
    return out;
}
inline BIT_STRING_t warning_bits(std::uint64_t value, int bits) {
    BIT_STRING_t out{};
    out.size = static_cast<std::size_t>((bits + 7) / 8);
    out.bits_unused = static_cast<int>(out.size * 8) - bits;
    out.buf = static_cast<std::uint8_t*>(std::calloc(out.size, 1));
    value <<= static_cast<unsigned>(out.bits_unused);
    for (std::size_t i = out.size; i-- > 0; value >>= 8U) {
        out.buf[i] = static_cast<std::uint8_t>(value);
    }
    return out;
}
inline NR_CGI_t warning_cell(std::uint64_t cell) {
    NR_CGI_t out{};
    out.pLMNIdentity = warning_plmn();
    out.nRCellIdentity = warning_bits(cell, 36);
    return out;
}
template <typename T>
void add_warning_ie(ConcreteProtocolIE_Container_t*& ies,
                    long id,
                    long criticality,
                    asn_TYPE_descriptor_t& type,
                    T value) {
    ngap::add_ie(ies, ngap::make_ie(id, criticality, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}
inline std::vector<std::uint8_t> encoded(NGAP_PDU_t& pdu) {
    auto out = ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return out;
}

// WRITE-REPLACE WARNING RESPONSE or PWS CANCEL RESPONSE; without cells there is no area list.
inline std::vector<std::uint8_t> warning_answer(long procedure,
                                                std::uint16_t message_id,
                                                std::uint16_t serial,
                                                const std::vector<std::uint64_t>& cells) {
    const bool cancel = procedure == ngap::warning::kPwsCancel;
    ConcreteProtocolIE_Container_t* ies = nullptr;
    add_warning_ie(
        ies, 35, Criticality_reject, asn_DEF_MessageIdentifier, warning_bits(message_id, 16));
    add_warning_ie(
        ies, 95, Criticality_reject, asn_DEF_MessageIdentifier, warning_bits(serial, 16));
    if (!cells.empty() && cancel) {
        BroadcastCancelledAreaList_t list{};
        list.present = BroadcastCancelledAreaList_PR_cellIDCancelledNR;
        list.choice.cellIDCancelledNR = zeroed<CellIDCancelledNR_t>();
        for (const auto cell : cells) {
            auto* item = zeroed<CellIDCancelledNR_Item_t>();
            item->nR_CGI = zeroed<NR_CGI_t>();
            *item->nR_CGI = warning_cell(cell);
            item->numberOfBroadcasts = 3;
            ASN_SEQUENCE_ADD(&list.choice.cellIDCancelledNR->list, item);
        }
        add_warning_ie(ies, 12, Criticality_ignore, asn_DEF_BroadcastCancelledAreaList, list);
    } else if (!cells.empty()) {
        BroadcastCompletedAreaList_t list{};
        list.present = BroadcastCompletedAreaList_PR_cellIDBroadcastNR;
        list.choice.cellIDBroadcastNR = zeroed<CellIDBroadcastNR_t>();
        for (const auto cell : cells) {
            auto* item = zeroed<CellIDBroadcastNR_Item_t>();
            item->nR_CGI = zeroed<NR_CGI_t>();
            *item->nR_CGI = warning_cell(cell);
            ASN_SEQUENCE_ADD(&list.choice.cellIDBroadcastNR->list, item);
        }
        add_warning_ie(ies, 13, Criticality_ignore, asn_DEF_BroadcastCompletedAreaList, list);
    }
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    auto* outcome = zeroed<SuccessfulOutcome_t>();
    outcome->procedureCode = procedure;
    outcome->criticality = Criticality_reject;
    if (cancel) {
        outcome->value.present = SuccessfulOutcome__value_PR_PWSCancelResponse;
        outcome->value.choice.PWSCancelResponse.protocolIEs = ies;
    } else {
        outcome->value.present = SuccessfulOutcome__value_PR_WriteReplaceWarningResponse;
        outcome->value.choice.WriteReplaceWarningResponse.protocolIEs = ies;
    }
    pdu.choice.successfulOutcome = outcome;
    return encoded(pdu);
}

// PWS RESTART INDICATION of a gNB with an ID of 32 bits (without its list of tracking areas).
inline std::vector<std::uint8_t> warning_restart(std::uint32_t gnb,
                                                 const std::vector<std::uint64_t>& cells) {
    ConcreteProtocolIE_Container_t* ies = nullptr;
    CellIDListForRestart_t list{};
    list.present = CellIDListForRestart_PR_nR_CGIListforRestart;
    list.choice.nR_CGIListforRestart = zeroed<NR_CGIList_t>();
    for (const auto cell : cells) {
        auto* item = zeroed<NR_CGI_t>();
        *item = warning_cell(cell);
        ASN_SEQUENCE_ADD(&list.choice.nR_CGIListforRestart->list, item);
    }
    add_warning_ie(ies, 16, Criticality_reject, asn_DEF_CellIDListForRestart, list);
    GlobalRANNodeID_t node{};
    node.present = GlobalRANNodeID_PR_globalGNB_ID;
    node.choice.globalGNB_ID = zeroed<GlobalGNB_ID_t>();
    node.choice.globalGNB_ID->pLMNIdentity = warning_plmn();
    node.choice.globalGNB_ID->gNB_ID = zeroed<GNB_ID_t>();
    node.choice.globalGNB_ID->gNB_ID->present = GNB_ID_PR_gNB_ID;
    node.choice.globalGNB_ID->gNB_ID->choice.gNB_ID = warning_bits(gnb, 32);
    add_warning_ie(ies, 27, Criticality_reject, asn_DEF_GlobalRANNodeID, node);
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    auto* message = zeroed<InitiatingMessage_t>();
    message->procedureCode = ngap::warning::kPwsRestart;
    message->criticality = Criticality_ignore;
    message->value.present = InitiatingMessage__value_PR_PWSRestartIndication;
    message->value.choice.PWSRestartIndication.protocolIEs = ies;
    pdu.choice.initiatingMessage = message;
    return encoded(pdu);
}

} // namespace nf_test
