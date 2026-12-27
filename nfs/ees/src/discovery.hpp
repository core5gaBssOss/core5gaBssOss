#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace ees {

// Which application servers a phone may use, TS 24.558 V19.5.0 5.3.2.2.2 step d.

// Why a request (EasDiscoveryReq of TS24558_Eees_EASDiscovery.yaml) cannot be answered: a filter
// this EES does not know how to apply. It is refused, because an answer without it would be wrong.
std::optional<std::string> filter_error(const nlohmann::json& request);

// Whether the server of this EASProfile fits the filters and the phone's place. A phone whose
// place is not in the request is told of all of them.
bool fits(const nlohmann::json& profile, const nlohmann::json& request);

} // namespace ees
