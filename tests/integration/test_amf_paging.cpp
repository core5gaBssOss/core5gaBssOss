// ADR-0656: the AMF's NGAP Paging codec (TS 38.413 V19.4.0 8.5.1 / 9.2.4.1, procedure code 24),
// the User Location Information TAI it pages in, and the store that holds the N1/N2 information
// while the UE is paged (TS 23.502 V19.9.0 4.2.3.3, TS 29.518 5.2.2.3.1.2 Case A c)). No NF runs.

#include <FiveG-S-TMSI.h>
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <NR-CGI.h>
#include <Paging.h>
#include <TAI.h>
#include <UEPagingIdentity.h>
#include <UERadioCapabilityForPaging.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationNR.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ngap_core/ngap_codec.hpp"
#include "paging.hpp"

#include <gtest/gtest.h>

using amf::paging::FiveGSTmsi;
using amf::paging::PagingStore;
using amf::paging::PagingTarget;
using amf::paging::PendingTransfer;
using amf::paging::Tai;

namespace {

// PLMN 999/70 (the lab PLMN) in TS 24.008 BCD order, TAC 000001.
const Tai kTai{{0x99, 0xF9, 0x07}, {0x00, 0x00, 0x01}};
const Tai kOtherTai{{0x99, 0xF9, 0x07}, {0x00, 0x00, 0x02}};

void set_octets(OCTET_STRING_t& out, const std::uint8_t* data, std::size_t len) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(len));
    std::memcpy(out.buf, data, len);
    out.size = len;
}

PendingTransfer pending_until(std::chrono::steady_clock::time_point deadline) {
    PendingTransfer p;
    p.location = "https://amf/namf-comm/v1/ue-contexts/imsi-1/n1-n2-messages/n1n2msg-1";
    p.pdu_session_id = 5;
    p.n1 = {0x2E, 0x05, 0x01, 0xC2};
    p.deadline = deadline;
    return p;
}

} // namespace

TEST(AmfPaging, PagingCarriesTheFiveGSTmsiAndTheTaiListAsProcedureCode24) {
    // AMF Set ID and AMF Pointer use every bit of their 10- and 6-bit BIT STRINGs, so a wrong
    // alignment or a dropped bit shows.
    const FiveGSTmsi ue{0x3FF, 0x2A, 0xC0FFEE01};
    const auto bytes = amf::paging::encode_paging(ue, {kTai, kOtherTai});
    ASSERT_FALSE(bytes.empty());

    NGAP_PDU_t* pdu = ::ngap::decode_pdu(bytes);
    ASSERT_NE(pdu, nullptr);
    ASSERT_EQ(pdu->present, NGAP_PDU_PR_initiatingMessage);
    EXPECT_EQ(pdu->choice.initiatingMessage->procedureCode, 24);
    EXPECT_EQ(pdu->choice.initiatingMessage->criticality, Criticality_ignore);
    EXPECT_EQ(pdu->choice.initiatingMessage->value.present, InitiatingMessage__value_PR_Paging);
    // The decoded BIT STRINGs, independent of decode_paging: AMFSetID SIZE(10) and AMFPointer
    // SIZE(6) are left-aligned with 6 and 2 unused trailing bits; 5G-TMSI is 4 octets, big-endian.
    const auto* ie = ::ngap::find_ie(pdu->choice.initiatingMessage->value.choice.Paging.protocolIEs,
                                     115 /* UEPagingIdentity */);
    ASSERT_NE(ie, nullptr);
    auto* identity =
        static_cast<UEPagingIdentity_t*>(::ngap::decode_ie_value(&asn_DEF_UEPagingIdentity, *ie));
    ASSERT_NE(identity, nullptr);
    ASSERT_EQ(identity->present, UEPagingIdentity_PR_fiveG_S_TMSI);
    const auto& s_tmsi = *identity->choice.fiveG_S_TMSI;
    EXPECT_EQ(
        std::vector<std::uint8_t>(s_tmsi.aMFSetID.buf, s_tmsi.aMFSetID.buf + s_tmsi.aMFSetID.size),
        (std::vector<std::uint8_t>{0xFF, 0xC0}));
    EXPECT_EQ(s_tmsi.aMFSetID.bits_unused, 6);
    EXPECT_EQ(std::vector<std::uint8_t>(s_tmsi.aMFPointer.buf,
                                        s_tmsi.aMFPointer.buf + s_tmsi.aMFPointer.size),
              (std::vector<std::uint8_t>{0xA8}));
    EXPECT_EQ(s_tmsi.aMFPointer.bits_unused, 2);
    EXPECT_EQ(std::vector<std::uint8_t>(s_tmsi.fiveG_TMSI.buf,
                                        s_tmsi.fiveG_TMSI.buf + s_tmsi.fiveG_TMSI.size),
              (std::vector<std::uint8_t>{0xC0, 0xFF, 0xEE, 0x01}));
    ASN_STRUCT_FREE(asn_DEF_UEPagingIdentity, identity);
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);

    const auto decoded = amf::paging::decode_paging(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->ue, ue);
    ASSERT_EQ(decoded->tais.size(), 2u);
    EXPECT_EQ(decoded->tais[0], kTai);
    EXPECT_EQ(decoded->tais[1], kOtherTai);
}

