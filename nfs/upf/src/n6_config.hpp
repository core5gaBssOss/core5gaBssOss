#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <tl/expected.hpp>
#include <vector>

// Private to nfs/upf. ADR-0854: what the operator sets for N6 (config/upf.json `n6`). The values
// end up in `ip` commands, so only checked ones leave this parser.
namespace upf {

struct N6Config {
    int mtu = 1500;
    std::vector<std::string> ue_pools; // IPv4 prefixes, e.g. "10.45.0.0/16"
};

tl::expected<N6Config, std::string> parse_n6_config(const nlohmann::json& config);

} // namespace upf
