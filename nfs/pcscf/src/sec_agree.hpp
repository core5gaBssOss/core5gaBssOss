#pragma once

// The security mechanism agreement between a UE and the P-CSCF: RFC 3329 as TS 33.203 V19.1.0
// Annex H uses it for "ipsec-3gpp".

#include <cstdint>
#include <map>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

namespace pcscf {

// One sec-mechanism of a Security-Client, Security-Server or Security-Verify header field, in lower
// case. Two are equal when all their parameters are, in any order.
struct Mechanism {
    std::string name;
    std::map<std::string, std::string> parameters;
    bool operator==(const Mechanism&) const = default;
};
using Mechanisms = std::vector<Mechanism>;

// Drops the media plane mechanisms ("mediasec", TS 24.229 7.2A.7), which are not used here.
Mechanisms parse_mechanisms(const resip::ParserContainer<resip::Token>& header);
resip::Token to_token(const Mechanism& mechanism);

struct Algorithms {
    std::string integrity;  // "alg"
    std::string encryption; // "ealg"; "null" for none
    bool operator==(const Algorithms&) const = default;
};
// The combinations Annex H allows.
bool supported(const Algorithms& algorithms);

struct SaEnd { // what one side announces: its protected ports, and the SPIs of its inbound SAs
    std::uint32_t spi_client = 0;
    std::uint32_t spi_server = 0;
    std::uint16_t port_client = 0;
    std::uint16_t port_server = 0;
    bool operator==(const SaEnd&) const = default;
};

struct Agreement {
    Algorithms algorithms;
    SaEnd ue;
};

// TS 33.203 7.2: the first combination of `own`, in order of priority, that the UE offers with ESP
// in transport mode and usable ports and SPIs. nullopt if there is none.
std::optional<Agreement> agree(const std::vector<Algorithms>& own, const Mechanisms& offered);

// The static list of the P-CSCF with the ports and SPIs of this set, highest preference first.
Mechanisms server_list(const std::vector<Algorithms>& own, const SaEnd& pcscf);

} // namespace pcscf
