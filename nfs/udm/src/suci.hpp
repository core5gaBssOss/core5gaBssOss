#pragma once

// ADR-1017: the SIDF (TS 33.501 V19.7.0 6.12.5): who a SUCI is, with the home network's own private
// keys. The keys are in files; the phones have the public ones on their SIM.

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace udm {

class SuciOpener {
public:
    // `suci` of the UDM: {"accept_null_scheme", "keys": [{"id", "profile": "A"|"B",
    // "private_key_file"}]}. A file name that is not absolute is below `certs_dir`. Throws
    // std::runtime_error for a setting or a key that cannot be used.
    SuciOpener(const nlohmann::json& settings, const std::string& certs_dir);

    // TS 29.571 SupiOrSuci. A SUPI as it is; nullopt for a SUCI that cannot be opened: malformed,
    // an unknown key or scheme, a wrong MAC, or the null scheme when it is not accepted.
    std::optional<std::string> open(const std::string& supi_or_suci) const;

private:
    using PrivateKey = std::array<std::uint8_t, 32>;
    std::map<std::pair<int, char>, PrivateKey> keys_; // home network public key ID, profile
    bool accept_null_scheme_;
};

} // namespace udm
