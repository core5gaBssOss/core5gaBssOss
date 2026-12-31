#pragma once

// Policy decisions from network analytics (ADR-0885; TS 23.503 6.1.1.3, TS 23.288 6.7.5): the PCF
// subscribes at the NWDAF to ABNORMAL_BEHAVIOUR for any UE on the DNNs of the operator's
// `analytics_actions` (config/pcf.json). An action says which exception, from which level and
// confidence on, limits the session AMBR of the UE's sessions to what, and for how long.
//
// The NWDAF informs, the table decides. A limit only ever lowers what the session has, and ends by
// itself `holdSeconds` after the last report: without an NWDAF every session has its own policy.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

namespace pcf::analytics {

struct Action {
    std::string exception; // ExceptionId, TS 29.520
    std::int64_t min_level = 0;
    std::int64_t min_confidence = 0; // percent
    std::set<std::string> dnns;
    nlohmann::json max_ambr; // Ambr, TS 29.571; null: only the log and the counters
    std::chrono::seconds hold{0};
};
using Actions = std::vector<Action>;

tl::expected<Actions, std::string> parse(const nlohmann::json& config);

// TS 29.571 BitRate in bit/s; nullopt when it is none.
std::optional<double> bit_rate(const std::string& text);

// `sess_rules` with the AMBR of each rule lowered to `max_ambr` where it is higher or absent.
nlohmann::json limited(nlohmann::json sess_rules, const nlohmann::json& max_ambr);

class Service {
public:
    using Clock = std::chrono::steady_clock;
    struct Settings {
        std::string nwdaf_base_url; // empty: off
        std::string notification_uri;
        std::chrono::milliseconds resync{std::chrono::minutes(1)};
        std::chrono::milliseconds retry{std::chrono::seconds(5)};
        std::function<void()> on_limit; // each time one starts
    };
    // Sends one request to the NWDAF; adds the token.
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        sbi_core::http2::ClientRequest)>;
    using PoliciesOf =
        std::function<std::vector<std::string>(const std::string& supi, const std::string& dnn)>;
    // The session rules an SM policy has without analytics; nullopt: it has ended.
    using RulesOf = std::function<std::optional<nlohmann::json>(const std::string& sm_policy_id)>;
    // Gives them to its SMF; false: it did not take them.
    using Push =
        std::function<bool(const std::string& sm_policy_id, const nlohmann::json& sess_rules)>;

    Service(Actions actions,
            Settings settings,
            Send send,
            PoliciesOf policies_of,
            RulesOf rules_of,
            Push push);

    // Other actions from now on (ADR-1029). A limit that has started ends at its time.
    void take(Actions actions);

    // NnwdafEventsSubscriptionNotification[]. False: not for the subscription of this PCF.
    bool on_notification(const nlohmann::json& notifications);

    // The session rules with the limit there is now for this UE on this DNN.
    nlohmann::json
    apply(const std::string& supi, const std::string& dnn, nlohmann::json sess_rules);

    // The rules of an SM policy changed for another reason: the limit, if any, is set again.
    void policy_changed(const std::string& sm_policy_id,
                        const std::string& supi,
                        const std::string& dnn);

    std::uint64_t limits_started() const { return limits_started_; }

private:
    using Key = std::pair<std::string, std::string>; // SUPI, DNN
    struct Limit {
        nlohmann::json max_ambr;
        Clock::time_point until;
    };
    void run(const std::stop_token& stop);
    bool subscribe(); // new, or the present one again
    void unsubscribe();
    bool push(const std::string& sm_policy_id, const Key& key);

    std::shared_ptr<const Actions> actions() const { return actions_.load(); }

    std::atomic<std::shared_ptr<const Actions>> actions_;
    const Settings settings_;
    const std::string notif_id_;
    const Send send_;
    const PoliciesOf policies_of_;
    const RulesOf rules_of_;
    const Push push_;
    std::string subscription_; // only the worker's

    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<Key, Limit> limits_;
    bool other_actions_ = false;
    std::map<std::string, Key> to_push_; // SM policy id -> whose it is
    std::atomic<std::uint64_t> limits_started_ = 0;
    std::jthread worker_; // last: stops before the rest goes away
};

} // namespace pcf::analytics
