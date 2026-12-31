#pragma once

#include <nlohmann/json.hpp>

#include <string>

// What operators set of the profile that an NF registers at the NRF (ADR-1055). The setting
// `managedNFProfile` has attributes of ManagedNFProfile (TS 28.541, TS28541_5GcNrm.yaml) under
// their names there, `advertised_fqdn` is the name that other NFs reach this instance by.
namespace sbi_core::nrf {

// The setting managedNFProfile of this program, from now on. An empty value says nothing.
// Throws std::runtime_error for one that is not understood, and then has changed nothing.
void use_profile_settings(const nlohmann::json& managed);

// The setting advertised_fqdn; empty: others get the IP address only. Throws std::runtime_error if
// it is no Fqdn of TS 29.571 (it needs two labels or more).
void use_fqdn(const std::string& fqdn);
std::string own_fqdn();

// `profile` (NFProfile, TS 29.510 6.1.6.2.2) as it is registered: with own_fqdn() and with what the
// operators have set, which goes before what the program says itself.
nlohmann::json registered_profile(nlohmann::json profile);

} // namespace sbi_core::nrf
