#pragma once

// ADR-0913: phones find the nearest edge application server (TS 23.548 6.2.3.2.2), the part of the
// SMF: which sites there are, the DNS rules the EASDF gets for a session (TS 29.556, N88), and the
// PCC rule with which the traffic of a site leaves there. The EAS Deployment Information is
// "preconfigured in the SMF"; reading it from the NEF is not built.

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace smf::edge {

using Ipv4 = std::array<std::uint8_t, 4>;

struct Prefix {
    Ipv4 first{};
    Ipv4 last{};
    std::string text; // as in the settings
};

struct Site {
    std::string dnai;
    std::vector<std::string> domains;         // these and all names below them
    std::vector<Prefix> servers;              // where its application servers are
    std::vector<std::string> dns_servers;     // option B: its own DNS servers
    std::optional<std::string> client_subnet; // option A: what other DNS servers hear, "a.b.c.d/n"
    std::int64_t rating_group = 0;            // its traffic is counted by itself
    int five_qi = 9;
    int priority_level = 9; // ARP
};

struct Settings {
    std::map<std::string, std::vector<Ipv4>> dns; // for phones, by DNN
    std::string easdf_base_url;                   // empty: no EASDF
    std::vector<std::string> dnns;                // whose sessions use it
    std::vector<Site> sites;                      // the first that has a name is the one

    [[nodiscard]] bool used_for(const std::string& dnn) const;
    [[nodiscard]] const Site* site_of(const Ipv4& server) const;
    [[nodiscard]] const Site* site(const std::string& dnai) const;
};

// config/smf.json "dns" and "edge_discovery". Throws std::invalid_argument, also for a site without
// a rating group: its traffic would leave without being paid for.
Settings parse_settings(const nlohmann::json& smf_config);

// The DnsContextCreateData for a session that can use these sites.
nlohmann::json dns_context(const std::string& ue_ipv4,
                           const std::string& dnn,
                           const nlohmann::json& snssai,
                           const std::string& notify_uri,
                           const std::vector<const Site*>& sites);

// The JSON Patch after which answers with servers of the site go to the phone at once; those that
// the EASDF holds, too (TS 29.556 5.2.3.4.1).
nlohmann::json let_through(const Site& site);

// The sites whose servers are in the answers of a DnsContextNotification.
std::vector<const Site*> sites_in(const Settings& settings, const nlohmann::json& notification);

// ADR-0924. TS 29.502 LocalOffloadingMgtInfoToIsmf: what an I-SMF may let leave near the UE, or
// null when this SMF has no sites for the DNN.
nlohmann::json offloading_allowed(const Settings& settings, const std::string& dnn);
// Whether that has all servers of the site.
bool allows(const nlohmann::json& offloading, const Site& site);
// The JSON Patch that completes a DNS context made for the address 0.0.0.0 (TS 29.556 5.2.2.3).
nlohmann::json complete(const nlohmann::json& dns_context);

// The part of an SmPolicyDecision with the one rule for the traffic to a site. `charged` is false
// only when the operator switched charging off: an online flow without a grant stays closed
// (ADR-0830).
std::string rule_id(const Site& site);
nlohmann::json policy_for(const Site& site, bool charged);

} // namespace smf::edge
