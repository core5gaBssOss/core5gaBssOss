#include "li_location.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>

#include <EUTRA-CGI.h>
#include <NR-CGI.h>
#include <ProtocolIE-Field.h>
#include <TAI.h>
#include <UserLocationInformation.h>
#include <UserLocationInformationEUTRA.h>
#include <UserLocationInformationN3IWF.h>
#include <UserLocationInformationNR.h>
#include <UserLocationInformationTNGF.h>
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <ngap_core/ngap_codec.hpp>
#include <string>
#include <vector>

namespace amf {
namespace {

// PLMNIdentity is the TS 23.003 TBCD-coded triple, the exact inverse of ngap_task.cpp's
// encode_plmn_identity: octet 0 = (MCC2<<4)|MCC1, octet 1 = (MNC3<<4)|MCC3, octet 2 =
// (MNC2<<4)|MNC1, with MNC3 == 0xF marking a two-digit MNC.
li_core::xiri::Plmnid decode_plmn(const OCTET_STRING_t& o) {
    li_core::xiri::Plmnid p;
    if (o.buf == nullptr || o.size < 3) {
        return p;
    }
    const auto b0 = o.buf[0];
    const auto b1 = o.buf[1];
    const auto b2 = o.buf[2];
    const int mcc1 = b0 & 0x0F;
    const int mcc2 = (b0 >> 4) & 0x0F;
    const int mcc3 = b1 & 0x0F;
    const int mnc3 = (b1 >> 4) & 0x0F;
    const int mnc1 = b2 & 0x0F;
    const int mnc2 = (b2 >> 4) & 0x0F;
    const auto digit = [](int d) { return static_cast<char>('0' + d); };
    p.mcc = std::string{digit(mcc1), digit(mcc2), digit(mcc3)};
    p.mnc = (mnc3 == 0x0F) ? std::string{digit(mnc1), digit(mnc2)}
                           : std::string{digit(mnc1), digit(mnc2), digit(mnc3)};
    return p;
}

// A BIT STRING cell identity (NR 36-bit / E-UTRA 28-bit) is stored left-aligned, MSB first, with
// the last octet's low bits_unused bits as padding -- the inverse of xiri.cpp's set_bit_string.
// Accumulate every octet, then drop the trailing padding.
std::uint64_t decode_cell_id(const BIT_STRING_t& bs) {
    if (bs.buf == nullptr || bs.size == 0) {
        return 0;
    }
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < bs.size; ++i) {
        v = (v << 8) | bs.buf[i];
    }
    const int unused = (bs.bits_unused >= 0 && bs.bits_unused <= 7) ? bs.bits_unused : 0;
    return v >> static_cast<unsigned>(unused);
}

std::vector<std::uint8_t> to_octets(const OCTET_STRING_t& o) {
    if (o.buf == nullptr || o.size == 0) {
        return {};
    }
    return std::vector<std::uint8_t>(o.buf, o.buf + o.size);
}

} // namespace

std::optional<li_core::xiri::UserLocation> parse_user_location(const UserLocationInformation& uli) {
    using namespace li_core::xiri;
    switch (uli.present) {
        case UserLocationInformation_PR_userLocationInformationNR: {
            const auto* nr = uli.choice.userLocationInformationNR;
            if (nr == nullptr || nr->tAI == nullptr || nr->nR_CGI == nullptr) {
                return std::nullopt;
            }
            NrLocation loc;
            loc.tai.plmn = decode_plmn(nr->tAI->pLMNIdentity);
            loc.tai.tac = to_octets(nr->tAI->tAC);
            loc.ncgi.plmn = decode_plmn(nr->nR_CGI->pLMNIdentity);
            loc.ncgi.nr_cell_id = decode_cell_id(nr->nR_CGI->nRCellIdentity);
            UserLocation ul;
            ul.nr = loc;
            return ul;
        }
        case UserLocationInformation_PR_userLocationInformationEUTRA: {
            const auto* eutra = uli.choice.userLocationInformationEUTRA;
            if (eutra == nullptr || eutra->tAI == nullptr || eutra->eUTRA_CGI == nullptr) {
                return std::nullopt;
            }
            EutraLocation loc;
            loc.tai.plmn = decode_plmn(eutra->tAI->pLMNIdentity);
            loc.tai.tac = to_octets(eutra->tAI->tAC);
            loc.ecgi.plmn = decode_plmn(eutra->eUTRA_CGI->pLMNIdentity);
            loc.ecgi.eutra_cell_id =
                static_cast<std::uint32_t>(decode_cell_id(eutra->eUTRA_CGI->eUTRACellIdentity));
            UserLocation ul;
            ul.eutra = loc;
            return ul;
        }
        default:
            // userLocationInformationN3IWF (n3ga_location_from_ies has it for the SBI) and the
            // choice extensions are not modelled for LI -- report no location rather than a
            // fabricated one.
            return std::nullopt;
    }
}

