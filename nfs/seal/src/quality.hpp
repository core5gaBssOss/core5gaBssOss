#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "nef_client.hpp"
#include "ue_tracking/report_rules.hpp"
#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

using ue_tracking::Clock;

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
    bool cancel(const std::string& uri) override;

private:
    const std::string callback_;
    NefClient nef_;
};

// The unicast resources of SS_NetworkResourceAdaptation, TS 29.549 V19.9.0 7.4.1
// (TS29549_SS_NetworkResourceAdaptation.yaml): a quality for users, or for a group, whose members
// it follows.
class NetworkQuality {
public:
    using Services = std::function<std::shared_ptr<const ValServices>()>;
    struct Settings {
        std::size_t most = 0; // subscriptions
        std::chrono::seconds longest{0};
        std::chrono::milliseconds again{10000}; // after something that the core did not do
    };
    // Throws when `state` cannot be read.
    NetworkQuality(nf_config::StateMap& state,
                   Settings settings,
                   Services services,
                   const Groups& groups,
                   Qualities qualities,
                   QualityOrders& orders);

    struct Subscription {
        std::string id;
        nlohmann::json content; // UnicastSubscription
    };
    tl::expected<Subscription, Refusal> create(const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> read(const std::string& caller,
                                               const std::string& id) const;
    tl::expected<nlohmann::json, Refusal>
    replace(const std::string& caller, const std::string& id, nlohmann::json content);
    // `patch`: UnicastSubscriptionPatch.
    tl::expected<nlohmann::json, Refusal>
    change(const std::string& caller, const std::string& id, const nlohmann::json& patch);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    // The members of a group, or the users of a service, are others than before.
    void look_soon();

private:
    using Phones = std::map<std::string, std::string>; // GPSI: URI at the core
    std::optional<Refusal> check(const std::string& caller, nlohmann::json& content) const;
    // The phones that `content` is about. A user without a phone is a refusal, except in a group.
    tl::expected<std::set<std::string>, Refusal> phones_of(const std::string& caller,
                                                           const nlohmann::json& content) const;
    // All of them or none.
    tl::expected<Phones, Refusal> order(const std::set<std::string>& gpsis, const Quality& quality);
    // Cancels; what the core did not take stays.
    void cancel(Phones& phones);
    bool settle(const std::string& id, nlohmann::json kept); // true: nothing is left to do
    void settle_all(const std::stop_token& stop);

    const Settings settings_;
    const Services services_;
    const Groups& groups_;
    const Qualities qualities_;
    QualityOrders& orders_;
    // {owner, content, phones, leaving: URIs at the core that have to be cancelled, over}
    ue_tracking::Resources subscriptions_;
    std::mutex changing_; // also of orders_
    std::mutex waking_;
    std::condition_variable_any wake_;
    bool look_ = true;
    std::jthread settling_; // last: it uses the others
};

} // namespace seal
