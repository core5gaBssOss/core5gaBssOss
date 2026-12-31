#pragma once

// ADR-1044: any parameter of an SBI operation can decide a price, also at an NF that charges
// nothing. The setting `told_parameters` names the operation and the parameter; the server tells
// the CHF its value as a fact (ADR-1003) about a customer, a slice or the network:
//
//   {"chf_base_url": "https://127.0.0.1:7784",
//    "rules": [{"operation": "POST /nudm-sdm/v2/{supi}/sdm-subscriptions",
//               "parameter": "request:/nfInstanceId", "subject": "path:supi", "fact": "asked-by"}]}
//
// A parameter is `request:` or `response:` and a JSON pointer (RFC 6901) into that body, or
// `path:`, `query:` or `header:` and a name.
//
// ADR-1046: a function with a protocol that is not HTTP tells the parameters of its messages in the
// same way. The operation is then the protocol and the message, "NGAP InitialUEMessage", the
// parameter is `message:` and a JSON pointer, and the subject `ue` is the customer it is about.

#include "sbi_core/charging_facts.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sbi_core {

struct ToldParameter {
    std::string method; // "POST"
    std::string route;  // the path pattern of the operation, as given to Server::add_route
    std::string parameter;
    std::string subject; // like a parameter, or a name such as "network"
    std::string fact;
    std::optional<std::chrono::minutes> forget_after;
    // The CHF knows it before the operation is carried out, for a price of what this operation
    // starts. Not for a parameter of the response.
    bool first = false;
};

// Throws std::runtime_error with the reason.
std::vector<ToldParameter> parse_told_parameters(const nlohmann::json& setting);

// The value of `source` in this operation; null: it is not there. An S-NSSAI becomes the name of
// its slice, "slice-<sst>-<sd>"; any other object or list has no value of its own.
nlohmann::json parameter_of(const std::string& source,
                            const http2::Request& request,
                            const nlohmann::json& request_body,
                            const nlohmann::json& response_body);

// A protocol whose messages the function itself gives to ToldParameters::tell_message.
struct ToldProtocol {
    std::string name; // "NGAP"
    // Why there is no such message or parameter (a JSON pointer), or nothing.
    std::function<std::optional<std::string>(const std::string& message,
                                             const std::string& pointer)>
        unknown;
};

class ToldParameters {
public:
    // Null without rules. Throws for a setting that cannot work.
    static std::shared_ptr<ToldParameters>
    make(const nlohmann::json& setting,
         const std::string& nrf_base,
         const std::string& nf_instance_id, // as registered at the NRF, which gives it the token
         const http2::TlsConfig& tls);

    ToldParameters(std::vector<ToldParameter> rules, std::unique_ptr<ChargingFacts> facts);

    // Carries out the operation, and tells what the rules name: nothing if it is refused, except
    // what is told first.
    http2::Response serve(const http2::Request& request,
                          const std::string& route,
                          const http2::Handler& handler) const;
    const std::vector<ToldParameter>& rules() const { return rules_; }

    // Whether a rule needs this message, which is then worth being made JSON.
    bool wants(const std::string& protocol) const; // any of its messages
    bool wants(const std::string& protocol, const std::string& message) const;
    // `ue`: the customer (SUPI); empty: not known, and a rule about `ue` says nothing.
    void tell_message(const std::string& protocol,
                      const std::string& message,
                      const nlohmann::json& content,
                      const std::string& ue) const;

private:
    void tell(const ToldParameter& rule, const nlohmann::json& subject, nlohmann::json value) const;

    const std::vector<ToldParameter> rules_;
    const std::unique_ptr<ChargingFacts> facts_;
};

} // namespace sbi_core
