#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "nef_client.hpp"
#include "standing.hpp"
#include "ue_tracking/mailbox.hpp"

namespace seal {

// The MeasurementData (TS29549_SS_NetworkResourceMonitoring.yaml) of one phone in an AnalyticsData
// or AnalyticsEventNotif of the NEF: the sum of its sessions, and the highest of their top rates.
nlohmann::json measured(const nlohmann::json& analytics);
// That of several phones: the average of averages and the highest of top rates.
nlohmann::json together(const std::vector<nlohmann::json>& phones);
std::optional<double> bits_per_second(const std::string& bit_rate); // BitRate of TS 29.571

// Who measures a phone in the core.
class MeasureOrders {
public:
    virtual ~MeasureOrders() = default;
    virtual tl::expected<std::string, Refusal> order(const std::string& gpsi) = 0; // its URI
    virtual bool cancel(const std::string& uri) = 0;         // true: it is gone
    virtual nlohmann::json ask(const std::string& gpsi) = 0; // MeasurementData, maybe empty
};

// UE_COMM and DN_PERFORMANCE of AnalyticsExposure (TS 29.522 5.6) at the NEF. The NWDAF measures a
// phone only while there is a subscription to it.
class NefMeasures : public MeasureOrders {
public:
    NefMeasures(const NefClient::Settings& settings,
                std::string callback,
                std::chrono::seconds every,
                const sbi_core::http2::TlsConfig& tls)
        : callback_(std::move(callback)), every_(every),
          nef_(settings, "3gpp-analyticsexposure", "measurement of this phone", tls) {}
    tl::expected<std::string, Refusal> order(const std::string& gpsi) override;
    bool cancel(const std::string& uri) override { return nef_.remove(uri); }
    nlohmann::json ask(const std::string& gpsi) override;

private:
    const std::string callback_;
    const std::chrono::seconds every_;
    NefClient nef_;
};

// The last that is known of each phone.
class Measures {
public:
    explicit Measures(std::chrono::seconds every);
    void note(const std::string& gpsi, const nlohmann::json& measurement, Clock::time_point now);
    nlohmann::json of(const std::string& gpsi, Clock::time_point now) const; // MeasurementData

private:
    const std::chrono::seconds fresh_;
    mutable std::mutex mutex_;
    std::map<std::pair<std::string, std::string>, std::pair<nlohmann::json, Clock::time_point>>
        known_; // by phone and attribute
};

// SS_NetworkResourceMonitoring, TS 29.549 V19.9.0 7.4.2 (MonitoringSubscription).
class Watching : public StandingKind {
public:
    Watching(std::chrono::seconds every, MeasureOrders& orders) : every_(every), orders_(orders) {}
    std::optional<Refusal> check(nlohmann::json& content) const override;
    Who who(const nlohmann::json& content) const override;
    std::string service(const nlohmann::json& /*content*/) const override { return ""; }
    Clock::time_point until(const nlohmann::json& content) const override;
    bool same(const nlohmann::json& /*before*/, const nlohmann::json& /*after*/) const override {
        return true; // at the core all are measured alike
    }
    tl::expected<std::string, Refusal> agree(nlohmann::json& /*content*/,
                                             std::size_t /*phones*/) override {
        return "";
    }
    tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                             const nlohmann::json& /*content*/) override {
        return orders_.order(gpsi);
    }
    bool cancel(const std::string& uri) override { return orders_.cancel(uri); }

private:
    const std::chrono::seconds every_;
    MeasureOrders& orders_;
};

// What one subscription has to hear now.
struct Due {
    bool report = false;
    bool last = false;    // it ends with this report
    nlohmann::json notes; // for the next time, when the report was taken
};
Due due(const nlohmann::json& content,
        const nlohmann::json& notes,
        const nlohmann::json& data, // MeasurementData of all its users
        Clock::time_point now);

// Makes the reports of the subscriptions in `standing`, which is of the kind Watching.
class Monitor {
public:
    Monitor(Standing& standing,
            Standing::Services services,
            const Groups& groups,
            const Watching& kind,
            const Measures& measures,
            MeasureOrders& orders,
            Mailbox::Deliver deliver)
        : standing_(standing), services_(std::move(services)), groups_(groups), kind_(kind),
          measures_(measures), orders_(orders), deliver_(std::move(deliver)) {}

    // ONE_TIME: the report and no subscription.
    tl::expected<nlohmann::json, Refusal> once(const std::string& caller, nlohmann::json content);
    // A MonitoringReport of what is known; null: nothing.
    nlohmann::json report(const std::string& caller, const nlohmann::json& content) const;
    // Sends what is due. Called again and again, on one thread.
    void send(Clock::time_point now);

private:
    Standing& standing_;
    const Standing::Services services_;
    const Groups& groups_;
    const Watching& kind_;
    const Measures& measures_;
    MeasureOrders& orders_;
    const Mailbox::Deliver deliver_;
    std::map<std::string, Clock::time_point> not_before_; // after a report that was not taken
};

} // namespace seal
