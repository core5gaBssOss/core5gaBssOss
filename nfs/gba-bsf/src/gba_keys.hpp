#pragma once

// ADR-0911: the keys of GBA (TS 33.220 V19.1.0 annex B) and the GBA Push Information (TS 33.223
// V19.0.0 5.2 and 5.3).

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"

namespace gba_bsf {

using Bytes = std::vector<std::uint8_t>;
using Key256 = std::array<std::uint8_t, 32>;
using Autn = std::array<std::uint8_t, 16>;

// One authentication vector; Ks is CK || IK.
struct Vector {
    aka_crypto::Key128 rand{};
    Autn autn{};
    Bytes xres;
    aka_crypto::Key128 ck{};
    aka_crypto::Key128 ik{};
};

Key256 ks_of(const Vector& av);

// TS 33.220 5.3.2 for a UICC that keeps the keys (GBA_U): MAC* = MAC xor Trunc(SHA-1(IK)), and the
// least significant bit of XRES is flipped. SHA-1 because Nhss_gbaSDM cannot say that a UICC
// supports SHA-256.
Vector for_gba_u(Vector av);

// NAF_Id: the FQDN and the five octets of the Ua security protocol identifier (annex H), these in
// hexadecimal. None when they are not ten hexadecimal digits.
std::optional<std::string> naf_id(const std::string& fqdn, const std::string& protocol_hex);

// Annex B.3: Ks_(ext_)NAF, and Ks_int_NAF.
Key256 ks_naf(const Key256& ks,
              const aka_crypto::Key128& rand,
              const std::string& impi,
              const std::string& naf_id);
Key256 ks_int_naf(const Key256& ks,
                  const aka_crypto::Key128& rand,
                  const std::string& impi,
                  const std::string& naf_id);

// Annex B.4. `bsf_name` as in the B-TID.
std::string tmpi_of(const Key256& ks,
                    const aka_crypto::Key128& rand,
                    const std::string& impi,
                    const std::string& bsf_name);
bool is_tmpi(const std::string& name);

struct PushInfo {
    std::string uicc_app_label;
    bool gba_u = false;
    std::string naf_id;
    std::chrono::system_clock::time_point key_expiry;
    std::string p_tid;
};

// TS 33.223 5.3.5, version 1: Key_LT and P-TID encrypted, a MAC of 32 bits over all of it. None
// when a field is longer than its length octet can say.
std::optional<Bytes> push_info(const PushInfo& info, const Vector& av, const std::string& impi);

} // namespace gba_bsf
