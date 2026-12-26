#pragma once

// HTTP Digest as RFC 7616 defines it, for the interfaces on which a UE has no certificate and no
// token: Ua and Ua* of the AF (ADR-0906), Ub of the GBA BSF (ADR-0911).

#include <map>
#include <optional>
#include <string>

namespace sbi_core::http_digest {

using Parameters = std::map<std::string, std::string>;

// The parameters of a "Digest ..." header, their names in lower case; none when it is not a
// well-formed one.
std::optional<Parameters> parse(const std::string& header);

// Empty when there is none.
std::string value_of(const Parameters& digest, const std::string& name);

// `text` as a quoted-string.
std::string quoted(const std::string& text);

enum class Hash { kMd5, kSha256 };

// RFC 7616 3.4.1 with a quality of protection, in lower-case hex. `password` may be binary (RFC
// 3310 3.3); `method` is empty for "rspauth" (3.5).
std::string response(Hash hash,
                     const Parameters& digest,
                     const std::string& password,
                     const std::string& method,
                     const std::string& body);

// The value of Authentication-Info: the server knows the password too (RFC 7616 3.5).
std::string authentication_info(Hash hash,
                                const Parameters& digest,
                                const std::string& password,
                                const std::string& response_body);

// In constant time.
bool same(const std::string& a, const std::string& b);

} // namespace sbi_core::http_digest
