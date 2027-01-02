#pragma once

// ADR-1112: the business tables of the functions (the devices of the EIR, for example): what they
// hold is declared in function_tables/<function>.json, and the console draws its screens from that.
// A table that the function writes itself can only be read here.

#include <nlohmann/json.hpp>

#include <mutex>
#include <optional>
#include <string>

#include "nf_config/pg_connection.hpp"

namespace node_config {

class FunctionTables {
public:
    static constexpr std::size_t kPage = 200;          // rows of one answer
    static constexpr std::size_t kMostChanges = 5'000; // rows of one change

    // Does not connect. Empty: there is no database, and everything is refused with 503.
    explicit FunctionTables(std::string conninfo) : conninfo_(std::move(conninfo)) {}

    // The declarations, all or those of one function: {"tables": [{"function", "name", ...}]}.
    static nlohmann::json declared(const std::string& function = {});

    // Does a table say something about single persons (ADR-1114)? Its readers need a right for it.
    static bool personal(const std::string& function, const std::string& table);

    // The rows whose text has `find` in it, after the row with the key `after`. All of these throw
    // Refused, or StoreUnavailable when PostgreSQL does not answer.
    nlohmann::json rows(const std::string& function,
                        const std::string& table,
                        const std::string& find,
                        const nlohmann::json& after);
    // The last 200 changes, the newest first.
    nlohmann::json history(const std::string& function, const std::string& table);
    // {"by", "reason", "rows": [...], "remove": [keys]}: all of it or nothing. A row may say the
    // "revision" that its writer saw; 0 means that it must be new. Gives the number of changes.
    nlohmann::json
    change(const std::string& function, const std::string& table, const nlohmann::json& body);

private:
    template <class Work> auto in_transaction(Work&& work);

    std::string conninfo_;
    std::mutex mutex_;
    std::optional<nf_config::PgConnection> connection_;
};

} // namespace node_config
