#pragma once

// The SCP's own job (ADR-0883; TS 29.500 6.10, TS 23.501 Annex E): it takes a request of one NF,
// finds the target -- named in 3gpp-Sbi-Target-apiRoot, or discovered at the NRF on behalf of the
// sender (3gpp-Sbi-Discovery-*) -- and forwards it. Who may use a service is decided by its
// producer: the sender's access token goes along unchanged, and this SCP requests none on behalf
// of others (that needs Client Credentials Assertions, TS 33.501 13.4.1.3.2, which the NRF of
// this project does not take).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace scp {

// An NF service instance that can take the request.
struct Candidate {
    std::string api_root;
    std::string nf_instance_id;
    std::string service_instance_id;
    std::string nf_group_id; // empty: none
    std::int64_t priority = 65535;
    std::int64_t load = 0;
};

// "nudm-sdm", "v2" of "/nudm-sdm/v2/...". Empty: the path has no such parts.
std::pair<std::string, std::string> service_and_version(const std::string& path);

// The candidates of a SearchResult (TS 29.510) for `service` in `api_version`, best priority
// first and, among equals, least load first. `other_version`: there is one, but in none of its
// versions.
std::vector<Candidate> candidates_from(const nlohmann::json& search_result,
                                       const std::string& service,
                                       const std::string& api_version,
                                       bool& other_version);

class Relay {
public:
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::http2::ClientRequest&)>;
    struct Settings {
        std::string fqdn;     // in the Via and Server headers (6.10.8)
        std::string nrf_base; // for the delegated discovery
        std::size_t max_in_flight = 120;
    };

    // `to_target` sends what is relayed, without any token of this SCP; `to_nrf` with its token.
    Relay(Settings settings, Send to_target, Send to_nrf);

    sbi_core::http2::Response handle(const sbi_core::http2::Request& request);

private:
    struct Found {
        std::vector<Candidate> candidates;
        std::chrono::steady_clock::time_point until;
    };

    sbi_core::http2::Response forward(const sbi_core::http2::Request& request);
    tl::expected<std::vector<Candidate>, sbi_core::http2::Response>
    discover(const std::map<std::string, std::string>& factors,
             const std::string& path,
             bool from_cache,
             std::string& key);
    sbi_core::http2::Response problem(int status,
                                      const std::string& title,
                                      const std::string& detail,
                                      const std::string& cause) const;
    // The answer of the target as the sender gets it.
    sbi_core::http2::Response answer(sbi_core::http2::ClientResponse from_target,
                                     const std::string& api_root,
                                     const Candidate* selected) const;

    Settings settings_;
    Send to_target_;
    Send to_nrf_;
    std::atomic<std::size_t> in_flight_{0};
    std::atomic<std::size_t> turn_{0};
    std::mutex mutex_;                   // guards found_
    std::map<std::string, Found> found_; // by discovery query and version
};

} // namespace scp
