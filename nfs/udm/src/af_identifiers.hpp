#pragma once

// ADR-1063: who a phone is for one application function (TS 23.502 4.15.10, TS 23.501 5.20 "the UDM
// can generate an AF specific UE Identifier"): an External Identifier (TS 23.003 19.7.2) that is
// different for each AF. It is the SUPI, encrypted with the UDM's key, so that nothing is stored
// and every UDM gives the same one and can read it.

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace udm {

class AfIdentifiers {
public:
    // `af_identifiers` of the UDM: {"realm", "key_file"}; without a realm there are none. Throws
    // std::runtime_error for a key that cannot be used.
    AfIdentifiers(const nlohmann::json& settings, const std::string& certs_dir);

    // The GPSI "extid-<name>@<realm>" of `supi` for `af`, which is all that says who asks.
    std::optional<std::string> make(const std::string& supi, const std::string& af) const;
    // The SUPI of a GPSI that make() gave; nullopt for any other.
    std::optional<std::string> open(const std::string& gpsi) const;

private:
    std::string realm_;
    std::array<std::uint8_t, 64> key_{};
};

} // namespace udm
