#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nef_client.hpp"
#include "standing.hpp"

namespace seal {

// Background data at the core: first a time and a price for all, then each phone gets it.
class BackgroundOrders {
public:
    struct Offers {
        std::string uri, reference;
        nlohmann::json policies; // TransferPolicy[] of TS 29.122
    };
    virtual ~BackgroundOrders() = default;
    virtual tl::expected<Offers, Refusal>
    ask(const nlohmann::json& volume, const nlohmann::json& window, std::size_t phones) = 0;
    virtual tl::expected<void, Refusal> choose(const std::string& uri, std::int64_t policy) = 0;
    virtual tl::expected<std::string, Refusal> apply(const std::string& gpsi,
                                                     const std::string& reference) = 0; // its URI
    virtual bool cancel(const std::string& uri) = 0; // of ask() or apply(); true: it is gone
};

// ResourceManagementOfBdt (TS 29.122) and ApplyingBdtPolicy (TS 29.522) of the NEF.
class NefBackground : public BackgroundOrders {
public:
    NefBackground(const NefClient::Settings& settings, const sbi_core::http2::TlsConfig& tls)
        : asking_(settings, "3gpp-bdt", "background data policy", tls),
          applying_(settings, "3gpp-applying-bdt-policy", "background data policy", tls) {}
    tl::expected<Offers, Refusal>
    ask(const nlohmann::json& volume, const nlohmann::json& window, std::size_t phones) override;
    tl::expected<void, Refusal> choose(const std::string& uri, std::int64_t policy) override;
    tl::expected<std::string, Refusal> apply(const std::string& gpsi,
                                             const std::string& reference) override;
    bool cancel(const std::string& uri) override;

private:
    NefClient asking_, applying_;
};

// What a rating group of an offer costs (the setting `background_costs`, TS 23.434 14.3.13 NOTE 2).
using Costs = std::map<std::int64_t, std::int64_t>;
tl::expected<Costs, std::string> parse_costs(const nlohmann::json& setting);

// The best of `policies` for a PolicyGuidance (or null); null: none of them fits.
nlohmann::json
best_policy(const nlohmann::json& policies, const nlohmann::json& guidance, const Costs& costs);

// The BDT policy configurations of SS_NetworkResourceAdaptation, TS 29.549 V19.9.0 7.4.1
// (TS29549_SS_NetworkResourceAdaptation.yaml, BdtPolConfig).
class BackgroundData : public StandingKind {
public:
    BackgroundData(Costs costs, BackgroundOrders& orders)
        : costs_(std::move(costs)), orders_(orders) {}
    std::optional<Refusal> check(nlohmann::json& content) const override;
    Who who(const nlohmann::json& content) const override;
    std::string service(const nlohmann::json& content) const override;
    Clock::time_point until(const nlohmann::json& content) const override; // its time window
    bool same(const nlohmann::json& before, const nlohmann::json& after) const override;
    tl::expected<std::string, Refusal> agree(nlohmann::json& content, std::size_t phones) override;
    tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                             const nlohmann::json& content) override;
    bool cancel(const std::string& uri) override { return orders_.cancel(uri); }

private:
    const Costs costs_;
    BackgroundOrders& orders_;
};

} // namespace seal
