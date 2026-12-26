#include "paging.hpp"

#include <FiveG-S-TMSI.h>
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <Paging.h>
#include <TAI.h>
#include <TAIListForPaging.h>
#include <TAIListForPagingItem.h>
#include <UEPagingIdentity.h>
#include <UERadioCapabilityForPaging.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationNR.h>
#include <cstdlib>
#include <cstring>

#include "ngap_core/ngap_codec.hpp"

namespace amf::paging {

namespace {

// specs/NGAP/ngap-17.9.asn: id-Paging ProcedureCode ::= 24 (line 11303); ProtocolIE-IDs
// id-TAIListForPaging 103 (11565), id-UEPagingIdentity 115 (11576), id-UserLocationInformation
// 121. PagingIEs gives both mandatory IEs CRITICALITY ignore, and the paging elementary procedure
// is CRITICALITY ignore (line 659).
constexpr long kProcedurePaging = 24;
constexpr long kIdTaiListForPaging = 103;
constexpr long kIdUePagingIdentity = 115;
constexpr long kIdUeRadioCapabilityForPaging = 118;
constexpr long kIdUserLocationInformation = 121;

void set_octets(OCTET_STRING_t& out, const std::uint8_t* data, std::size_t len) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(len == 0 ? 1 : len));
    if (len != 0) {
        std::memcpy(out.buf, data, len);
    }
    out.size = len;
}

// A BIT STRING of `bits` bits (<= 16) holding `value`, left-aligned as X.691 puts it on the wire:
// AMFSetID is SIZE(10), AMFPointer SIZE(6).
void set_bits(BIT_STRING_t& out, unsigned value, int bits) {
    const std::size_t bytes = static_cast<std::size_t>((bits + 7) / 8);
    out.buf = static_cast<std::uint8_t*>(std::calloc(bytes, 1));
    out.size = bytes;
    out.bits_unused = static_cast<int>(bytes * 8) - bits;
    const unsigned shifted = value << out.bits_unused;
    for (std::size_t i = 0; i < bytes; ++i) {
        out.buf[i] = static_cast<std::uint8_t>(shifted >> (8 * (bytes - 1 - i)));
    }
}

std::optional<unsigned> get_bits(const BIT_STRING_t& in, int bits) {
    const std::size_t bytes = static_cast<std::size_t>((bits + 7) / 8);
    if (in.buf == nullptr || in.size != bytes ||
        in.bits_unused != static_cast<int>(bytes * 8) - bits) {
        return std::nullopt;
    }
    unsigned value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value = (value << 8) | in.buf[i];
    }
    return value >> in.bits_unused;
}

// ADR-0659: the fork generates TAI members as pointers; an absent one is malformed input.
std::optional<Tai> tai_from(const TAI_t* tp) {
    if (tp == nullptr) {
        return std::nullopt;
    }
    const TAI_t& t = *tp;
    if (t.pLMNIdentity.buf == nullptr || t.pLMNIdentity.size != 3 || t.tAC.buf == nullptr ||
        t.tAC.size != 3) {
        return std::nullopt;
    }
    Tai out;
    std::memcpy(out.plmn.data(), t.pLMNIdentity.buf, 3);
    std::memcpy(out.tac.data(), t.tAC.buf, 3);
    return out;
}

} // namespace

