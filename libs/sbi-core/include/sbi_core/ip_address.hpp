#pragma once

#include <string>

namespace sbi_core {

// ADR-0881. Text forms of TS 29.571 (Ipv4Addr, Ipv6Addr, Ipv6Prefix). An IPv6 address has many
// spellings, so it is never compared as text.

// Both are the same IPv4 or IPv6 address. False when either is not an address.
bool same_ip(const std::string& a, const std::string& b);

// `address` (alone or with a prefix length, e.g. "/128") lies in `prefix`. False when either
// cannot be read or `address` is the wider one.
bool ipv6_prefix_contains(const std::string& prefix, const std::string& address);

} // namespace sbi_core
