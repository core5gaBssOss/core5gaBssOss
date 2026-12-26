#pragma once

// ADR-0906: HTTP Digest (RFC 7616) as the Ua* protocol of AKMA: TS 33.535 B.1.2, TS 33.222 5.3.0,
// TS 24.109 annex K. The user name is the A-KID, the password the KAF in Base64.

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace akma_af {

// The parameters of an "Authorization: Digest ..." header, their names in lower case; none when it
// is not a well-formed one.
std::optional<std::map<std::string, std::string>> parse_digest(const std::string& header);

struct DigestRequest {
    std::string method;
    std::string target; // path and query, as in the request
    std::string body;
};

class DigestAuth {
public:
    using Clock = std::chrono::system_clock;

    // `realm`: "<prefix>@<FQDN of the AF>".
    DigestAuth(std::string realm, std::chrono::seconds nonce_lifetime);

    // The value of WWW-Authenticate. `stale`: the credentials were right, the nonce is used up.
    std::string challenge(bool stale, Clock::time_point now) const;

    // The A-KID of a request that answers a challenge of this AF; its response is not checked yet.
    std::optional<std::string> user_of(const std::map<std::string, std::string>& digest,
                                       const DigestRequest& request) const;

    enum class Verdict : std::uint8_t { Ok, Stale, Wrong };
    Verdict verify(const std::map<std::string, std::string>& digest,
                   const DigestRequest& request,
                   const std::string& password,
                   Clock::time_point now);

    // The value of Authentication-Info: this AF knows the password too (RFC 7616 3.5).
    static std::string authentication_info(const std::map<std::string, std::string>& digest,
                                           const std::string& password,
                                           const std::string& response_body);

private:
    std::string nonce_mac(const std::string& expiry) const;

    const std::string realm_;
    const std::chrono::seconds nonce_lifetime_;
    std::array<std::uint8_t, 32> nonce_key_{};
    struct Used {
        std::uint32_t count = 0;
        Clock::time_point until;
    };
    std::mutex mutex_;
    std::map<std::string, Used> used_; // nonces of requests that were accepted
};

// RFC 7616 3.4.1 with SHA-256, also what the UE calculates. `method` is empty for "rspauth".
std::string digest_response(const std::map<std::string, std::string>& digest,
                            const std::string& password,
                            const std::string& method,
                            const std::string& body);

} // namespace akma_af
