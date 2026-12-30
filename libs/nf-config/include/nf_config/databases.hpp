// ADR-1022: the databases that a configuration names. For the operator console, so never a
// password.
#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace nf_config {

struct Database {
    std::string kind;    // "PostgreSQL", "Valkey", "Doris"
    std::string setting; // the setting that has the address
    std::string host;
    int port = 0;
    std::string name; // the database; for Valkey its number
    std::string user;
};

// nullopt for a text that is no "postgresql://", "postgres://" or "tcp://" address.
std::optional<Database> database_of_url(const std::string& setting, const std::string& url);
std::vector<Database> databases_of(const nlohmann::json& config);

// `config` with another address of the database at `setting`. `change` has host, port, name, user
// and password; what is absent stays as it is. Throws std::invalid_argument with a text for the
// operator.
nlohmann::json
with_database(nlohmann::json config, const std::string& setting, const nlohmann::json& change);

// Milliseconds until the database server answered in its own protocol, nullopt when it did not.
// Needs no password: it asks a PostgreSQL server for TLS, a Valkey server for PING, and reads the
// greeting of Doris.
std::optional<double> ask_database(const Database& database, std::chrono::milliseconds limit);

} // namespace nf_config
