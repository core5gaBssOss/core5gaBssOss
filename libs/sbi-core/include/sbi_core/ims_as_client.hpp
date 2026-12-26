#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sbi_core {

// ADR-0920: the event service of the IMS application servers as its two consumers see it, the HSS
// (N71) and the NEF (N92): Nimsas_ImsEE of TS 29.175 V19.7.0 6.4, TS29175_Nimsas_ImsEE.yaml, and
// where each server is and which events it detects, from its profile at the NRF (TS 23.228 AD.2.4).
class ImsAs {
public:
    struct Found {
        std::string instance;
        std::string root; // {apiRoot} of its nimsas-ee
        std::set<std::string> events;
    };
    struct Answer {
        int status = 0;
        nlohmann::json body;
        std::string location; // absolute
    };
    virtual ~ImsAs() = default;
    // Those of one NF instance, or all; nullopt: the NRF did not answer.
    virtual std::optional<std::vector<Found>> find(const std::string& instance = {}) = 0;
    virtual std::optional<Answer> subscribe(const std::string& root,
                                            const nlohmann::json& subscription) = 0;
    virtual void unsubscribe(const std::string& location) = 0;
};

class ImsAsClient : public ImsAs {
public:
    ImsAsClient(http2::TlsConfig tls, std::string nrf_base, std::string own_nf_type);
    std::optional<std::vector<Found>> find(const std::string& instance = {}) override;
    std::optional<Answer> subscribe(const std::string& root,
                                    const nlohmann::json& subscription) override;
    void unsubscribe(const std::string& location) override;

private:
    http2::Client client_;
    std::string nrf_base_;
    std::string own_nf_type_;
};

} // namespace sbi_core
