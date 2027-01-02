#pragma once

// ADR-1068: what a database administrator looks at, for the console: the tables with their columns,
// keys, indexes and sizes, the sessions, the replication and the settings of the server. Only the
// catalogue of the server is asked, never a table of a function: no row and no text of a query is
// in an answer.

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

#include "nf_config/databases.hpp"

namespace oam_gui_bff {

// The server does not answer, or does not let the console in. The text is for the operator.
struct DatabaseUnavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// `own_url` is the address of the console's own database. The console comes with that login, so a
// PostgreSQL server can be looked at only if it is the one that the console uses too. Doris is
// asked with the login that `settings` (not masked) has for it.
nlohmann::json database_overview(const nf_config::Database& database,
                                 const nlohmann::json& settings,
                                 const std::string& own_url);

// `table` is "<schema>.<table>", for Doris the table. null: it is not there.
nlohmann::json database_table(const nf_config::Database& database,
                              const nlohmann::json& settings,
                              const std::string& own_url,
                              const std::string& table);

} // namespace oam_gui_bff
