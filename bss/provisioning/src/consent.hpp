#pragma once

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <tl/expected.hpp>

// ADR-1065: what a customer agrees to, as the operator records it.
namespace provisioning {

// {"supi", "location", "edgeLocation", "analytics", "modelTraining", "energy"} -> a
// UcSubscriptionData (TS 29.503) with the purposes that the request names. The error says what is
// wrong with it.
tl::expected<nlohmann::json, std::string> consent_document(const nlohmann::json& request);
// The same way back.
nlohmann::json consent_shown(const std::string& supi, const nlohmann::json& document);

} // namespace provisioning