TEST(AmfPaging, LowValuesSurviveTheBitStringAlignment) {
    const FiveGSTmsi ue{0x001, 0x01, 0x00000001};
    const auto decoded = amf::paging::decode_paging(amf::paging::encode_paging(ue, {kTai}));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->ue, ue);
}

// ADR-0909: PagingIEs id-UERadioCapabilityForPaging 118, as the gNB has sent it.
TEST(AmfPaging, TheRadioCapabilityForPagingGoesWithIt) {
    UERadioCapabilityForPaging_t capability{};
    capability.uERadioCapabilityForPagingOfNR = static_cast<UERadioCapabilityForPagingOfNR_t*>(
        std::calloc(1, sizeof(UERadioCapabilityForPagingOfNR_t)));
    const std::uint8_t nr[] = {1, 2, 3};
    set_octets(*capability.uERadioCapabilityForPagingOfNR, nr, sizeof(nr));
    const auto encoded = ngap::encode_value(&asn_DEF_UERadioCapabilityForPaging, &capability);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UERadioCapabilityForPaging, &capability);

    auto* pdu = ngap::decode_pdu(amf::paging::encode_paging(FiveGSTmsi{1, 1, 1}, {kTai}, encoded));
    ASSERT_NE(pdu, nullptr);
    const auto* ie =
        ngap::find_ie(pdu->choice.initiatingMessage->value.choice.Paging.protocolIEs, 118);
    ASSERT_NE(ie, nullptr);
    EXPECT_EQ(std::vector<std::uint8_t>(ie->value.buf, ie->value.buf + ie->value.size), encoded);
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    // One that cannot be read is left out.
    EXPECT_TRUE(
        amf::paging::decode_paging(amf::paging::encode_paging(FiveGSTmsi{1, 1, 1}, {kTai}, {0xFF}))
            .has_value());
}

TEST(AmfPaging, NoTaiMeansNoPagingMessage) {
    // TAI List for Paging is mandatory with SIZE(1..maxnoofTAIforPaging).
    EXPECT_TRUE(amf::paging::encode_paging(FiveGSTmsi{1, 1, 1}, {}).empty());
    EXPECT_FALSE(amf::paging::decode_paging({0x00, 0x01}).has_value());
}

