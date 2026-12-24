// AMF NGAP UserLocationInformation -> li_core::xiri::UserLocation (LI increment 4, prerequisite 1).
// Builds real NGAP UserLocationInformation values (NR and E-UTRA) with hand-encoded TBCD PLMNs and
// left-aligned BIT STRING cell identities, and asserts parse_user_location decodes them to the xiri
// Location the LocationUpdate / IdentifierAssociation xIRIs carry. Links li_core + ngap_generated,
// the coexistence shape the AMF has (test_li_ngap_coexistence.cpp proves the two libraries link).

#include <Criticality.h>
#include <EUTRA-CGI.h>
#include <NR-CGI.h>
#include <ProtocolIE-Field.h>
#include <TAI.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationEUTRA.h>
#include <UserLocationInformationN3IWF.h>
#include <UserLocationInformationNR.h>
#include <UserLocationInformationTNGF.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "li_location.hpp"
#include "ngap_core/ngap_codec.hpp"

#include <gtest/gtest.h>

namespace {

// TBCD PLMN, matching ngap_task.cpp encode_plmn_identity. mcc="001", mnc="01" -> {0x00,0xF1,0x10}.
void set_plmn(OCTET_STRING_t& os, const char* mcc, const char* mnc) {
    const int mcc1 = mcc[0] - '0', mcc2 = mcc[1] - '0', mcc3 = mcc[2] - '0';
    const bool three = std::strlen(mnc) == 3;
    const int mnc1 = mnc[0] - '0', mnc2 = mnc[1] - '0', mnc3 = three ? (mnc[2] - '0') : 0xF;
    std::uint8_t b[3] = {static_cast<std::uint8_t>((mcc2 << 4) | mcc1),
                         static_cast<std::uint8_t>((mnc3 << 4) | mcc3),
                         static_cast<std::uint8_t>((mnc2 << 4) | mnc1)};
    OCTET_STRING_fromBuf(&os, reinterpret_cast<const char*>(b), 3);
}

void set_octets(OCTET_STRING_t& os, std::initializer_list<std::uint8_t> bytes) {
    std::vector<std::uint8_t> v(bytes);
    OCTET_STRING_fromBuf(&os, reinterpret_cast<const char*>(v.data()), static_cast<int>(v.size()));
}

// Left-aligned BIT STRING: value occupies the top `bits`, low (size*8 - bits) bits are padding.
void set_cell_id(BIT_STRING_t& bs, std::uint64_t value, unsigned bits) {
    const unsigned nbytes = (bits + 7) / 8;
    const unsigned unused = nbytes * 8 - bits;
    const std::uint64_t shifted = value << unused;
    bs.buf = static_cast<std::uint8_t*>(std::calloc(nbytes, 1));
    bs.size = nbytes;
    bs.bits_unused = static_cast<int>(unused);
    for (unsigned i = 0; i < nbytes; ++i) {
        bs.buf[nbytes - 1 - i] = static_cast<std::uint8_t>((shifted >> (8 * i)) & 0xFF);
    }
}

} // namespace

// ADR-0884: TS 38.413 9.3.1.16 userLocationInformationN3IWF -> TS 29.571 N3gaLocation.
TEST(AmfLocation, TheAddressAtTheN3iwfIsTheUesLocation) {
    const auto location = [](std::initializer_list<std::uint8_t> address) {
        UserLocationInformation uli{};
        uli.present = UserLocationInformation_PR_userLocationInformationN3IWF;
        auto& at = ::ngap::ensure(uli.choice.userLocationInformationN3IWF);
        set_octets(reinterpret_cast<OCTET_STRING_t&>(at.portNumber), {0x11, 0x94});
        const std::vector<std::uint8_t> octets(address);
        at.iPAddress.buf = static_cast<std::uint8_t*>(std::calloc(octets.size(), 1));
        std::memcpy(at.iPAddress.buf, octets.data(), octets.size());
        at.iPAddress.size = octets.size();
        ConcreteProtocolIE_Container* ies = nullptr;
        ::ngap::add_ie(
            ies, ::ngap::make_ie(121, Criticality_ignore, &asn_DEF_UserLocationInformation, &uli));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);
        const auto found = amf::n3ga_location_from_ies(ies, "0087");
        ASN_STRUCT_FREE(asn_DEF_ConcreteProtocolIE_Container, ies);
        return found.has_value() ? nlohmann::json(*found) : nlohmann::json();
    };
    EXPECT_EQ(location({192, 0, 2, 7}),
              (nlohmann::json{
                  {"n3gaLocation",
                   {{"n3IwfId", "0087"}, {"ueIpv4Addr", "192.0.2.7"}, {"portNumber", 4500}}}}));
    EXPECT_EQ(location({192, 0, 2, 7, 0x20, 1, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9}),
              (nlohmann::json{{"n3gaLocation",
                               {{"n3IwfId", "0087"},
                                {"ueIpv4Addr", "192.0.2.7"},
                                {"ueIpv6Addr", "2001:db8::9"},
                                {"portNumber", 4500}}}}));
}

