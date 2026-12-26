#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// N27 (ADR-0915): the NRFs of two networks. TS 29.510 5.2.2.5.3, 5.2.2.5.7, 5.2.2.7.3
// and 5.3.2.2.3, TS 33.501 13.4.1.2.2, TS 23.502 4.17.5.
//
// Out: an NF of this network names another one (target-plmn-list, targetPlmn, SubscriptionData
// plmnId). This NRF asks the NRF there and gives the NF its answer. Of the token requests it first
// checks the NF, as the other NRF cannot.
//
// In: a request that a SEPP brings. The network that it comes from is the one in
// 3gpp-Sbi-Originating-Network-Id, which our SEPP checks against its N32 context; what the request
// itself says about that is not used. Such a request may discover, subscribe and get a token, no
// more (TS 29.510 5.2.1). It sees only what has an inter-PLMN FQDN, and no IP address.
namespace nrf {

struct OtherNetwork {
    nlohmann::json plmn_id;
    std::string nrf_api_root; // its NRF, e.g. https://nrf.5gc.mnc071.mcc999.3gppnetwork.org:7777
};

struct NetworkSettings {
    std::vector<nlohmann::json> home_plmns;
    std::string sepp_base_url; // empty: straight to the other NRF
    std::vector<std::string> sepp_certificate_names;
    std::vector<OtherNetwork> partners;

    bool is_home(const nlohmann::json& plmn_id) const;
    const OtherNetwork* partner(const nlohmann::json& plmn_id) const;
};

// Throws std::invalid_argument for settings that cannot be used.
NetworkSettings parse_networks(const nlohmann::json& config);

// The profile as another network may see it; nullopt: not at all.
std::optional<nlohmann::json> profile_for_other_network(nlohmann::json profile);

// "123-45" of {"mcc": "123", "mnc": "45"} (TS 29.500 5.2.3.2.15) and back; nullopt: neither a PLMN.
std::string network_id(const nlohmann::json& plmn_id);
std::optional<nlohmann::json> plmn_of_network_id(const std::string& header);

class OtherNetworks {
public:
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::http2::ClientRequest&)>;
    using Form = std::map<std::string, std::string>;

    struct Local {
        // The reason why this NF gets no token at all; nullopt: it is who it says.
        std::function<std::optional<std::string>(const Form&, const sbi_core::http2::Request&)>
            wrong_requester;
        // A token of this NRF for an NF of `plmn_id`.
        std::function<sbi_core::http2::Response(const Form&, const nlohmann::json& plmn_id)>
            foreign_token;
        // SubscriptionData of an ID, to see whose it is.
        std::function<std::optional<nlohmann::json>(const std::string&)> subscription;
        // Keeps a search result for searchId.
        std::function<std::string(nlohmann::json)> keep_search;
    };

    OtherNetworks(NetworkSettings settings, std::string instance_id, Send send, Local local);

    // For Server::set_interceptor.
    sbi_core::http2::Response handle(const sbi_core::http2::Request& request,
                                     const std::string& route,
                                     const sbi_core::http2::Handler& handler);

    // The network of a subscription's owner, if it is not this one.
    std::optional<nlohmann::json> owner(const nlohmann::json& subscription) const;
    // To the callback URI of an NF in another network.
    void through_sepp(sbi_core::http2::ClientRequest& request) const;

private:
    using Request = sbi_core::http2::Request;
    using Response = sbi_core::http2::Response;

    bool from_sepp(const Request& request) const;
    Response from_other_network(const Request& request,
                                const nlohmann::json& plmn_id,
                                const std::string& route,
                                const sbi_core::http2::Handler& handler);
    tl::expected<sbi_core::http2::ClientResponse, Response> ask(const OtherNetwork& network,
                                                                const std::string& method,
                                                                const std::string& path,
                                                                const std::string& body = {},
                                                                const std::string& type = {});
    tl::expected<std::string, Response> token_for(const OtherNetwork& network);
    Response discover(const Request& request, const sbi_core::http2::Handler& handler);
    Response get_token(const Request& request, const Form& form);
    Response subscribe(const Request& request, nlohmann::json data);

    NetworkSettings settings_;
    std::string instance_id_;
    Send send_;
    Local local_;

    struct Token {
        std::string value;
        std::chrono::steady_clock::time_point until;
    };
    std::mutex mutex_;
    std::map<std::string, Token> tokens_; // by network ID
};

} // namespace nrf
