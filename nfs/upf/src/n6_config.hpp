#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "downlink.hpp"

// Private to nfs/upf. ADR-0854: what the operator sets for N6 (config/upf.json `n6`). The values
// end up in `ip` commands, so only checked ones leave this parser.
namespace upf {

struct N6Config {
    int mtu = 1500;
    std::vector<std::string> ue_pools; // e.g. "10.45.0.0/16", "2001:db8:45::/48"
};

tl::expected<N6Config, std::string> parse_n6_config(const nlohmann::json& config);

// ADR-0863: `dl_buffering`, what the UPF keeps for idle UEs.
tl::expected<downlink::BufferLimits, std::string> parse_buffer_limits(const nlohmann::json& config);

// ADR-0866: `n3_receive_buffer_kilobytes`, 8192 when absent. How much uplink traffic the kernel
// keeps while the N3 thread is busy; what does not fit is lost before it is counted.
tl::expected<int, std::string> parse_n3_receive_buffer(const nlohmann::json& config);

// ADR-0893: `n3_bind_address`, the IPv4 address of this host that the N3 sockets bind to; empty or
// absent: `advertised`, the one in the F-TEIDs. They differ behind address translation (a container
// with published ports).
tl::expected<std::array<std::uint8_t, 4>, std::string>
parse_n3_bind_address(const nlohmann::json& config, std::array<std::uint8_t, 4> advertised);

} // namespace upf
