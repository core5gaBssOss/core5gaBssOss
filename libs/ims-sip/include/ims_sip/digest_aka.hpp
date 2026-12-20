#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// HTTP digest with IMS AKA, as the S-CSCF uses it to authenticate a REGISTER (TS 24.229 5.4.1.2,
// TS 33.203 6.1): "AKAv1-MD5" (RFC 3310) and "AKAv2-SHA-256" (RFC 4169). The UE side of the
// integration tests uses the same functions with RES in place of XRES.

namespace ims_sip {

enum class AkaAlgorithm { kAkaV1Md5, kAkaV2Sha256 };

// The "algorithm" header field parameter; compared without regard to case. nullopt for any other.
std::optional<AkaAlgorithm> parse_aka_algorithm(std::string_view name);
std::string_view to_string(AkaAlgorithm algorithm);

using Key128 = std::array<std::uint8_t, 16>;
using Auts = std::array<std::uint8_t, 14>;

// RFC 3310 3.2: the nonce is base64(RAND || AUTN), without the optional server data.
std::string make_aka_nonce(const Key128& rand, const Key128& autn);

struct AkaNonce {
    Key128 rand{};
    Key128 autn{};
};
// Accepts trailing server data and drops it. nullopt if it is not base64 or is under 32 octets.
std::optional<AkaNonce> parse_aka_nonce(const std::string& nonce);

// RFC 3310 3.4: the "auts" parameter of a resynchronisation, base64 of exactly 14 octets.
std::optional<Auts> parse_auts(const std::string& auts);
std::string format_auts(const Auts& auts);

// The fields of an Authorization header field that enter the digest (RFC 7616 3.4.1).
struct DigestFields {
    std::string username;
    std::string realm;
    std::string uri;
    std::string nonce;
    std::string method;
    // Empty, or "auth" with nonce_count and cnonce. "auth-int" is not supported.
    std::string qop;
    std::string nonce_count;
    std::string cnonce;
};

// The digest "response" in lowercase hex. `res` is RES (UE) or XRES (S-CSCF); it is empty when the
// UE reports a synchronisation failure (RFC 3310 3.4). IK and CK enter only AKAv2's password.
// nullopt for an unsupported qop, a qop without nonce count or cnonce, or an OpenSSL failure.
std::optional<std::string> aka_digest_response(AkaAlgorithm algorithm,
                                               std::span<const std::uint8_t> res,
                                               const Key128& ik,
                                               const Key128& ck,
                                               const DigestFields& fields);

// Compares in constant time.
bool verify_aka_digest_response(AkaAlgorithm algorithm,
                                std::span<const std::uint8_t> xres,
                                const Key128& ik,
                                const Key128& ck,
                                const DigestFields& fields,
                                std::string_view received_response);

} // namespace ims_sip
