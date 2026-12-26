#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <variant>

#include "dictionary.hpp"

namespace ucmf {

// Nucmf_Provisioning (TS 29.675 V19.2.0): what an AF, itself or through the NEF, says about the
// radio capabilities that a manufacturer gave an ID. One resource has the IDs of one request.
class Provisionings {
public:
    // What the consumer gets: a RacsData, or, when not one ID could be provisioned, an array of
    // RacsFailureReport. Nothing: there is no such resource.
    struct Done {
        std::string id;
        nlohmann::json racs_data;
    };
    struct NothingDone {
        nlohmann::json reports;
    };
    using Outcome = std::variant<Done, NothingDone>;

    // Throws when `state` cannot be read.
    Provisionings(Dictionary& dictionary, nf_config::StateMap& state, std::size_t most);

    // `configs` is racsConfigs of a RacsData.
    Outcome create(const nlohmann::json& configs);
    std::optional<Outcome> replace(const std::string& id, const nlohmann::json& configs);
    // racsConfigs of a RacsDataPatch: null takes an ID away, a new one has to be complete.
    std::optional<Outcome> patch(const std::string& id, const nlohmann::json& configs);
    std::optional<nlohmann::json> get(const std::string& id) const;
    bool remove(const std::string& id);

private:
    using Configs = std::map<std::string, nlohmann::json>; // by RACS ID
    Outcome apply(const std::string& id,
                  Configs& held,
                  const nlohmann::json& wanted,
                  nlohmann::json reports);
    void store(const std::string& id, const Configs& held);

    Dictionary& dictionary_;
    nf_config::StateMap& state_;
    std::size_t most_;
    mutable std::mutex mutex_;
    std::map<std::string, Configs> resources_;
};

} // namespace ucmf
