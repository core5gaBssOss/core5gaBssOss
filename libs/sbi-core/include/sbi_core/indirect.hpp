#pragma once

#include "sbi_core/http2_client.hpp"

#include <memory>
#include <optional>
#include <string>

// Indirect communication, the side of the NF that sends (ADR-0883; TS 29.500 6.10, TS 23.501
// Annex E). An NF whose config has `scp_base_url` sends its SBI requests to that SCP:
//
//   - to an address it knows: `3gpp-Sbi-Target-apiRoot` names it (6.10.2.5; model C);
//   - to an NF whose configured address is the SCP itself: it knows none, and the discovery is
//     delegated with `3gpp-Sbi-Discovery-*` and `3gpp-Sbi-Access-Scope` (6.10.3.2; model D);
//   - a notification: with `3gpp-Sbi-Callback` (6.10.7) and the target of its URI.
//
// Without the setting every request goes to its target itself (models A and B). Always direct:
// the NRF's services, and what is no 3GPP SBI (TM Forum APIs, the northbound side of the NEF).
namespace sbi_core::http2::indirect {

struct Settings {
    std::string scp_api_root; // "https://scp.example:7791"; empty: direct communication
    std::string nf_type;      // of this NF, for the delegated discovery
};

// SBI_SCP_API_ROOT (set by nf_config::load from `scp_base_url`), or what `use_scp` got last, and
// SBI_USER_AGENT.
std::shared_ptr<const Settings> settings();
void use_scp(std::string api_root);

// `request` as it goes to the SCP; std::nullopt: it goes to its target as it is.
std::optional<ClientRequest> through_scp(const ClientRequest& request, const Settings& settings);

} // namespace sbi_core::http2::indirect
