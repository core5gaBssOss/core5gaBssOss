#pragma once

// ADR-1105: what the DCSF makes of a change that a company asks for (TS 23.228 V19.8.0 AG.2, events
// EXTERNAL_SESSION_UPDATE and EXTERNAL_SESSION_CREATE): the same rights hold as for an application
// that the phones start, and each phone that gets a channel needs them. The MF anchors each one.

#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <set>
#include <string>

#include "rights.hpp"

namespace dcsf {

// The users that get a channel by this event; `targetIds` of each media names them.
std::set<std::string> targets_of(const nlohmann::json& event);

// Whether the rights cover each media of the event.
bool allows(const Rights& rights, const nlohmann::json& event);

// Where a phone finds its applications (MDC1), for a bootstrap data channel to this user.
struct ApplicationList {
    nlohmann::json endpoint; // MdcEndpoint of this DCSF
    std::string root;        // replaceHttpUrl
};
// mediaInstructionSet: ORIGINATE_MEDIA for each media. The key is its mediaCorrectionId, because
// mediaId is null for new media (TS 29.175 table 6.2.6.2.3-1) and something has to say which one it
// is. Nothing: one of them cannot be given.
std::optional<nlohmann::json>
instructions(const nlohmann::json& event,
             const std::function<std::optional<ApplicationList>(const std::string& user)>& list);

} // namespace dcsf
