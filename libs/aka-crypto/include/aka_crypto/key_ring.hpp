#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "aka_crypto/aead.hpp"

// ADR-1018: the keys that the long-term keys of the SIMs (K, OPc) are encrypted with at rest (TS
// 33.117 4.2.3.2.3). The file has one key in a line, "<id> <64 hex digits>": the first one seals,
// each of them opens, so a new key goes on top and the old one stays until nothing needs it.

namespace aka_crypto {

class KeyRing {
public:
    // Throws std::runtime_error, which never quotes the content, for a file that cannot be used.
    static KeyRing from_file(const std::string& path);

    const std::string& current() const { return keys_.front().first; }

    // AES-256-GCM with the first key: hex of IV || cipher text || tag. `context` says where the
    // value belongs; it opens only there.
    std::optional<std::string> seal(std::string_view plain, std::string_view context) const;
    std::optional<std::string>
    open(std::string_view id, const std::string& sealed_hex, std::string_view context) const;

private:
    std::vector<std::pair<std::string, Aes256Key>> keys_; // never empty
};

} // namespace aka_crypto
