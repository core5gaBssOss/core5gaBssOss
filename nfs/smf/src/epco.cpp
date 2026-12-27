#include "epco.hpp"

#include <cstddef>
#include <stdexcept>
#include <utility>

#include "ue_ip_pool.hpp"

namespace smf::epco {

namespace {

constexpr std::uint8_t kIeiEpco = 0x7B;
// TS 24.008 10.5.6.3: P-CSCF IPv4 Address Request (MS to network), P-CSCF IPv4 Address (network
// to MS).
constexpr std::uint16_t kPcscfIpv4 = 0x000C;
constexpr std::uint16_t kDnsIpv4 = 0x000D; // DNS Server IPv4 Address (Request)
// EPCO contents octet 1: ext 1 | spare 0000 | configuration protocol 000 (PPP for IP PDU types).
constexpr std::uint8_t kEpcoHeader = 0x80;
// TS 24.008 10.5.6.3, MS to network direction: the containers whose length field has two octets
// (Service-level-AA container, SDNAEPC EAP message, UE policy container); every other unit's has
// one.
constexpr bool two_octet_length(std::uint16_t id) {
    return id == 0x0041 || id == 0x0051 || id == 0x0056;
}

bool contents_request(const std::uint8_t* p, std::size_t n, std::uint16_t wanted) {
    std::size_t at = 1; // past the configuration protocol octet
    while (at + 3 <= n) {
        const auto id = static_cast<std::uint16_t>((p[at] << 8) | p[at + 1]);
        if (id == wanted) {
            return true;
        }
        if (two_octet_length(id)) {
            if (at + 4 > n) {
                return false;
            }
            at += 4U + ((static_cast<std::size_t>(p[at + 2]) << 8) | p[at + 3]);
        } else {
            at += 3U + p[at + 2];
        }
    }
    return false;
}

bool requests(const std::vector<std::uint8_t>& p, std::uint16_t wanted) {
    // TS 24.501 8.3.1.1: header (4) and Integrity protection maximum data rate (2), then the
    // optional IEs in any order the UE sends them (TS 24.007 11.2.4 comprehension rules).
    constexpr std::uint8_t kEstablishmentRequest = 0xC1;
    if (p.size() < 6 || p[3] != kEstablishmentRequest) {
        return false;
    }
    std::size_t at = 6;
    while (at < p.size()) {
        const std::uint8_t iei = p[at];
        if ((iei & 0x80) != 0) {
            at += 1; // type 1 and 2: one octet (PDU session type, SSC mode, always-on)
        } else if (iei == 0x55) {
            at += 3;                       // Maximum number of supported packet filters, TV 3
        } else if ((iei & 0xF0) == 0x70) { // type 6, TLV-E (0x70, 0x72, 0x74, 0x7B)
            if (at + 3 > p.size()) {
                return false;
            }
            const std::size_t len = (static_cast<std::size_t>(p[at + 1]) << 8) | p[at + 2];
            if (len > p.size() - (at + 3)) {
                return false;
            }
            if (iei == kIeiEpco) {
                return contents_request(p.data() + at + 3, len, wanted);
            }
            at += 3 + len;
        } else { // type 4, TLV
            if (at + 2 > p.size()) {
                return false;
            }
            at += 2U + p[at + 1];
        }
    }
    return false;
}

} // namespace

bool requests_pcscf_ipv4(const std::vector<std::uint8_t>& establishment_request) {
    return requests(establishment_request, kPcscfIpv4);
}

bool requests_dns_ipv4(const std::vector<std::uint8_t>& establishment_request) {
    return requests(establishment_request, kDnsIpv4);
}

void append_pcscf_ipv4(std::vector<std::uint8_t>& accept,
                       const std::vector<std::array<std::uint8_t, 4>>& addresses) {
    append_servers(accept, addresses, {});
}

void append_servers(std::vector<std::uint8_t>& accept, const Ipv4List& pcscf, const Ipv4List& dns) {
    std::vector<std::uint8_t> contents{kEpcoHeader};
    for (const auto& [id, addresses] : {std::pair{kPcscfIpv4, &pcscf}, std::pair{kDnsIpv4, &dns}}) {
        for (const auto& a : *addresses) {
            contents.push_back(static_cast<std::uint8_t>(id >> 8));
            contents.push_back(static_cast<std::uint8_t>(id & 0xFF));
            contents.push_back(static_cast<std::uint8_t>(a.size()));
            contents.insert(contents.end(), a.begin(), a.end());
        }
    }
    if (contents.size() == 1) {
        return;
    }
    accept.push_back(kIeiEpco);
    accept.push_back(static_cast<std::uint8_t>((contents.size() >> 8) & 0xFF));
    accept.push_back(static_cast<std::uint8_t>(contents.size() & 0xFF));
    accept.insert(accept.end(), contents.begin(), contents.end());
}

PcscfConfig parse_config(const nlohmann::json& smf_config) {
    PcscfConfig out;
    if (!smf_config.contains("pcscf")) {
        return out;
    }
    const auto& j = smf_config.at("pcscf");
    out.dnn = j.value("dnn", std::string{});
    for (const auto& text : j.value("ipv4_addresses", std::vector<std::string>{})) {
        const auto address = UeIpPool::parse(text);
        if (!address.has_value()) {
            throw std::invalid_argument("pcscf.ipv4_addresses: '" + text +
                                        "' is not an IPv4 address");
        }
        out.ipv4_addresses.push_back(*address);
    }
    if (out.ipv4_addresses.size() > 3) {
        throw std::invalid_argument("pcscf.ipv4_addresses: at most 3 addresses (TS 24.008 "
                                    "10.5.6.3: the MS may ignore the others)");
    }
    if (!out.ipv4_addresses.empty() && out.dnn.empty()) {
        throw std::invalid_argument("pcscf.ipv4_addresses without pcscf.dnn");
    }
    return out;
}

} // namespace smf::epco
