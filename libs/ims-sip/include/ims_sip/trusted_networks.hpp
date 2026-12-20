#pragma once

#include <cstdint>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

namespace ims_sip {

// The IPv4 networks of the trust domain (TS 33.210: the CSCFs' own security domain). Empty: no
// sender is trusted.
class TrustedNetworks {
public:
    // "10.1.0.0/16" each. Throws std::invalid_argument for anything else.
    explicit TrustedNetworks(const std::vector<std::string>& networks);
    bool contains(const std::string& ipv4) const;
    bool sent(const resip::SipMessage& message) const; // the message came from such an address

private:
    struct Network {
        std::uint32_t address = 0;
        std::uint32_t mask = 0;
    };
    std::vector<Network> networks_;
};

} // namespace ims_sip
