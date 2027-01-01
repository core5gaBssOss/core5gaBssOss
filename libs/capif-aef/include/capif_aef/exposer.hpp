#pragma once

#include "sbi_core/authorizer.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/jwt.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "capif_aef/ccf_client.hpp"
#include "capif_aef/policy.hpp"
#include "capif_aef/scope.hpp"

// ADR-0994. The API provider domain of an NF with northbound APIs, by TS 23.222, TS 29.222 and TS
// 33.122: it registers at the CAPIF core function and publishes the APIs (8.28, 8.3), takes calls
// of onboarded API invokers beside those with a token of the NRF (8.15, 8.16; methods 2 and 3 of TS
// 33.122 6.5.2), applies the access control policy (8.17), logs the calls (8.19) and ends the
// access that the CAPIF core function revokes (8.23).
//
// Not built: method 1, TLS-PSK (TS 33.122 6.5.2.1).
namespace capif {

struct ExposerSettings {
    bool enabled = false;
    std::string ccf_base_url;
    std::string credential_file;
    std::string state_dir; // keeps the keys, the identity and the counts of invocations
    // Signed the certificates of the API invokers: that of the CAPIF core function, and of those
    // it is interconnected with.
    std::string ccf_ca_cert_file;
    std::string trust_bundle;      // for the NF's server: its own CA and the one above
    std::string token_public_key;  // of the CAPIF core function's access tokens
    std::string callback_base_url; // where the CAPIF core function reaches this NF
    // Where the API invokers reach it; of the callback URL when empty.
    std::string api_host;
    std::uint16_t api_port = 0;
    std::set<std::string> apis; // the names of those to publish; empty: all
    // Need a token that a resource owner stands behind (RNAA, TS 33.122 6.5.3).
    std::set<std::string> resource_owner_apis;
    std::map<std::string, std::string> categories; // API name -> "serviceAPICategory"
    bool shareable = false;                        // with other CAPIF core functions
    std::vector<std::string> share_with;           // their provider domains; empty: any
    std::chrono::seconds refresh{60};
    std::chrono::milliseconds log_interval{5000};
    std::size_t max_logs = 100000;
};

// The "capif" setting of an NF. Paths that are not absolute are below `certs_dir`.
tl::expected<ExposerSettings, std::string> parse_exposer(const nlohmann::json& setting,
                                                         const std::string& certs_dir);

class Exposer {
public:
    // `prefixes`: which routes of the server are northbound APIs ("/3gpp-").
    Exposer(ExposerSettings settings,
            std::string nf_name,
            std::vector<std::string> prefixes,
            const sbi_core::http2::TlsConfig& nf_tls);
    ~Exposer();
    Exposer(const Exposer&) = delete;
    Exposer& operator=(const Exposer&) = delete;

    // For AuthorizerConfig::first: the verdict on a caller whose certificate the CAPIF core
    // function signed; nothing for an NF.
    std::optional<sbi_core::http2::Authorization> authorize(const sbi_core::http2::Request& req);

    // Learns the northbound APIs from the server's routes, adds its own (AEF_Security_API, the
    // events) and an interceptor, and begins. Call when the NF's routes and its own interceptor
    // are in place, before the server starts.
    void start(sbi_core::http2::Server& server);
    void stop();

    // A GET to the CAPIF core function as the API management function of this domain (ADR-1079).
    ProviderDomain::Answer get_as_management(const std::string& path) const {
        return domain_.send(Role::Management, "GET", path);
    }

private:
    using Clock = std::chrono::system_clock;
    sbi_core::http2::Response on_request(const sbi_core::http2::Request& req,
                                         const std::string& route,
                                         const sbi_core::http2::Handler& handler);
    struct Api {
        std::string name;
        std::string version;
        std::map<std::string, std::set<std::string>> resources; // URI below the version -> methods
        std::string id;                                         // once published
        std::optional<std::vector<sbi_gen::ApiInvokerPolicy>> policies;
    };
    // What the CAPIF core function says of an API invoker.
    struct Known {
        bool good = false;
        std::map<std::string, Levels> apis;
        std::set<std::string> by_certificate; // PKI was selected: no token
        std::chrono::steady_clock::time_point until;
    };

    [[nodiscard]] bool is_api_invoker(const sbi_core::http2::Request& req) const;
    // nullopt: the CAPIF core function did not say.
    std::optional<Known> known(const std::string& invoker_id);
    std::optional<sbi_core::http2::Response> refused_by_policy(const sbi_core::http2::Request& req,
                                                               const std::string& api_name);
    std::optional<sbi_core::http2::Response> refused_by_owner(const sbi_core::http2::Request& req,
                                                              const std::string& api_name) const;
    void log(const sbi_core::http2::Request& req,
             const std::string& route,
             int status,
             Clock::time_point at,
             std::chrono::milliseconds took);
    void on_event(const nlohmann::json& notification);

    void run(const std::stop_token& stop);
    tl::expected<void, std::string> set_up();
    tl::expected<void, std::string> publish();
    tl::expected<void, std::string> subscribe();
    tl::expected<void, std::string> refresh_policies();
    void send_logs();
    void revoke_overused();
    [[nodiscard]] nlohmann::json description(const Api& api) const;

    const ExposerSettings settings_;
    const std::string nf_name_;
    const std::vector<std::string> prefixes_;
    std::set<std::string> ccf_ca_names_;
    std::string callback_path_;
    ProviderDomain domain_;
    sbi_core::jwt::Verifier tokens_;
    PolicyGate gate_;

    std::mutex mutex_;
    std::condition_variable_any more_;
    std::map<std::string, Api> apis_;
    std::map<std::string, Known> known_;
    std::deque<std::pair<std::string, nlohmann::json>> logs_; // API invoker, Log
    // Tokens of a resource owner who took the authorization back (TS 33.122 6.5.3.4 step 4), by
    // their SHA-256, until they end.
    std::map<std::string, std::int64_t> revoked_tokens_;
    std::set<std::pair<std::string, std::string>> overused_; // API invoker, API name
    bool policies_changed_ = false;
    bool log_dropped_ = false;
    std::string subscription_; // its URL path
    std::jthread thread_;
};

// From the setting "capif" of the NF's configuration; null when it is off. The server that `tls`
// is for then also lets API invokers in. Throws when the setting cannot be used.
std::unique_ptr<Exposer> make_exposer(const nlohmann::json& config,
                                      const std::string& certs_dir,
                                      const std::string& nf_name,
                                      std::vector<std::string> prefixes,
                                      sbi_core::http2::TlsConfig& tls);

} // namespace capif
