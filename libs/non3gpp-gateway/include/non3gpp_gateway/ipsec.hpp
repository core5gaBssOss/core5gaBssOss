#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ike_core/crypto.hpp"

// The IPsec of the Linux kernel (XFRM) and the inner addresses of the gateway.
namespace non3gpp {

// A pair of ESP SAs in tunnel mode and what goes through them: everything between one address of
// the gateway and the phone's inner address. Addresses are in host order.
struct ChildSa {
    std::uint32_t outer_gateway = 0, outer_phone = 0;
    std::uint16_t nat_port_gateway = 0, nat_port_phone = 0; // 0: no NAT in between, plain ESP
    std::uint32_t inner_gateway = 0, inner_phone = 0;
    std::uint32_t spi_in = 0, spi_out = 0;
    std::uint32_t reqid = 0; // one per pair: a packet has to come through the SA it belongs to
    ike::Cipher cipher;
};
struct ChildSaKeys {
    ike::View encr_in, integ_in, encr_out, integ_out;
};

class Ipsec {
public:
    virtual ~Ipsec() = default;
    virtual bool add(const ChildSa& sa, const ChildSaKeys& keys) = 0;
    virtual void remove(const ChildSa& sa) = 0;
    // Packets that came in through the SA.
    virtual std::uint64_t received(const ChildSa& sa) = 0;
};

// The address plan inside IPsec: the network's address 1 takes NAS over TCP, the addresses 17 to
// 31 the user plane of PDU sessions 1 to 15, phones get the ones from 32 on.
struct InnerNetwork {
    std::uint32_t base = 0;
    unsigned prefix = 0;
    static constexpr std::uint32_t kFirstPhone = 32;
    explicit InnerNetwork(const std::string& cidr); // throws std::invalid_argument
    std::uint32_t nas() const { return base + 1; }
    std::uint32_t user_plane(std::uint8_t pdu_session) const { return base + 16 + pdu_session; }
    std::uint32_t mask() const { return ~std::uint32_t{0} << (32 - prefix); }
    std::uint32_t phones() const { return (~mask()) - kFirstPhone; } // without the broadcast
};

// Needs CAP_NET_ADMIN. Makes the interface `name` with the gateway's addresses; packets to a phone
// that has no SA end in it, never on a real network. Everything goes with the object. The network
// namespace belongs to the gateway: SAs and policies that it finds there are removed.
std::unique_ptr<Ipsec> kernel_ipsec(const std::string& name, const InnerNetwork& network);

std::uint32_t parse_ipv4(const std::string& text); // host order; throws std::invalid_argument
std::string ipv4_text(std::uint32_t address);

} // namespace non3gpp
