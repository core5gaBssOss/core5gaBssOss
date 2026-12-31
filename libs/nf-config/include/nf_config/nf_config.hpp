// nf_config: shared, minimal config-file loader used by every NF/BSS service's main.cpp.
//
// docs/DECISIONS.md ADR-0077 (user-directed, mandatory, project-wide coding decision): no DB
// URL, connection string, or deployment parameter may be a hardcoded literal default inside a
// source file. Real values live in a checked-in per-service JSON config file
// (config/<service>.json at the repo root); an env var of the form <SERVICE>_<KEY> may override
// any single key at deployment time (container/k8s convenience, same override mechanism every
// NF already used for things like AMF_REDIS_URL -- what changes is that the *default* now lives
// in the config file, not a string literal in main.cpp). There is no third, hardcoded fallback.
//
// This does not apply to CERTS_DIR (a CMake-supplied build-time path, not a runtime deployment
// parameter -- same distinction the project already drew for that constant) or to fixed protocol
// identity constants that ADR-0018 already justifies as deliberately fixed (e.g. AMF's own
// kNrfInstanceId, which must match NRF's own hardcoded identity, not a per-deployment value).

#pragma once

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "nf_config/live_settings.hpp"
#include "nf_config/node_agent.hpp"

namespace nf_config {

// Architecture-bonded rule (user-directed, mandatory, cannot be bypassed): a persistence failure
// (SQL DB, in-memory/KV store) or a protocol-initialisation failure MUST terminate the process
// with an error. An NF is never allowed to run in a degraded state that silently drops or fails to
// persist data -- that is the class of bug (CHF silently skipping CDR writes to a disconnected
// store) this rule exists to make impossible. Call fatal() at any such startup failure instead of
// logging a warning and continuing.
[[noreturn]] inline void fatal(std::string_view what) {
    spdlog::critical(
        "FATAL: {} -- exiting. Architecture rule: a persistence or protocol-initialisation "
        "failure must never be bypassed; the process must not continue in a degraded state.",
        what);
    spdlog::shutdown();
    std::_Exit(EXIT_FAILURE);
}

// Resolves and loads a service's JSON config file. Path resolution order: the
// <SERVICE_NAME>_CONFIG_FILE env var if set, else "<config_dir>/<service_name>.json". Throws
// std::runtime_error with the resolved path on failure -- fail fast, same discipline this
// project already applies to Redis::ping() at startup, rather than silently falling back to any
// value not actually present in a config source.
inline nlohmann::json load(const std::string& service_name, const std::string& config_dir) {
    raise_open_files_limit(); // here, because every program starts with it
    std::string env_var_name = service_name;
    for (auto& c : env_var_name) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    env_var_name += "_CONFIG_FILE";

    std::string path = config_dir + "/" + service_name + ".json";
    if (const char* env = std::getenv(env_var_name.c_str())) {
        path = env;
    }

    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("nf_config: could not open config file: " + path);
    }
    nlohmann::json j;
    in >> j;
    j = central_settings(service_name, path, std::move(j)); // ADR-1022
    // ADR-0478: the one process-wide TLS floor ("1.3" default, "1.2" opt-in for TS 33.210 6.2.1
    // interop). Handed to sbi_core through the environment so no NF main needs an edit and
    // sbi_core needs no dependency on this header; an already-set environment value wins.
    if (j.contains("tls_min_version") && j.at("tls_min_version").is_string()) {
        ::setenv("SBI_TLS_MIN_VERSION", j.at("tls_min_version").get<std::string>().c_str(), 0);
    }
    // ADR-0875: the revocation list for the peers of every TLS connection, handed over the same
    // way.
    if (j.contains("tls_crl_path") && j.at("tls_crl_path").is_string()) {
        ::setenv("SBI_TLS_CRL_PATH", j.at("tls_crl_path").get<std::string>().c_str(), 0);
    }
    // ADR-0883: the SCP that this NF sends its SBI requests through (TS 29.500 6.10); absent or
    // empty: it sends them to their targets itself.
    if (j.contains("scp_base_url") && j.at("scp_base_url").is_string()) {
        ::setenv("SBI_SCP_API_ROOT", j.at("scp_base_url").get<std::string>().c_str(), 0);
    }
    // ADR-0888: the instances that take over from each other (sbi_core/alternatives.hpp).
    if (const auto it = j.find("sbi_alternatives"); it != j.end()) {
        const bool usable = it->is_array() && std::ranges::all_of(*it, [](const auto& e) {
                                return e.is_object() && e.contains("api_root") &&
                                       e.at("api_root").is_string() && e.contains("alternatives") &&
                                       e.at("alternatives").is_array();
                            });
        if (!usable) {
            throw std::runtime_error("nf_config: sbi_alternatives in " + path +
                                     " is not a list of {api_root, alternatives}");
        }
        ::setenv("SBI_ALTERNATIVES", it->empty() ? "" : it->dump().c_str(), 0);
    }
    // ADR-1044: the parameters that sbi_core's server tells the CHF.
    if (const auto it = j.find("told_parameters"); it != j.end()) {
        const auto* nrf =
            std::getenv((env_var_name.substr(0, service_name.size()) + "_NRF_BASE_URL").c_str());
        ::setenv("SBI_TOLD_PARAMETERS",
                 nlohmann::json{
                     {"setting", *it},
                     {"nrf_base_url",
                      nrf != nullptr ? std::string(nrf) : j.value("nrf_base_url", std::string{})}}
                     .dump()
                     .c_str(),
                 0);
    }
    // ADR-1055: what sbi_core adds to the profile that this NF registers at the NRF.
    if (const auto it = j.find("managedNFProfile"); it != j.end()) {
        ::setenv("SBI_NF_PROFILE", it->dump().c_str(), 0);
    }
    if (const auto it = j.find("advertised_fqdn"); it != j.end() && it->is_string()) {
        const auto* const env = std::getenv(variable_of(service_name, "advertised_fqdn").c_str());
        ::setenv("SBI_ADVERTISED_FQDN", env != nullptr ? env : it->get<std::string>().c_str(), 0);
    }
    // ADR-0490: TS 29.500 5.2.2.2 -- every SBI request "should" carry a User-Agent starting with
    // the requester's TS 29.510 NFType. Set only for a service whose name IS an NFType (eir is the
    // NFType 5G_EIR); hello-nf, li-* and the BSS services are not NFs and send none rather than an
    // invented type. Handed to sbi_core like the TLS floor; an already-set value wins.
    {
        static const char* const kNfTypes[] = {
            "AANF", "ADM", "ADRF", "AIOTF",  "AMF", "AUSF",  "BSF",  "CHF",   "DCCF",
            "GMLC", "LMF", "MFAF", "NEF",    "NRF", "NSACF", "NSSF", "NWDAF", "PCF",
            "SCP",  "SMF", "SMSF", "TSCTSF", "UDM", "UDR",   "UDSF", "UPF"};
        const std::string upper = env_var_name.substr(0, service_name.size());
        std::string nf_type = service_name == "eir" ? "5G_EIR" : "";
        for (const char* t : kNfTypes) {
            if (upper == t) {
                nf_type = t;
            }
        }
        if (!nf_type.empty()) {
            ::setenv("SBI_USER_AGENT", nf_type.c_str(), 0);
        }
    }
    return j;
}

