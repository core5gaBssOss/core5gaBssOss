#pragma once

// ADR-1069: the event bus (Kafka) as its administrator sees it: brokers, topics, readers, how far
// the readers are behind. No message is read.

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

#include "nf_config/databases.hpp"

namespace oam_gui_bff {

// The event bus that a function is set to use, as an entry of its databases: kind "Kafka", `host`
// the brokers, `name` the topic. Empty if it uses none.
std::vector<nf_config::Database> event_buses_of(const nlohmann::json& settings);

// With `at` (ms), and for each topic `written`, a count that only grows. Throws
// DatabaseUnavailable.
nlohmann::json event_bus_overview(const nf_config::Database& bus);

} // namespace oam_gui_bff
