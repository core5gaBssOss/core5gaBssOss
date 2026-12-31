#pragma once

// ADR-1022: what the service keeps for each node. Every node has key spaces of its own:
//   /node-config/v1/settings/<node>         its initial settings and the operators' changes, sealed
//   /node-config/v1/state/<node>/<instance> its last report
//   /node-config/v1/restart/<node>          a restart that an operator asked for

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "aka_crypto/key_ring.hpp"
#include "etcd.hpp"

namespace node_config {

// The differences from `from` to `to`, a list of {"path": [..], "value": ..}, without "value" for a
// setting that is gone. An array counts as one value.
nlohmann::json changes_between(const nlohmann::json& from, const nlohmann::json& to);
// `initial` with `changes`. A change inside an object that no longer exists is left out.
nlohmann::json with_changes(nlohmann::json initial, const nlohmann::json& changes);

struct Refused : std::runtime_error {
    Refused(int s, const std::string& what) : std::runtime_error(what), status(s) {}
    int status;
};

class SettingsTables;

class Nodes {
public:
    using Clock = std::function<std::int64_t()>; // milliseconds since 1970

    // With `tables` (ADR-1053) PostgreSQL is the master of the settings of the functions that have
    // tables, and etcd brings them there.
    Nodes(KeyValueStore& store,
          aka_crypto::KeyRing ring,
          Clock clock,
          SettingsTables* tables = nullptr);

    // A node starts: {"version", "settings"}.
    nlohmann::json start(const std::string& node, const nlohmann::json& body);
    // {"restart": bool}, and {"version", "settings"} when they are not at the version "seen".
    nlohmann::json report(const std::string& node, const nlohmann::json& body);
    void stopped(const std::string& node, const nlohmann::json& body);

    // For the console.
    nlohmann::json all();
    std::optional<nlohmann::json> one(const std::string& node);
    // {"version"}. Refused (409) when the settings are not at `version` any more.
    nlohmann::json change(const std::string& node, const nlohmann::json& body);
    void restart(const std::string& node, const nlohmann::json& body);
    // Who changed what and when. Refused (404) for a function without tables.
    nlohmann::json history(const std::string& node);

    // Makes etcd and PostgreSQL the same: what a program brought with its start goes to PostgreSQL,
    // a newer version in PostgreSQL to etcd. To be called again and again.
    void synchronize();

private:
    struct Document {
        nlohmann::json content;
        std::int64_t revision = 0;
    };
    std::optional<Document> read(const std::string& node);
    nlohmann::json opened(const std::string& node, const std::string& text) const;
    // The operators' part of PostgreSQL in the document of etcd, until etcd has that version.
    void deliver(const std::string& node);
    std::string sealed(const std::string& node, const nlohmann::json& content) const;
    nlohmann::json instances(const std::map<std::string, Entry>& states,
                             const std::string& node) const;

    KeyValueStore& store_;
    aka_crypto::KeyRing ring_;
    Clock clock_;
    SettingsTables* tables_;
    std::map<std::string, std::string> without_place_; // node -> what is logged once
};

} // namespace node_config
