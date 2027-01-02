#pragma once

// Who takes part in the MSGin5G service (TS 23.554 V19.8.0 6.1): applications by their service ID,
// and the home of every other service ID by its domain, as the operator has set them.

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

namespace msgin5g {

// By whom a request comes: what its token and its certificate say.
struct Caller {
    std::string token_sub;
    std::set<std::string> certificate; // common name and DNS names

    bool is(const std::string& name) const;
};

struct Application {
    std::string caller;
    std::set<std::string> may_send_to; // AddressType
};

// Where the devices of a domain are: behind the gateway for SMS phones or the one for other
// devices, or at another MSGin5G server.
struct Network {
    enum class Kind { Legacy3gpp, Non3gpp, Server };
    Kind kind = Kind::Legacy3gpp;
    std::string base_url;
    std::string caller;
};

struct Directory {
    std::map<std::string, Application> applications;
    std::map<std::string, Network> networks; // by domain
    std::string broadcast_base_url;          // empty: no broadcast
    std::string broadcast_caller;

    const Network* network_of(const std::string& service_id) const;
    // Whether `caller` speaks for the sender `address` (Address of TS29538_MSGG_L3GDelivery.yaml).
    bool speaks_for(const Caller& caller, const nlohmann::json& address) const;
};

// The settings `applications`, `networks` and `broadcast_gateway`.
tl::expected<Directory, std::string> parse_directory(const nlohmann::json& config);

// "sensor-7@meters.example" -> "meters.example"
std::string domain_of(const std::string& service_id);

} // namespace msgin5g
