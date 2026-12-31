#pragma once

// NF static-configuration management (ADR-0425): read, validate against the DERIVED schema,
// mask credentials, and apply (atomic file replace). Every NF in this repository reads its
// settings once at start-up -- none re-reads them -- so a change takes effect with the next
// restart. ADR-1022: the settings are in the node-config service. Without its address (one host,
// tests) they are the files config/<nf>.json, and "apply" replaces the file.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oam_gui_bff {

inline constexpr const char* kCredentialMask = "********";

// The node-config service (ADR-1022), several instances of which one is enough.
class CentralSettings {
public:
    CentralSettings(std::vector<std::string> base_urls, sbi_core::http2::Client& client)
        : base_urls_(std::move(base_urls)), client_(client) {}

    struct Answer {
        long status = 0; // 0: no instance answered
        nlohmann::json body;
    };
    // `path` begins after /node-config/v1/nodes.
    Answer
    ask(const std::string& method, const std::string& path, const nlohmann::json& body = nullptr);

private:
    std::vector<std::string> base_urls_;
    sbi_core::http2::Client& client_;
};

class NfConfigManager {
public:
    // The settings of a node that has started, and their version in the node-config service.
    struct Current {
        nlohmann::json content;
        std::optional<int> version; // nullopt: this is the shipped file
    };
    NfConfigManager(std::string config_dir,
                    std::string schema_dir,
                    std::set<std::string> editable,
                    CentralSettings* central = nullptr);

    CentralSettings* central() const { return central_; }
    // Every component that has a schema.
    std::vector<std::string> components() const;
    // Whose schema a node has: nwdaf for the node nwdaf-mtlf.
    std::string component_of(const std::string& node) const;

    bool editable(const std::string& nf) const {
        return editable_.contains("*") || editable_.contains(component_of(nf));
    }

    std::optional<nlohmann::json> schema(const std::string& nf) const;
    // Throws std::runtime_error when the node-config service does not answer.
    std::optional<Current> current(const std::string& nf) const;

    // Subset of JSON Schema draft-07 the deriver emits: type, properties, required,
    // additionalProperties (false, or the schema of a map's values), items, minItems, maxItems,
    // enum, oneOf of const values, pattern, minLength, minimum, maximum, exclusiveMinimum,
    // nullable, and our x-ascending and x-unique (rules between the items of an array). Returns
    // human-readable errors (paths + rule, never values -- a value may be a credential).
    static std::vector<std::string> validate(const nlohmann::json& schema,
                                             const nlohmann::json& doc);

    // Settings marked x-locked in the schema that `proposed` would change: shown here, changed
    // elsewhere (lawful interception).
    static std::vector<std::string> locked_changes(const nlohmann::json& schema,
                                                   const nlohmann::json& proposed,
                                                   const nlohmann::json& current);

    // Replaces every x-sensitivity:credential value with kCredentialMask.
    static nlohmann::json mask(const nlohmann::json& schema, nlohmann::json doc);
    // For a proposed document: a credential still equal to kCredentialMask means "unchanged" and
    // takes the current value.
    static nlohmann::json unmask_unchanged(const nlohmann::json& schema,
                                           nlohmann::json proposed,
                                           const nlohmann::json& current);

    // Stores the settings, in the node-config service only when they are still at `version`. Throws
    // on failure, with a text for the operator.
    void apply(const std::string& nf,
               const nlohmann::json& content,
               std::optional<int> version,
               const std::string& by) const;

private:
    std::string config_dir_;
    std::string schema_dir_;
    std::set<std::string> editable_;
    CentralSettings* central_;
};

} // namespace oam_gui_bff