// ADR-0886: TS 38.413 9.3.1.16 userLocationInformationTNGF, one of the CHOICE's extensions.
TEST(AmfLocation, TheAccessPointOfATrustedAccessIsPartOfTheLocation) {
    const auto location = [](std::initializer_list<std::uint8_t> tnap_id, bool port) {
        UserLocationInformation uli{};
        uli.present = UserLocationInformation_PR_choice_Extensions;
        auto& extension = ::ngap::ensure(uli.choice.choice_Extensions);
        extension.id = 244; // id-UserLocationInformationTNGF
        extension.criticality = Criticality_ignore;
        extension.value.present =
            UserLocationInformation_ExtIEs__value_PR_UserLocationInformationTNGF;
        auto& at = extension.value.choice.UserLocationInformationTNGF;
        set_octets(at.tNAP_ID, tnap_id);
        set_octets(reinterpret_cast<OCTET_STRING_t&>(at.iPAddress), {192, 0, 2, 7});
        if (port) {
            set_octets(reinterpret_cast<OCTET_STRING_t&>(::ngap::ensure(at.portNumber)),
                       {0x11, 0x94});
        }
        ConcreteProtocolIE_Container* ies = nullptr;
        ::ngap::add_ie(
            ies, ::ngap::make_ie(121, Criticality_ignore, &asn_DEF_UserLocationInformation, &uli));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);
        const auto found = amf::n3ga_location_from_ies(ies, "");
        ASN_STRUCT_FREE(asn_DEF_ConcreteProtocolIE_Container, ies);
        return found.has_value() ? nlohmann::json(*found) : nlohmann::json();
    };
    EXPECT_EQ(location({2, 0, 0, 0, 0x0a, 1}, true),
              (nlohmann::json{{"n3gaLocation",
                               {{"tnapId", {{"bssId", "02-00-00-00-0a-01"}}},
                                {"ueIpv4Addr", "192.0.2.7"},
                                {"portNumber", 4500}}}}));
    // An identity of another form is not passed on as something it may not be.
    EXPECT_EQ(location({1, 2, 3}, false),
              (nlohmann::json{{"n3gaLocation", {{"ueIpv4Addr", "192.0.2.7"}}}}));
}

TEST(LiAmfLocation, DecodesNrUserLocation) {
    UserLocationInformation uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationNR;
    auto* nr =
        static_cast<UserLocationInformationNR*>(std::calloc(1, sizeof(UserLocationInformationNR)));
    set_plmn(::ngap::ensure(nr->nR_CGI).pLMNIdentity, "001", "01");
    set_cell_id(::ngap::ensure(nr->nR_CGI).nRCellIdentity, 0x123456789ULL, 36);
    set_plmn(::ngap::ensure(nr->tAI).pLMNIdentity, "001", "01");
    set_octets(::ngap::ensure(nr->tAI).tAC, {0x00, 0x00, 0x2A});
    uli.choice.userLocationInformationNR = nr;

    const auto loc = amf::parse_user_location(uli);
    ASSERT_TRUE(loc.has_value());
    ASSERT_TRUE(loc->nr.has_value());
    EXPECT_FALSE(loc->eutra.has_value());
    EXPECT_EQ(loc->nr->ncgi.plmn.mcc, "001");
    EXPECT_EQ(loc->nr->ncgi.plmn.mnc, "01");
    EXPECT_EQ(loc->nr->ncgi.nr_cell_id, 0x123456789ULL);
    EXPECT_EQ(loc->nr->tai.plmn.mcc, "001");
    ASSERT_EQ(loc->nr->tai.tac.size(), 3u);
    EXPECT_EQ(loc->nr->tai.tac[2], 0x2A);

    ASN_STRUCT_FREE(asn_DEF_UserLocationInformationNR, nr);
}

