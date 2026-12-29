#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "nf_config/state_map.hpp"

namespace ue_tracking {

// The resources of one API, kept over a restart and bounded.
class Resources {
public:
    // Throws when `state` cannot be read.
    Resources(nf_config::StateMap& state, std::size_t most);

    std::optional<std::string> add(nlohmann::json resource); // its ID; nothing: too many
    std::optional<nlohmann::json> get(const std::string& id) const;
    bool replace(const std::string& id, nlohmann::json resource); // false: not there
    bool remove(const std::string& id);
    std::map<std::string, nlohmann::json> all() const;

private:
    nf_config::StateMap& state_;
    const std::size_t most_;
    mutable std::mutex mutex_;
    std::map<std::string, nlohmann::json> resources_;
};

} // namespace ue_tracking