// Returns the value for `key`: an env var named `env_name` wins if set (deployment-time
// override), otherwise the config file's own value for `key`. Throws if neither source has it --
// there is deliberately no third, in-source literal default.
template <typename T>
T require(const nlohmann::json& config, const std::string& key, const char* env_name = nullptr) {
    if (env_name != nullptr) {
        const char* env = std::getenv(env_name);
        if (env != nullptr && !NodeFacts::instance().has_central(env_name)) { // ADR-1022
            NodeFacts::instance().from_environment(key);
            if constexpr (std::is_same_v<T, std::string>) {
                return T(env);
            } else {
                return nlohmann::json::parse(env).template get<T>();
            }
        }
    }
    if (!config.contains(key)) {
        throw std::runtime_error("nf_config: missing required config key: " + key);
    }
    return config.at(key).get<T>();
}

// ADR-0355: the same precedence as require<> -- environment first, then the config file -- for a
// key that is allowed to be absent. Returns nullopt only when NEITHER supplies it, so a caller's
// .value_or(default) is the single place the default lives. Added rather than reaching for
// config.value(): that ignores the environment, which is precisely what left the 3M-CDR run's
// CHF instances on a dead PostgreSQL port (ADR-0352).
template <typename T>
std::optional<T>
optional(const nlohmann::json& config, const std::string& key, const char* env_name = nullptr) {
    if (env_name != nullptr) {
        const char* env = std::getenv(env_name);
        if (env != nullptr && !NodeFacts::instance().has_central(env_name)) { // ADR-1022
            NodeFacts::instance().from_environment(key);
            if constexpr (std::is_same_v<T, std::string>) {
                return T(env);
            } else {
                return nlohmann::json::parse(env).template get<T>();
            }
        }
    }
    if (!config.contains(key)) {
        return std::nullopt;
    }
    return config.at(key).get<T>();
}

} // namespace nf_config
