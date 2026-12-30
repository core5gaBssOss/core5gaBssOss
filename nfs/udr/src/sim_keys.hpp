#pragma once

// ADR-1018: encPermanentKey, encOpcKey and encTopcKey of an AuthenticationSubscription (TS 29.505)
// encrypted before they are stored; protectionParameterId names the key. The UDM opens them.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

#include "aka_crypto/key_ring.hpp"

namespace udr {

class SimKeys {
public:
    explicit SimKeys(std::optional<aka_crypto::KeyRing> ring) : ring_(std::move(ring)) {}

    // The document as it is stored. Values that are in the clear, or sealed with an older key, are
    // sealed with the current one. Throws std::runtime_error when that fails: nothing is stored
    // then. Without a key file the document stays as it is.
    nlohmann::json at_rest(const std::string& ue_id, nlohmann::json document) const;

    // The ID of the current key; empty without a key file.
    std::string current() const { return ring_ ? ring_->current() : std::string{}; }

private:
    std::optional<aka_crypto::KeyRing> ring_;
};

} // namespace udr
