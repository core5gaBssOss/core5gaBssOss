#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "provisioning.hpp"

// The edge configuration servers of other providers with whom there is an agreement: TS 23.558
// V19.10.0 8.17.2.3 and 8.17.2.4, TS 29.558 V19.8.0 6.5 and 6.6.
namespace ecs {

struct Partner {
    std::string name; // for the log
    std::string base_url;
    std::string nrf_base;         // who gives tokens for it; empty: our own NRF
    std::string caller;           // the NF instance ID its server calls us with; empty: it may not
    std::string federation_id;    // FederationInfo; empty: none
    std::string provider;         // ecspId of the partner
    std::set<std::string> shares; // the providers whose servers it may see here; empty: all
    std::vector<nlohmann::json> networks; // PlmnIdNid where it serves phones; empty: anywhere
    std::map<std::string, std::vector<std::string>> offers; // ecspId -> easIds; empty: not known
    nlohmann::json snssai;                                  // with dnn: how a phone reaches it
    std::string dnn;
};
tl::expected<std::vector<Partner>, std::string> parse_partners(const nlohmann::json& setting);

const Partner* partner_of(const std::vector<Partner>& partners, const std::string& caller);
// "the information allowed by the federation agreement"
std::vector<Server> shared_with(const Partner& partner, std::vector<Server> servers);
// Whether it can have a server for this: by its networks and what it offers, where that is known.
bool may_serve(const Partner& partner, const Wanted& wanted);
nlohmann::json ecs_profile(const Partner& partner); // ECSProfile

// An attribute of a ServProvReq or ServProvSubsc that this server does not have, or nothing.
std::optional<std::string> partner_not_supported(const nlohmann::json& request);
Wanted wanted_by_partner(const nlohmann::json& request);
bool in_federation(const Partner& partner, const nlohmann::json& request);

// Asks them.
class Partners {
public:
    Partners(std::vector<Partner> partners,
             const std::string& nrf_base,
             const std::string& instance_id,
             const sbi_core::http2::TlsConfig& tls);
    const std::vector<Partner>& all() const { return partners_; }
    // The EDNConfigInfo of all that may serve it, one after the other.
    nlohmann::json ask(const Wanted& wanted);

private:
    const std::vector<Partner> partners_;
    sbi_core::http2::Client client_;
    std::vector<std::unique_ptr<sbi_core::OAuth2Client>> tokens_; // of each partner
};

} // namespace ecs
