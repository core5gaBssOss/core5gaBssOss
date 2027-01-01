#pragma once

// ADR-1069: how hard a database or the event bus works, which statements cost the most, and what
// would make it better. Only figures and the shape of statements: every value in a statement is
// taken out before it leaves the console's server.

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

#include "nf_config/databases.hpp"

namespace oam_gui_bff {

// Counters that only grow (`counters`), figures of this moment (`now`) and the time in ms (`at`).
// Cheap: an open screen asks every few seconds and works out the rates.
nlohmann::json database_pulse(const nf_config::Database& database,
                              const nlohmann::json& settings,
                              const std::string& own_url);

// The statements, tables, indexes and waits, and under `improvements` what to do about them.
nlohmann::json database_load(const nf_config::Database& database,
                             const nlohmann::json& settings,
                             const std::string& own_url);

// What is worth changing, the most urgent first: {level: high|medium|low, what, why, how,
// statement?}. `facts` is the rest of the answer of database_load or event_bus_overview.
nlohmann::json improvements(const nlohmann::json& facts);

// "SELECT a FROM t WHERE b IN ('x', 'y') LIMIT 7" -> "SELECT a FROM t WHERE b IN (?) LIMIT ?".
// `quotes`: what a text is written between, ' for PostgreSQL, ' and " for Doris.
std::string without_values(std::string_view statement, std::string_view quotes);

} // namespace oam_gui_bff
