#pragma once

// ADR-0913: the SMF as a consumer of Neasdf_DNSContext (TS 29.556 5.2.2, N88).

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <optional>
#include <string>

#include "edge_discovery.hpp"

namespace smf::edge {

class EdgeDns {
public:
    EdgeDns(Settings settings,
            const std::string& nrf_base_url,
            const std::string& smf_instance_id,
            sbi_core::http2::TlsConfig tls);

    [[nodiscard]] const Settings& settings() const { return settings_; }

    struct Context {
        std::string uri;
        Ipv4 dns_server{}; // for the phone
    };
    // nullopt, with a line in the log: the session goes on without the EASDF.
    std::optional<Context> create(const nlohmann::json& data);

    // ADR-0924: the patch, now. False, with a line in the log: the EASDF did not take it.
    bool patch(const std::string& context_uri, const nlohmann::json& changes);

    // Both later, on a thread of their own: neither a phone nor the AMF waits for the EASDF.
    void let_through(const std::string& context_uri, const Site& site);
    void remove(const std::string& context_uri);

private:
    bool send(const std::string& method,
              const std::string& uri,
              const std::string& body,
              const std::string& content_type);

    const Settings settings_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    sbi_core::BoundedWorker worker_{10000}; // last: ends before what it uses
};

} // namespace smf::edge