std::optional<li_core::xiri::UserLocation>
user_location_from_ies(const ConcreteProtocolIE_Container* container) {
    const auto* ie = ::ngap::find_ie(container, 121 /* id-UserLocationInformation */);
    if (ie == nullptr) {
        return std::nullopt;
    }
    auto* uli = static_cast<UserLocationInformation_t*>(
        ::ngap::decode_ie_value(&asn_DEF_UserLocationInformation, *ie));
    if (uli == nullptr) {
        return std::nullopt;
    }
    auto out = parse_user_location(*uli);
    ASN_STRUCT_FREE(asn_DEF_UserLocationInformation, uli);
    return out;
}

std::optional<sbi_gen::UserLocation>
n3ga_location_from_ies(const ConcreteProtocolIE_Container* container, const std::string& n3iwf_id) {
    const auto* ie = ::ngap::find_ie(container, 121 /* id-UserLocationInformation */);
    if (ie == nullptr) {
        return std::nullopt;
    }
    auto* uli = static_cast<UserLocationInformation_t*>(
        ::ngap::decode_ie_value(&asn_DEF_UserLocationInformation, *ie));
    if (uli == nullptr) {
        return std::nullopt;
    }
    std::optional<sbi_gen::UserLocation> out;
    sbi_gen::N3gaLocation n3ga;
    const auto at = [&](const TransportLayerAddress_t& ip, const PortNumber_t* port) {
        // TS 38.414 5.1: 32 bits an IPv4 address, 128 an IPv6 one, 160 the IPv4 one then the other.
        const auto address = [&](int family, std::size_t offset) {
            std::array<char, INET6_ADDRSTRLEN> text{};
            inet_ntop(family, ip.buf + offset, text.data(), text.size());
            return std::string(text.data());
        };
        if (ip.size == 4 || ip.size == 20) {
            n3ga.ueIpv4Addr = address(AF_INET, 0);
        }
        if (ip.size == 16 || ip.size == 20) {
            n3ga.ueIpv6Addr = address(AF_INET6, ip.size - 16);
        }
        if (port != nullptr && port->size == 2) {
            n3ga.portNumber = (port->buf[0] << 8) | port->buf[1];
        }
    };
    if (uli->present == UserLocationInformation_PR_userLocationInformationN3IWF &&
        uli->choice.userLocationInformationN3IWF != nullptr) {
        n3ga.n3IwfId = n3iwf_id;
        at(uli->choice.userLocationInformationN3IWF->iPAddress,
           &uli->choice.userLocationInformationN3IWF->portNumber);
        out.emplace();
        out->n3gaLocation = std::move(n3ga);
    } else if (uli->present == UserLocationInformation_PR_choice_Extensions &&
               uli->choice.choice_Extensions != nullptr &&
               uli->choice.choice_Extensions->value.present ==
                   UserLocationInformation_ExtIEs__value_PR_UserLocationInformationTNGF) {
        const auto& tngf = uli->choice.choice_Extensions->value.choice.UserLocationInformationTNGF;
        at(tngf.iPAddress, tngf.portNumber);
        if (const auto& id = tngf.tNAP_ID; id.size == 6) {
            sbi_gen::TnapId tnap;
            tnap.bssId = fmt::format("{:02x}-{:02x}-{:02x}-{:02x}-{:02x}-{:02x}",
                                     id.buf[0],
                                     id.buf[1],
                                     id.buf[2],
                                     id.buf[3],
                                     id.buf[4],
                                     id.buf[5]);
            n3ga.tnapId = std::move(tnap);
        }
        out.emplace();
        out->n3gaLocation = std::move(n3ga);
    }
    ASN_STRUCT_FREE(asn_DEF_UserLocationInformation, uli);
    return out;
}

