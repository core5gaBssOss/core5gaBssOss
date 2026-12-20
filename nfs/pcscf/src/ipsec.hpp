#pragma once

// The ESP security associations between a UE and the P-CSCF (TS 33.203 V19.1.0 7.1 and Annex I)
// and the kernel that carries them out.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "aka_crypto/milenage.hpp"
#include "sec_agree.hpp"

namespace pcscf {

using aka_crypto::Key128;

struct EspKeys {
    std::vector<std::uint8_t> integrity;  // with the salt appended for AES-GMAC
    std::vector<std::uint8_t> encryption; // with the salt appended for AES-GCM; empty for none
};

// Annex I. The direction and the port role of the sender enter the salt of the "-us" algorithms.
// nullopt for a combination supported() refuses.
std::optional<EspKeys> esp_keys(const Algorithms& algorithms,
                                const Key128& ck,
                                const Key128& ik,
                                bool to_ue,
                                bool from_server_port);

struct Address {
    std::string ip; // an IPv4 or IPv6 literal
    std::uint16_t port = 0;
};

// One unidirectional SA in transport mode, for UDP and TCP between exactly these two ends.
struct SecurityAssociation {
    Address from;
    Address to;
    std::uint32_t spi = 0;
    bool inbound = false; // towards the P-CSCF
    Algorithms algorithms;
    EspKeys keys;
};

class Ipsec {
public:
    virtual ~Ipsec() = default;
    virtual bool add(const SecurityAssociation& sa) = 0;
    virtual void remove(const SecurityAssociation& sa) = 0;
};

// Linux XFRM over netlink; needs CAP_NET_ADMIN. From the start nothing leaves or reaches the
// protected ports unless an SA protects it (7.1: "No unprotected messages shall be sent from or
// received on the ports port_ps and port_pc"). What an earlier P-CSCF process left on these ports
// is removed first. Throws std::runtime_error if the kernel refuses.
std::unique_ptr<Ipsec> make_kernel_ipsec(const std::string& own_ip,
                                         const std::vector<std::uint16_t>& protected_ports);

} // namespace pcscf