TEST(AmfPaging, TaiIsTakenFromTheNrUserLocationInformation) {
    UserLocationInformation_t uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationNR;
    uli.choice.userLocationInformationNR = static_cast<UserLocationInformationNR_t*>(
        std::calloc(1, sizeof(UserLocationInformationNR_t)));
    auto& nr = *uli.choice.userLocationInformationNR;
    // ADR-0659: the fork generates tAI and nR_CGI as pointer members.
    auto& tai_ie = ::ngap::ensure(nr.tAI);
    auto& cgi = ::ngap::ensure(nr.nR_CGI);
    set_octets(tai_ie.pLMNIdentity, kOtherTai.plmn.data(), 3);
    set_octets(tai_ie.tAC, kOtherTai.tac.data(), 3);
    set_octets(cgi.pLMNIdentity, kOtherTai.plmn.data(), 3);
    cgi.nRCellIdentity.buf = static_cast<std::uint8_t*>(std::calloc(5, 1));
    cgi.nRCellIdentity.size = 5;
    cgi.nRCellIdentity.bits_unused = 4;
    cgi.nRCellIdentity.buf[4] = 0x10;

    ConcreteProtocolIE_Container_t ies{};
    ::ngap::add_ie(ies,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_ignore,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);

    const auto tai = amf::paging::nr_tai_from_ies(&ies);
    ASSERT_TRUE(tai.has_value());
    EXPECT_EQ(*tai, kOtherTai);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_ConcreteProtocolIE_Container, &ies);

    ConcreteProtocolIE_Container_t empty{};
    EXPECT_FALSE(amf::paging::nr_tai_from_ies(&empty).has_value());
    EXPECT_FALSE(amf::paging::nr_tai_from_ies(nullptr).has_value());
}

TEST(AmfPaging, StoreKeepsOneTransferPerUeUntilServiceRequestOrT3513) {
    PagingStore store(2);
    const auto now = std::chrono::steady_clock::now();
    store.note_registered("imsi-1", PagingTarget{FiveGSTmsi{1, 2, 3}, kTai});
    ASSERT_TRUE(store.target("imsi-1").has_value());
    EXPECT_EQ(store.target("imsi-1")->last_tai, kTai);
    store.note_location("imsi-1", kOtherTai);
    EXPECT_EQ(store.target("imsi-1")->last_tai, kOtherTai);
    // A UE that never registered here gets no target from a location report.
    store.note_location("imsi-9", kTai);
    EXPECT_FALSE(store.target("imsi-9").has_value());

    EXPECT_EQ(store.start("imsi-1", pending_until(now + std::chrono::seconds(5))),
              PagingStore::Start::Started);
    EXPECT_TRUE(store.paging("imsi-1"));
    // TS 23.502 4.2.3.3 step 3b: same priority while paging -> rejected.
    EXPECT_EQ(store.start("imsi-1", pending_until(now)), PagingStore::Start::PagingOngoing);
    EXPECT_EQ(store.start("imsi-2", pending_until(now)), PagingStore::Start::Started);
    // Bounded (REVIEW-5ae0ef1 SUS-02).
    EXPECT_EQ(store.start("imsi-3", pending_until(now)), PagingStore::Start::Full);

    // T3513: only the expired one comes back.
    const auto expired = store.take_expired(now + std::chrono::seconds(1));
    ASSERT_EQ(expired.size(), 1u);
    EXPECT_EQ(expired[0].first, "imsi-2");
    EXPECT_FALSE(store.paging("imsi-2"));

    // Service Request: the stored information is handed over once.
    const auto taken = store.take("imsi-1");
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->pdu_session_id, 5);
    EXPECT_EQ(taken->n1, (std::vector<std::uint8_t>{0x2E, 0x05, 0x01, 0xC2}));
    EXPECT_FALSE(store.take("imsi-1").has_value());
    EXPECT_TRUE(store.take_expired(now + std::chrono::hours(1)).empty());
}

TEST(AmfPaging, DeregistrationEndsPagingButTheConsumerStillHearsOfTheFailure) {
    PagingStore store(4);
    const auto now = std::chrono::steady_clock::now();
    store.note_registered("imsi-1", PagingTarget{FiveGSTmsi{1, 2, 3}, kTai});
    ASSERT_EQ(store.start("imsi-1", pending_until(now + std::chrono::seconds(5))),
              PagingStore::Start::Started);
    store.note_deregistered("imsi-1");
    EXPECT_FALSE(store.target("imsi-1").has_value());
    // The transfer stays until T3513, so the failure notification is still sent.
    EXPECT_EQ(store.take_expired(now + std::chrono::seconds(6)).size(), 1u);
    EXPECT_NE(store.next_message_id(), store.next_message_id());
}
