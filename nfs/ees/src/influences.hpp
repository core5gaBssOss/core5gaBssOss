#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "nef_api.hpp"
#include "ue_tracking/resources.hpp"

namespace ees {

// The way of phones' traffic to an application server at this edge site, which the server asks for:
// Eees_TrafficInfluenceEAS, TS 29.558 V19.8.0 5.15 (TS29558_Eees_TrafficInfluenceEAS.yaml), TS
// 23.558 8.6.7. The core gives it by the NEF's TrafficInfluence (TS 29.522 4.4.7), one subscription
// for each phone or group, or one for all phones.

// What the server has after `request`: {requestorId, tgtUes} or {requestorId, anyUe: true}.
// `before`: nothing for a new one (table 8.12.5.2.2-1, NOTE 1 and 2). An error: why not.
tl::expected<nlohmann::json, std::string>
influence_after(const std::optional<nlohmann::json>& before, const nlohmann::json& request);
// The trafficFilters and trafficRoutes of a TrafficInfluSub, from the EASProfile.
tl::expected<nlohmann::json, std::string> influence_traffic(const nlohmann::json& profile);
// The TrafficInfluSub for one TargetUeIdentification; an empty one is all phones.
nlohmann::json influence_for_core(const nlohmann::json& traffic, const nlohmann::json& target);

class Influences {
public:
    Influences(ue_tracking::Resources& kept, NefApi& nef) : kept_(kept), nef_(nef) {}

    // `content` of influence_after() for `owner`; its ID.
    tl::expected<std::string, Refusal>
    add(const std::string& owner, const nlohmann::json& content, const nlohmann::json& traffic);
    // The content after `request`: what influence_after() says, once the core has it.
    struct Changed {
        nlohmann::json content;
        std::string wrong; // not empty: the request is wrong
        std::optional<Refusal> refused;
    };
    Changed change(const std::string& id, const nlohmann::json& request, std::size_t most);
    // Nothing: it has ended, at the core too.
    std::optional<Refusal> end(const std::string& id);
    // Brings the core up to date: the server is now at `traffic`, and what could not be taken away
    // is tried again. Nothing: done.
    std::optional<Refusal> refresh(const std::string& id, const nlohmann::json& traffic);

private:
    std::mutex& lock_of(const std::string& id) {
        return locks_[std::hash<std::string>{}(id) % locks_.size()];
    }

    // {owner, content, traffic, core: [{target, uri}], leaving: [uri]}
    ue_tracking::Resources& kept_;
    NefApi& nef_;
    // One change at a time for a resource: what the core has and what is kept stay the same.
    std::array<std::mutex, 32> locks_;
};

} // namespace ees
