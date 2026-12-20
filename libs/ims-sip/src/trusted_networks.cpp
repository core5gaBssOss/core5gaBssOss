#include "ims_sip/trusted_networks.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <charconv>
#include <optional>
#include <stdexcept>

namespace ims_sip {
namespace {

std::optional<std::uint32_t> parse_ipv4(const std::string& text) {
    in_addr address{};
    if (inet_pton(AF_INET, text.c_str(), &address) != 1) {
        return std::nullopt;
    }
    return ntohl(address.s_addr);
}

} // namespace

TrustedNetworks::TrustedNetworks(const std::vector<std::string>& networks) {
    for (const auto& text : networks) {
        const auto slash = text.find('/');
        const auto address = parse_ipv4(text.substr(0, slash));
        unsigned length = 33;
        if (slash != std::string::npos) {
            const char* end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data() + slash + 1, end, length);
            if (parsed.ec != std::errc() || parsed.ptr != end) {
                length = 33;
            }
        }
        if (!address || length > 32) {
            throw std::invalid_argument("not an IPv4 network: " + text);
        }
        const std::uint32_t mask = length == 0 ? 0 : ~std::uint32_t{0} << (32 - length);
        networks_.push_back({.address = *address & mask, .mask = mask});
    }
}

bool TrustedNetworks::contains(const std::string& ipv4) const {
    const auto address = parse_ipv4(ipv4);
    return address && std::ranges::any_of(networks_, [&](const Network& network) {
               return (*address & network.mask) == network.address;
           });
}

bool TrustedNetworks::sent(const resip::SipMessage& message) const {
    return contains(message.getSource().presentationFormat().c_str());
}

} // namespace ims_sip
