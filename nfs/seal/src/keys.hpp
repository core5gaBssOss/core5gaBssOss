#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "aka_crypto/aead.hpp"
#include "groups.hpp"
#include "nf_config/state_map.hpp"
#include "val_services.hpp"

namespace seal {

// The key management server of TS 23.434 and TS 33.434: an application server leaves the key
// material of a service, a user or a phone, and the other servers of the service get it.
// SS_KMParametersProvisioning and SS_KeyInfoRetrieval, TS 29.549 V19.9.0 7.6
// (TS29549_SS_KMParametersProvisioning.yaml, TS29549_SS_KeyInfoRetrieval.yaml).
// The material is stored encrypted (AES-256-GCM, as ADR-0514) and is never logged.
class Keys {
public:
    struct Settings {
        std::string server_id; // skmsId
        std::size_t most = 0;
        std::size_t largest = 0; // characters of one payload
    };
    // Throws when `state` cannot be read.
    Keys(nf_config::StateMap& state, Settings settings, const aka_crypto::Aes256Key& kek);

    // `request`: VALKeyPpReq. The VALKeyPpResp.
    tl::expected<nlohmann::json, Refusal>
    put(const ValServices& services, const std::string& caller, const nlohmann::json& request);
    // The ValKeyInfo; `target`: ValTargetUe, or null for the service itself.
    tl::expected<nlohmann::json, Refusal> get(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& service,
                                              const nlohmann::json& target) const;

private:
    // The keys of services and users that are no longer there. There is no interface to delete a
    // key, and nobody gets these: they go when the room is needed.
    void forget_others(const ValServices& services); // under mutex_
    static std::optional<Refusal> check(const ValServices& services,
                                        const std::string& caller,
                                        const std::string& service,
                                        const nlohmann::json& target);

    const Settings settings_;
    const aka_crypto::Aes256Key kek_;
    nf_config::StateMap& state_;
    mutable std::mutex mutex_;
    std::map<std::string, std::string> sealed_; // by service and target, in hexadecimal
};

// A file with 64 hexadecimal digits; nothing: there is none, or it is another text.
std::optional<aka_crypto::Aes256Key> read_kek(const std::string& path);

} // namespace seal
