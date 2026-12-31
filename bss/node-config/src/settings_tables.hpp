#pragma once

// ADR-1053: the settings of the functions in PostgreSQL, the master of what operators changed. A
// value is a column, an object a row, a list or a map rows. tables.json, written by
// tools/nrm/settings_tables.py, says which. Secrets are sealed, each in its column.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "aka_crypto/key_ring.hpp"
#include "nf_config/pg_connection.hpp"

namespace node_config {

class SettingsTables {
public:
    struct Kept {
        std::int64_t version = 0;
        std::string delivered; // SHA-256 of the sealed document in etcd
    };
    enum class Reason { Operator, Program };

    // Does not connect: the functions start without PostgreSQL.
    SettingsTables(std::string conninfo, aka_crypto::KeyRing ring);

    static bool has(const std::string& component);

    // All of these throw StoreUnavailable when PostgreSQL does not answer.
    std::map<std::string, Kept> nodes();
    // {"component", "version", "by", "at", "changes"}: the operators' part of a document in etcd.
    std::optional<nlohmann::json> changes(const std::string& node);
    // The last 200 entries, the newest first. Secrets are not shown.
    nlohmann::json history(const std::string& node);
    // Writes the document {component, initial, version, changes, by, at}, reads it back and commits
    // only when it is the same. Throws Refused: 409 when PostgreSQL has a newer version than
    // `before`, 400 when a value has no place in the tables.
    void save(const std::string& node,
              const nlohmann::json& document,
              const nlohmann::json& settings,
              std::int64_t before,
              const std::string& delivered,
              Reason reason);

private:
    template <class Work> auto in_transaction(Work&& work);

    std::string conninfo_;
    aka_crypto::KeyRing ring_;
    std::mutex mutex_;
    std::optional<nf_config::PgConnection> connection_;
};

std::string sha256_hex(const std::string& text);

} // namespace node_config
