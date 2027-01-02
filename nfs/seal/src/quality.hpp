#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <string>
#include <tl/expected.hpp>

#include "nef_client.hpp"
#include "standing.hpp"

namespace seal {

// What an application server can order by name (the setting `qualities`).
struct Quality {
    std::string reference; // QosReference, one of `qos_reference_policies` of the PCF
    std::string dnn;       // or empty
    nlohmann::json snssai; // or null
};
using Qualities = std::map<std::string, Quality>;
tl::expected<Qualities, std::string> parse_qualities(const nlohmann::json& setting);

// The quality of the connection of one phone in the core.
class QualityOrders {
public:
    virtual ~QualityOrders() = default;
    virtual tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                                     const Quality& quality) = 0; // its URI
    virtual bool cancel(const std::string& uri) = 0; // true: it is gone
};

// AsSessionWithQoS of the NEF, TS 29.122 5.14.
class NefQuality : public QualityOrders {
public:
    NefQuality(const NefClient::Settings& settings,
               std::string callback,
               const sbi_core::http2::TlsConfig& tls)
        : callback_(std::move(callback)),
          nef_(settings, "3gpp-as-session-with-qos", "connection with this quality", tls) {}
    tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                             const Quality& quality) override;
    bool cancel(const std::string& uri) override { return nef_.remove(uri); }

private:
    const std::string callback_;
    NefClient nef_;
};

// The unicast resources of SS_NetworkResourceAdaptation, TS 29.549 V19.9.0 7.4.1
// (TS29549_SS_NetworkResourceAdaptation.yaml, UnicastSubscription).
class UserQuality : public StandingKind {
public:
    UserQuality(Qualities qualities, std::chrono::seconds longest, QualityOrders& orders)
        : qualities_(std::move(qualities)), longest_(longest), orders_(orders) {}
    std::optional<Refusal> check(nlohmann::json& content) const override;
    Who who(const nlohmann::json& content) const override;
    std::string service(const nlohmann::json& /*content*/) const override { return ""; }
    Clock::time_point until(const nlohmann::json& content) const override;
    bool same(const nlohmann::json& before, const nlohmann::json& after) const override;
    tl::expected<std::string, Refusal> agree(nlohmann::json& /*content*/,
                                             std::size_t /*phones*/) override {
        return ""; // each phone has its own
    }
    tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                             const nlohmann::json& content) override;
    bool cancel(const std::string& uri) override { return orders_.cancel(uri); }

    // `patch`: UnicastSubscriptionPatch.
    static nlohmann::json patched(nlohmann::json content, const nlohmann::json& patch);

private:
    const Qualities qualities_;
    const std::chrono::seconds longest_;
    QualityOrders& orders_;
};

} // namespace seal
