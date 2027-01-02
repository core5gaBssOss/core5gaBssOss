#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "services.hpp"
#include "ue_tracking/mailbox.hpp"

namespace sealdd {

using ue_tracking::Refusal;

inline Refusal bad(std::string why, std::string where) {
    return {.status = 400, .why = std::move(why), .where = std::move(where)};
}

// What the owners of applications want of the data of their users: SDD_PolicyConfiguration, TS
// 29.548 6.5 (TS29548_SDD_PolicyConfiguration.yaml).
class Policies {
public:
    Policies(nf_config::StateMap& state, std::size_t most) : kept_(state, most) {}

    // `content` is a PolicyConfig.
    tl::expected<std::string, Refusal>
    add(const Services& services, const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> get(const std::string& caller,
                                              const std::string& id) const;
    tl::expected<void, Refusal> replace(const Services& services,
                                        const std::string& caller,
                                        const std::string& id,
                                        nlohmann::json content);
    tl::expected<void, Refusal> remove(const std::string& caller, const std::string& id);

    // All that count for one user of one service.
    struct Together {
        bool is_time = true;
        bool share_up = false, share_down = false; // bandwidth may go from one user to another
        std::vector<nlohmann::json> guarantees;    // QualGuarThresh
    };
    Together of(const std::string& service, const User& user, Clock::time_point now) const;
    std::vector<nlohmann::json> configs_of(const std::string& service, const User& user) const;

private:
    static std::optional<Refusal>
    check(const Services& services, const std::string& caller, const nlohmann::json& content);
    ue_tracking::Resources kept_;
};

// One direction of the connections of an application server that share its bandwidth, TS 23.433
// 9.8.2.1. bit/s; `most` 0: no limit.
struct Share {
    std::uint64_t least = 0, most = 0, now = 0;
};
// Gives the last one its part of `total` (0: no limit). False: what is left is less than its least.
// With `move`, the others give up what is over their least, and all share the rest equally.
bool share_bandwidth(std::uint64_t total, std::vector<Share>& all, bool move);

} // namespace sealdd
