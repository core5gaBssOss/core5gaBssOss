#pragma once

// P-CSCF address delivery (TS 23.501 V19.8.0 5.16.3.4) in the Extended protocol configuration
// options IE, EPCO (ADR-0818): IEI 0x7B, TLV-E, TS 24.501 V19.8.0 9.11.4.6, whose contents are
// coded per TS 24.008 V19.5.0 10.5.6.3A / 10.5.6.3.
//
// The UE asks with container 000CH "P-CSCF IPv4 Address Request" in the PDU SESSION ESTABLISHMENT
// REQUEST; the SMF answers with one 000CH "P-CSCF IPv4 Address" container per address in the
// Accept. The addresses are "locally configured in the SMF" (5.16.3.4), for the IMS DNN only.
//
// DISCLOSED: IPv6 P-CSCF addresses (0001H), IPv6 DNS servers (0003H) and P-CSCF discovery through
// the NRF are not built; every other container in the request is skipped.

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace smf::epco {

// True when the PDU SESSION ESTABLISHMENT REQUEST (TS 24.501 8.3.1.1) carries an EPCO IE with the
// P-CSCF IPv4 Address Request. A malformed optional part gives false, never a rejected request.
bool requests_pcscf_ipv4(const std::vector<std::uint8_t>& establishment_request);

// Appends the EPCO IE with one P-CSCF IPv4 Address container per address. Nothing is appended for
// an empty list. The caller appends it after the Authorized QoS flow descriptions IE (0x79), the
// order of TS 24.501 table 8.3.2.1.1.
void append_pcscf_ipv4(std::vector<std::uint8_t>& accept,
                       const std::vector<std::array<std::uint8_t, 4>>& addresses);

// ADR-0913: the same for DNS servers, 000DH "DNS Server IPv4 Address (Request)".
bool requests_dns_ipv4(const std::vector<std::uint8_t>& establishment_request);

using Ipv4List = std::vector<std::array<std::uint8_t, 4>>;
// One EPCO IE with both, as an Accept has one at most.
void append_servers(std::vector<std::uint8_t>& accept, const Ipv4List& pcscf, const Ipv4List& dns);

// config/smf.json "pcscf": {"dnn": "ims", "ipv4_addresses": ["a.b.c.d", ...]}.
struct PcscfConfig {
    std::string dnn;
    std::vector<std::array<std::uint8_t, 4>> ipv4_addresses;
};

// Throws std::invalid_argument on a malformed entry (a configuration error, reported at startup):
// an address that is not IPv4, more than three (TS 24.008 10.5.6.3: the MS may ignore the rest),
// or addresses without a DNN. An absent "pcscf" gives an empty configuration.
PcscfConfig parse_config(const nlohmann::json& smf_config);

} // namespace smf::epco
