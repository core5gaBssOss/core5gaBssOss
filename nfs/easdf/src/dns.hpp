#pragma once

// ADR-0913: DNS messages (RFC 1035) as far as the EASDF has to understand and change them: the
// question, the addresses in the answer and the EDNS Client Subnet option (RFC 6891, RFC 7871).
// Everything else goes through as it came.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace easdf {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::uint16_t kTypeA = 1;
inline constexpr std::uint16_t kTypeAaaa = 28;
inline constexpr std::uint8_t kServFail = 2;

struct ClientSubnet {
    std::uint16_t family = 1; // 1: IPv4, 2: IPv6 (RFC 7871 6)
    std::uint8_t source_prefix = 0;
    std::uint8_t scope_prefix = 0;
    Bytes address; // 4 or 16 octets; those behind the prefix are 0
    bool operator==(const ClientSubnet&) const = default;
};

struct DnsMessage {
    std::uint16_t id = 0;
    bool response = false;
    std::string name; // of the question: lower case, no dot at the end
    std::uint16_t type = 0;
    std::vector<std::string> answer_names;
    std::vector<Bytes> addresses; // of A and AAAA answers, 4 or 16 octets
    bool edns = false;            // has an OPT record
    std::optional<ClientSubnet> subnet;
};

// Nullopt: not one well-formed standard message with exactly one question.
std::optional<DnsMessage> parse(const Bytes& packet);

// The following take a packet that parse() accepts.

void set_id(Bytes& packet, std::uint16_t id);
// Replaces or adds the option, or takes it out. Records behind the OPT record, which are optional
// or a signature that does not hold any more, are left out when it changes.
Bytes with_subnet(const Bytes& packet, const std::optional<ClientSubnet>& subnet);
// Without the OPT record, for one who did not send one (RFC 6891 6.1.1).
Bytes without_edns(const Bytes& packet);
// An answer to `query` with those of the addresses that are of the type it asks for.
Bytes answer(const Bytes& query, const std::vector<Bytes>& addresses, std::uint32_t ttl);
Bytes failure(const Bytes& query, std::uint8_t rcode);
// Fits into a UDP answer to `query`; otherwise the header and the question with TC, for the
// client to come back over TCP.
Bytes for_udp(const Bytes& query, const Bytes& response);

} // namespace easdf
