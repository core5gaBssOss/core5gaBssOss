#pragma once

// The IMS private identity that a UE without an ISIM makes from its IMSI (TS 23.003 13.3):
// "<IMSI>@ims.mnc<MNC>.mcc<MCC>.3gppnetwork.org", a two-digit MNC with a zero in front.

#include <cstddef>
#include <optional>
#include <string>

namespace sbi_core::impi {

// The IMSI, when `impi` is such an identity and its two parts name the same network.
std::optional<std::string> imsi_of(const std::string& impi);

// None when `imsi` is not one or `mnc_digits` is not 2 or 3.
std::optional<std::string> from_imsi(const std::string& imsi, std::size_t mnc_digits);

} // namespace sbi_core::impi
