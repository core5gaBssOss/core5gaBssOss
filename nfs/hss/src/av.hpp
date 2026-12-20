#pragma once

// Authentication vector generation for Nhss_UEAuthentication Get (TS 29.563 5.2.2.2, TS 23.632
// 4.2.2): a fresh 5G HE AKA vector (TS 33.501 6.1.3.2) or an EAP-AKA' vector (TS 33.501 6.1.3.1,
// RFC 9048), from the subscriber's K/OPc/AMF and SQN through the project's Milenage and KDF code
// (libs/aka-crypto) -- the same derivations the UDM's generate-auth-data uses.

#include <string>

#include "TS29563_Nhss_UEAU.hpp"
#include "hss_store.hpp"

namespace hss {

enum class AvKind { FiveGHeAka, EapAkaPrime };

sbi_gen::AvGenerationResponse generate_av(const AvMaterial& m,
                                          AvKind kind,
                                          const std::string& serving_network_name,
                                          const aka_crypto::Key128& rand);

} // namespace hss
