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

// What an NF needs to work with one of another network (ADR-0915, ADR-0916): the partners, the way
// through the SEPPs, and the token that the other network's NRF gives (TS 33.501 13.4.1.2.2).
namespace sbi_core::roaming {

// "123-45" of {"mcc": "123", "mnc": "45"} (TS 29.500 5.2.3.2.15) and back; nullopt: not a PLMN.
std::string network_id(const nlohmann::json& plmn_id);
std::optional<nlohmann::json> plmn_of_network_id(const std::string& header);

struct Partner {
    nlohmann::json plmn_id;
    std::string
        api_root; // of the NF there, e.g. https://nrf.5gc.mnc071.mcc999.3gppnetwork.org:7777
};

struct Settings {
    std::vector<nlohmann::json> home_plmns;
    std::string sepp_base_url; // empty: straight to the other network
    std::vector<std::string> sepp_certificate_names;
    std::vector<Partner> partners;

    bool is_home(const nlohmann::json& plmn_id) const;
    const Partner* partner(const nlohmann::json& plmn_id) const;

    // The network ID in a request that the SEPP brings; empty: from an NF of this network. The
    // SEPP has checked it against its N32 context. Only the SEPP is believed.
    std::string sent_by_network(const http2::Request& request) const;
    // Sends a request for a URI of another network through this network's SEPP. A request without
    // a timeout of its own gets one of 5 s.
    void through_sepp(http2::ClientRequest& request) const;
};

// `home_plmns`, `sepp_base_url`, `sepp_certificate_names` and `partner_networks`, where `api_root`
// names the member with the address; `root_needed`: every partner must have it. Throws
// std::invalid_argument for what cannot be used.
Settings
parse_settings(const nlohmann::json& config, const std::string& api_root, bool root_needed = true);

using Send =
    std::function<tl::expected<http2::ClientResponse, std::string>(const http2::ClientRequest&)>;

// Requests of an NF to the NFs of one type in the partner networks. Its own NRF gets the tokens for
// them (N27). Safe to call from several threads.
class PartnerClient {
public:
    struct Service {
        std::string token_endpoint; // of this network's NRF
        std::string nf_instance_id;
        std::string nf_type;
        std::string target_nf_type;
        std::string scope;
    };

    PartnerClient(const Settings& settings, Service service, Send send)
        : settings_(settings), service_(std::move(service)), send_(std::move(send)) {}

    // `request.url` is the path. The error says why there is no answer.
    tl::expected<http2::ClientResponse, std::string> send(const Partner& partner,
                                                          http2::ClientRequest request);
    // Whether this error of send() says that the partner cannot have got the request.
    static bool never_sent(const std::string& error);

private:
    tl::expected<std::string, std::string> token_for(const Partner& partner);

    struct Token {
        std::string value;
        std::chrono::steady_clock::time_point until;
    };
    const Settings& settings_;
    Service service_;
    Send send_;
    std::mutex mutex_;
    std::map<std::string, Token> tokens_; // by network ID
};

} // namespace sbi_core::roaming
