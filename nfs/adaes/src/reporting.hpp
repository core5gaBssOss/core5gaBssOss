#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "ue_tracking/resources.hpp"

namespace adaes {

using Clock = std::chrono::system_clock;

// When a subscription is told something: ReportingInformation (TS29523_Npcf_EventExposure.yaml),
// which all analytics of TS 29.549 V19.9.0 7.10 take as their reporting requirements.
struct Rules {
    bool at_once = false; // immRep: in the answer to the subscription
    enum class When { Change, Once, Period } when = When::Change;
    std::chrono::seconds period{0};
    std::int64_t most = 0; // notifications; 0: no end
    std::optional<Clock::time_point> until;
};
// `reporting`: null, or a ReportingInformation. The error says what cannot be used.
tl::expected<Rules, std::string> parse_rules(const nlohmann::json& reporting);

// The ReportingInformation of a subscription: TS29549_SS_ADAE_EdgeLoadAnalytics.yaml calls it
// reportReq, the other files repReq. Null: none.
nlohmann::json reporting_of(const nlohmann::json& content);

// What the server keeps of a subscription.
struct Listener {
    std::string owner; // the NF instance ID in the access token
    std::string kind;  // which analytics
    nlohmann::json content;
    std::optional<Clock::time_point> expires;
    std::optional<Clock::time_point> last; // when it was told something
    std::int64_t sent = 0;
    nlohmann::json told; // what, without its times
    bool over(Clock::time_point now) const { return expires.has_value() && *expires <= now; }
};
nlohmann::json to_json(const Listener& listener);
Listener listener_of(const nlohmann::json& stored);

// One kind of analytics.
struct Kind {
    // Its result for a subscription now; nothing: there is no data for it yet.
    std::function<std::optional<nlohmann::json>(const nlohmann::json& content)> result;
    // The notification with that result.
    std::function<nlohmann::json(const Listener& listener, const nlohmann::json& result)>
        notification;
    // The result without what differs each time, such as its period.
    std::function<nlohmann::json(nlohmann::json result)> essence;
    // The attribute of the subscription for a report in its answer. Null: the API has none, so
    // that report is the first notification.
    const char* at_once = nullptr;
};

// Whether it is told now, by its rules. `essence`: of the result of now.
bool due(const Listener& listener,
         const Rules& rules,
         const nlohmann::json& essence,
         Clock::time_point now);

class Reporting {
public:
    Reporting(ue_tracking::Resources& subscriptions,
              std::map<std::string, Kind> kinds,
              const sbi_core::http2::TlsConfig& tls);

    const Kind& kind(const std::string& name) const { return kinds_.at(name); }
    // Ends what is over and tells whoever is due, on its own thread.
    void look();
    void stop() { worker_.stop(); }

private:
    void tell();
    bool send(const std::string& uri, const nlohmann::json& body);

    ue_tracking::Resources& subscriptions_;
    const std::map<std::string, Kind> kinds_;
    sbi_core::http2::Client client_;
    std::atomic<bool> looking_ = false;
    sbi_core::BoundedWorker worker_{10}; // last: its thread uses the others
};

} // namespace adaes
