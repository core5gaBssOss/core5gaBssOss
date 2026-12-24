// AMF -- the access a UE is registered over (ADR-0884).
//
// The number is the access type distinguisher of TS 33.501 Annex A.9 and the NAS connection
// identifier of 6.4.2.2, which is the BEARER of the NAS algorithms (6.4.3.1): "0x01" for 3GPP
// access, "0x02" for non-3GPP access.
#pragma once

#include <cstdint>

namespace amf {

enum class Access : std::uint8_t { ThreeGpp = 1, NonThreeGpp = 2 };

// AccessType, TS29571_CommonData.yaml.
constexpr const char* sbi_name(Access access) {
    return access == Access::NonThreeGpp ? "NON_3GPP_ACCESS" : "3GPP_ACCESS";
}

} // namespace amf