TEST(LiAmfLocation, DecodesEutraUserLocationWith3DigitMnc) {
    UserLocationInformation uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationEUTRA;
    auto* eutra = static_cast<UserLocationInformationEUTRA*>(
        std::calloc(1, sizeof(UserLocationInformationEUTRA)));
    set_plmn(::ngap::ensure(eutra->eUTRA_CGI).pLMNIdentity, "310", "260"); // 3-digit MNC
    set_cell_id(::ngap::ensure(eutra->eUTRA_CGI).eUTRACellIdentity, 0x0ABCDEFULL, 28);
    set_plmn(::ngap::ensure(eutra->tAI).pLMNIdentity, "310", "260");
    set_octets(::ngap::ensure(eutra->tAI).tAC, {0x12, 0x34});
    uli.choice.userLocationInformationEUTRA = eutra;

    const auto loc = amf::parse_user_location(uli);
    ASSERT_TRUE(loc.has_value());
    ASSERT_TRUE(loc->eutra.has_value());
    EXPECT_FALSE(loc->nr.has_value());
    EXPECT_EQ(loc->eutra->ecgi.plmn.mcc, "310");
    EXPECT_EQ(loc->eutra->ecgi.plmn.mnc, "260");
    EXPECT_EQ(loc->eutra->ecgi.eutra_cell_id, 0x0ABCDEFULL);
    ASSERT_EQ(loc->eutra->tai.tac.size(), 2u);

    ASN_STRUCT_FREE(asn_DEF_UserLocationInformationEUTRA, eutra);
}

TEST(LiAmfLocation, UnmodelledBranchReturnsNullopt) {
    UserLocationInformation uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationN3IWF;
    uli.choice.userLocationInformationN3IWF = nullptr;
    EXPECT_FALSE(amf::parse_user_location(uli).has_value());
}

// ADR-0440: the AMF's LI hooks read the location straight out of an NGAP message's IE container
// (UplinkNASTransport / PathSwitchRequest / HandoverNotify, where id-UserLocationInformation = 121
// is mandatory). Round-trip a real PER-encoded IE through user_location_from_ies.
TEST(LiAmfLocation, DecodesUserLocationFromAnIeContainer) {
    UserLocationInformation uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationNR;
    auto* nr =
        static_cast<UserLocationInformationNR*>(std::calloc(1, sizeof(UserLocationInformationNR)));
    set_plmn(::ngap::ensure(nr->nR_CGI).pLMNIdentity, "999", "70");
    set_cell_id(::ngap::ensure(nr->nR_CGI).nRCellIdentity, 0x000000ABCULL, 36);
    set_plmn(::ngap::ensure(nr->tAI).pLMNIdentity, "999", "70");
    set_octets(::ngap::ensure(nr->tAI).tAC, {0x00, 0x00, 0x01});
    uli.choice.userLocationInformationNR = nr;

    ConcreteProtocolIE_Container_t container{};
    ::ngap::add_ie(container,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_ignore,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);

    const auto loc = amf::user_location_from_ies(&container);
    ASSERT_TRUE(loc.has_value());
    ASSERT_TRUE(loc->nr.has_value());
    EXPECT_EQ(loc->nr->ncgi.plmn.mcc, "999");
    EXPECT_EQ(loc->nr->ncgi.plmn.mnc, "70");
    EXPECT_EQ(loc->nr->ncgi.nr_cell_id, 0x000000ABCULL);
    ASSERT_EQ(loc->nr->tai.tac.size(), 3u);
    EXPECT_EQ(loc->nr->tai.tac[2], 0x01);

    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_ConcreteProtocolIE_Container, &container);
}

TEST(LiAmfLocation, IeContainerWithoutUserLocationReturnsNullopt) {
    ConcreteProtocolIE_Container_t container{};
    EXPECT_FALSE(amf::user_location_from_ies(&container).has_value());
    EXPECT_FALSE(amf::user_location_from_ies(nullptr).has_value());
}
