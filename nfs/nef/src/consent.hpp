#pragma once

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <set>
#include <string>
#include <utility>

#include "influence.hpp"

// ADR-1065: whether a customer agrees (TS 33.501 annex V.3; TS 33.558 5.1.3: the NEF enforces it
// for an EES that uses the core over the NEF).
namespace nef {

class Consent {
public:
    struct Settings {
        bool for_location = false;          // off: nobody is asked
        std::set<std::string> edge_servers; // EESs, by NF instance ID
    };
    Consent(Settings settings, influence::Broker& core, std::string udm_base_url);

    bool asked() const { return settings_.for_location; }
    // TS 29.522 4.4.2: why an EES that would not learn of a consent taken back is refused, as
    // {status, cause}. `subscription`: its MonitoringEventSubscription.
    std::optional<std::pair<int, std::string>>
    refused_edge_server(const std::string& caller, const nlohmann::json& subscription) const;

    // The UcPurpose (TS 29.503) for a location that `caller` asks for.
    std::string purpose_of(const std::string& caller) const;
    // Whether the customer with this GPSI lets `caller` know where the phone is. nullopt: the core
    // does not say, which is no consent either.
    std::optional<bool> to_location(const std::string& gpsi, const std::string& caller);

private:
    const Settings settings_;
    influence::Broker& core_;
    const std::string udm_base_url_;
};

} // namespace nef