std::vector<std::uint8_t> encode_paging(const FiveGSTmsi& ue,
                                        const std::vector<Tai>& tais,
                                        const std::vector<std::uint8_t>& radio_capability) {
    if (tais.empty()) {
        return {};
    }
    Paging_t msg{};

    UEPagingIdentity_t identity{};
    identity.present = UEPagingIdentity_PR_fiveG_S_TMSI;
    identity.choice.fiveG_S_TMSI =
        static_cast<FiveG_S_TMSI_t*>(std::calloc(1, sizeof(FiveG_S_TMSI_t)));
    set_bits(identity.choice.fiveG_S_TMSI->aMFSetID, ue.amf_set_id & 0x3FFu, 10);
    set_bits(identity.choice.fiveG_S_TMSI->aMFPointer, ue.amf_pointer & 0x3Fu, 6);
    const std::uint8_t tmsi[4] = {static_cast<std::uint8_t>(ue.five_g_tmsi >> 24),
                                  static_cast<std::uint8_t>(ue.five_g_tmsi >> 16),
                                  static_cast<std::uint8_t>(ue.five_g_tmsi >> 8),
                                  static_cast<std::uint8_t>(ue.five_g_tmsi)};
    set_octets(identity.choice.fiveG_S_TMSI->fiveG_TMSI, tmsi, 4);
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(
            kIdUePagingIdentity, Criticality_ignore, &asn_DEF_UEPagingIdentity, &identity));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UEPagingIdentity, &identity);

    TAIListForPaging_t list{};
    for (const auto& tai : tais) {
        auto* item =
            static_cast<TAIListForPagingItem_t*>(std::calloc(1, sizeof(TAIListForPagingItem_t)));
        set_octets(::ngap::ensure(item->tAI).pLMNIdentity, tai.plmn.data(), 3);
        set_octets(item->tAI->tAC, tai.tac.data(), 3);
        ASN_SEQUENCE_ADD(&list.list, item);
    }
    ::ngap::add_ie(
        msg.protocolIEs,
        ::ngap::make_ie(kIdTaiListForPaging, Criticality_ignore, &asn_DEF_TAIListForPaging, &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_TAIListForPaging, &list);

    if (auto* capability =
            radio_capability.empty()
                ? nullptr
                : ::ngap::decode_value(&asn_DEF_UERadioCapabilityForPaging, radio_capability)) {
        ::ngap::add_ie(msg.protocolIEs,
                       ::ngap::make_ie(kIdUeRadioCapabilityForPaging,
                                       Criticality_ignore,
                                       &asn_DEF_UERadioCapabilityForPaging,
                                       capability));
        ASN_STRUCT_FREE(asn_DEF_UERadioCapabilityForPaging, capability);
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcedurePaging;
    pdu.choice.initiatingMessage->criticality = Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = InitiatingMessage__value_PR_Paging;
    pdu.choice.initiatingMessage->value.choice.Paging = msg;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::optional<PagingMessage> decode_paging(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<PagingMessage> out;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage &&
        pdu->choice.initiatingMessage->procedureCode == kProcedurePaging &&
        pdu->choice.initiatingMessage->value.present == InitiatingMessage__value_PR_Paging) {
        const auto& ies = pdu->choice.initiatingMessage->value.choice.Paging.protocolIEs;
        PagingMessage msg;
        bool have_identity = false;
        if (const auto* ie = ::ngap::find_ie(ies, kIdUePagingIdentity); ie != nullptr) {
            auto* v = static_cast<UEPagingIdentity_t*>(
                ::ngap::decode_ie_value(&asn_DEF_UEPagingIdentity, *ie));
            if (v != nullptr) {
                if (v->present == UEPagingIdentity_PR_fiveG_S_TMSI &&
                    v->choice.fiveG_S_TMSI != nullptr) {
                    const auto& s = *v->choice.fiveG_S_TMSI;
                    const auto set_id = get_bits(s.aMFSetID, 10);
                    const auto pointer = get_bits(s.aMFPointer, 6);
                    if (set_id && pointer && s.fiveG_TMSI.buf != nullptr &&
                        s.fiveG_TMSI.size == 4) {
                        msg.ue.amf_set_id = static_cast<std::uint16_t>(*set_id);
                        msg.ue.amf_pointer = static_cast<std::uint8_t>(*pointer);
                        msg.ue.five_g_tmsi = (std::uint32_t{s.fiveG_TMSI.buf[0]} << 24) |
                                             (std::uint32_t{s.fiveG_TMSI.buf[1]} << 16) |
                                             (std::uint32_t{s.fiveG_TMSI.buf[2]} << 8) |
                                             std::uint32_t{s.fiveG_TMSI.buf[3]};
                        have_identity = true;
                    }
                }
                ASN_STRUCT_FREE(asn_DEF_UEPagingIdentity, v);
            }
        }
        if (const auto* ie = ::ngap::find_ie(ies, kIdTaiListForPaging); ie != nullptr) {
            auto* v = static_cast<TAIListForPaging_t*>(
                ::ngap::decode_ie_value(&asn_DEF_TAIListForPaging, *ie));
            if (v != nullptr) {
                for (int i = 0; i < v->list.count; ++i) {
                    if (auto tai = tai_from(v->list.array[i]->tAI)) {
                        msg.tais.push_back(*tai);
                    }
                }
                ASN_STRUCT_FREE(asn_DEF_TAIListForPaging, v);
            }
        }
        if (have_identity && !msg.tais.empty()) {
            out = std::move(msg);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

std::optional<Tai> nr_tai_from_ies(const ConcreteProtocolIE_Container* container) {
    const auto* ie = ::ngap::find_ie(container, kIdUserLocationInformation);
    if (ie == nullptr) {
        return std::nullopt;
    }
    auto* uli = static_cast<UserLocationInformation_t*>(
        ::ngap::decode_ie_value(&asn_DEF_UserLocationInformation, *ie));
    if (uli == nullptr) {
        return std::nullopt;
    }
    std::optional<Tai> out;
    if (uli->present == UserLocationInformation_PR_userLocationInformationNR &&
        uli->choice.userLocationInformationNR != nullptr) {
        out = tai_from(uli->choice.userLocationInformationNR->tAI);
    }
    ASN_STRUCT_FREE(asn_DEF_UserLocationInformation, uli);
    return out;
}

void PagingStore::note_registered(const std::string& supi, PagingTarget target) {
    std::lock_guard<std::mutex> lock(mutex_);
    targets_[supi] = std::move(target);
}

void PagingStore::note_location(const std::string& supi, const Tai& tai) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = targets_.find(supi); it != targets_.end()) {
        it->second.last_tai = tai;
    }
}

void PagingStore::note_deregistered(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    targets_.erase(supi);
}

std::optional<PagingTarget> PagingStore::target(const std::string& supi) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = targets_.find(supi); it != targets_.end()) {
        return it->second;
    }
    return std::nullopt;
}

PagingStore::Start PagingStore::start(const std::string& supi, PendingTransfer pending) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pending_.contains(supi)) {
        return Start::PagingOngoing;
    }
    if (pending_.size() >= capacity_) {
        return Start::Full;
    }
    pending_.emplace(supi, std::move(pending));
    return Start::Started;
}

std::optional<PendingTransfer> PagingStore::take(const std::string& supi) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pending_.find(supi);
    if (it == pending_.end()) {
        return std::nullopt;
    }
    auto out = std::move(it->second);
    pending_.erase(it);
    return out;
}

std::vector<std::pair<std::string, PendingTransfer>>
PagingStore::take_expired(std::chrono::steady_clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<std::string, PendingTransfer>> out;
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.deadline <= now) {
            out.emplace_back(it->first, std::move(it->second));
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

bool PagingStore::paging(const std::string& supi) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.contains(supi);
}

std::string PagingStore::next_message_id() {
    std::lock_guard<std::mutex> lock(mutex_);
    return "n1n2msg-" + std::to_string(next_id_++);
}

} // namespace amf::paging