std::shared_ptr<ConcreteProtocolIE_Container> location_ies(const nlohmann::json& user_location) {
    std::array<std::uint8_t, 3> tai_plmn{};
    std::array<std::uint8_t, 3> cell_plmn{};
    std::array<std::uint8_t, 3> tac{};
    std::array<std::uint8_t, 5> cell{};
    const auto plmn = [](const nlohmann::json& id, std::array<std::uint8_t, 3>& out) {
        const auto mcc = id.at("mcc").get<std::string>();
        const auto mnc = id.at("mnc").get<std::string>();
        const bool digits =
            std::ranges::all_of(mcc + mnc, [](char c) { return c >= '0' && c <= '9'; });
        if (!digits || mcc.size() != 3 || (mnc.size() != 2 && mnc.size() != 3)) {
            return false;
        }
        const auto packed = [](char low, char high) {
            return static_cast<std::uint8_t>(((high - '0') << 4) | (low - '0'));
        };
        out = {packed(mcc[0], mcc[1]),
               static_cast<std::uint8_t>((mnc.size() == 3 ? (mnc[2] - '0') << 4 : 0xF0) |
                                         (mcc[2] - '0')),
               packed(mnc[0], mnc[1])};
        return true;
    };
    const auto hex = [](const std::string& text, std::size_t digits) {
        std::optional<std::uint64_t> value(0);
        const auto* end = text.data() + text.size();
        const auto read = std::from_chars(text.data(), end, *value, 16);
        if (text.size() != digits || read.ec != std::errc{} || read.ptr != end) {
            value.reset();
        }
        return value;
    };
    try {
        const auto& nr = user_location.at("nrLocation");
        const auto area = hex(nr.at("tai").at("tac").get<std::string>(), 6);
        const auto id = hex(nr.at("ncgi").at("nrCellId").get<std::string>(), 9);
        if (!area.has_value() || !id.has_value() || !plmn(nr.at("tai").at("plmnId"), tai_plmn) ||
            !plmn(nr.at("ncgi").at("plmnId"), cell_plmn)) {
            return nullptr;
        }
        for (std::size_t i = 0; i < 3; ++i) {
            tac[i] = static_cast<std::uint8_t>(*area >> (16 - 8 * i));
        }
        for (std::size_t i = 0; i < 5; ++i) { // 36 bits, the first one first
            cell[i] = static_cast<std::uint8_t>((*id << 4) >> (32 - 8 * i));
        }
    } catch (const nlohmann::json::exception&) {
        return nullptr;
    }

    const auto fill = [](auto& out, const auto& octets) {
        out.buf = static_cast<std::uint8_t*>(std::malloc(octets.size()));
        std::ranges::copy(octets, out.buf);
        out.size = octets.size();
    };
    UserLocationInformation_t uli{};
    uli.present = UserLocationInformation_PR_userLocationInformationNR;
    auto& nr = ::ngap::ensure(uli.choice.userLocationInformationNR);
    auto& cgi = ::ngap::ensure(nr.nR_CGI);
    fill(cgi.pLMNIdentity, cell_plmn);
    fill(cgi.nRCellIdentity, cell);
    cgi.nRCellIdentity.bits_unused = 4;
    auto& tai = ::ngap::ensure(nr.tAI);
    fill(tai.pLMNIdentity, tai_plmn);
    fill(tai.tAC, tac);
    std::shared_ptr<ConcreteProtocolIE_Container> out(
        static_cast<ConcreteProtocolIE_Container*>(
            std::calloc(1, sizeof(ConcreteProtocolIE_Container))),
        [](ConcreteProtocolIE_Container* p) {
            ASN_STRUCT_FREE(asn_DEF_ConcreteProtocolIE_Container, p);
        });
    ::ngap::add_ie(*out,
                   ::ngap::make_ie(121 /* id-UserLocationInformation */,
                                   Criticality_reject,
                                   &asn_DEF_UserLocationInformation,
                                   &uli));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UserLocationInformation, &uli);
    return out;
}

} // namespace amf
