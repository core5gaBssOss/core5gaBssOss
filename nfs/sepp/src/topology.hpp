#pragma once
// ADR-1026: what TS 33.501 5.9.3.2 wants of a SEPP beside N32 itself: topology hiding, rate
// limiting, and the refusal of a message whose JSON has an "encBlockIndex" of its own.

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sepp {

// Puts a name of this PLMN's domain in the place of each internal address, and back. The name is
// the address itself, encrypted (AES-256-SIV) with a key that only the SEPPs of this PLMN have:
// nothing is stored, every SEPP of the PLMN can read it, and nobody else can make one that leads
// inside.
class TopologyHider {
public:
    // `key`: 64 octets. `own_domain`: "5gc.mnc001.mcc001.3gppnetwork.org". `own_fqdn`: this SEPP,
    // which partners know. `internal_domains`: further domains whose names are internal.
    TopologyHider(std::string key,
                  std::string own_domain,
                  std::string own_fqdn,
                  std::vector<std::string> internal_domains = {});

    // An IP address, a name without a dot, or a name in the domain of this PLMN or an internal one.
    bool internal(std::string_view authority) const;
    std::string hide(std::string_view authority, bool https = true) const; // "h:p" -> a host name
    std::optional<std::string> reveal(std::string_view host) const;        // -> "https://h:p"

    // Of a message to the partner. A header value or JSON string that is a URI with an internal
    // authority gets a hidden one. An NF profile or service (nfInstanceId, serviceInstanceId) keeps
    // no address, and gets a hidden fqdn.
    std::string hide_uri(const std::string& value) const;
    std::string hide_body(const std::string& body, std::string_view content_type) const;
    // Of a message from the partner: the names that it had from us are addresses again.
    std::string reveal_uri(const std::string& value) const;
    std::string reveal_body(const std::string& body, std::string_view content_type) const;

private:
    bool hide_json(nlohmann::json& value, const std::string& host) const; // true: changed
    std::string key_;
    std::string own_domain_;
    std::string own_fqdn_;
    std::vector<std::string> internal_domains_;
};

// "The sending SEPP shall reject messages received from the NF ... with JSON including
// "encBlockIndex" (regardless of the encoding used for that JSON request)."
bool has_enc_block_index(const std::string& body, std::string_view content_type);

// "/nudm-sdm/v2/..." -> "nudm-sdm"
std::string api_name(std::string_view path);

// Named as TS 29.501 names an API: "n<nf>-<service>". Our NFs take callbacks at "n<nf>-callback".
bool is_service_name(std::string_view api);

// So many requests a second for each partner, and as many at once.
class RateLimiter {
public:
    using Clock = std::chrono::steady_clock;
    explicit RateLimiter(double per_second) : per_second_(per_second) {}
    bool allow(const std::string& partner, Clock::time_point now = Clock::now()); // 0 = no limit
    void set(double per_second);                                                  // at any time

private:
    struct Bucket {
        double tokens;
        Clock::time_point at;
    };
    double per_second_;
    std::mutex mutex_;
    std::map<std::string, Bucket> buckets_;
};

} // namespace sepp
