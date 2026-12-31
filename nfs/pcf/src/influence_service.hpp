#pragma once

// ADR-0883: keeps this PCF's copy of the influence data in the UDR current and gives the SM
// policies the PCC rules that follow from it (TS 23.502 4.3.6.2 steps 4 and 5).
//
// One subscription for all of `traffic_influence_policies`, renewed every `resync` with the whole
// state in the answer: a notification that was lost, a UDR or a PCF that was away, is made good
// then at the latest.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <utility>

#include "influence.hpp"
#include "stores.hpp"

namespace pcf::influence {

class Service {
public:
    struct Settings {
        std::string udr_base_url;
        std::string notification_uri;
        std::chrono::milliseconds resync{std::chrono::minutes(5)};
        std::chrono::milliseconds retry{std::chrono::seconds(5)};
    };
    // Sends one request to the UDR; adds the token.
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        sbi_core::http2::ClientRequest)>;
    // Gives an SM policy's SMF an SmPolicyDecision with changes; false: it did not take it.
    using Push = std::function<bool(const std::string& sm_policy_id, const nlohmann::json& update)>;

    Service(Policies policies,
            Settings settings,
            SmPolicyStore& sm_policies,
            AppSessionBindings& bindings,
            Send send,
            Push push);

    // Creates the SM policy `control` ({context, policy}) with the rules of the data there is now
    // in its decision. Returns its id; `control` has the rules.
    std::string create_sm_policy(nlohmann::json& control);

    // A notification of the UDR. False: not for the subscription of this PCF (an earlier one's).
    bool on_notification(const nlohmann::json& notification);

    std::optional<Policy> policy_of(const std::string& sm_policy_id) const;

    // Other policies from now on (ADR-1029): the subscription at the UDR follows them, and the
    // sessions there are get the rules that they have under these.
    void take(Policies policies);

private:
    using Work = std::pair<std::string, std::string>; // resource URI, SM policy id
    void run(const std::stop_token& stop);
    bool subscribe(); // new, or the same one again with a later expiry
    void unsubscribe();
    bool apply(const Work& work);
    nlohmann::json rules_for(const std::string& res_uri, const nlohmann::json& context) const;

    std::shared_ptr<const Policies> policies() const;

    std::atomic<std::shared_ptr<const Policies>> policies_;
    const Settings settings_;
    const std::string notif_id_;
    SmPolicyStore& sm_policies_;
    AppSessionBindings& bindings_;
    const Send send_;
    const Push push_;
    DataStore data_;
    std::string subscription_; // only the worker's

    // Creating an SM policy and changing the data: a session has the rules in its first decision
    // or gets them pushed, never neither.
    std::mutex create_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::set<std::string> changed_uris_;
    bool other_policies_ = false;
    std::jthread worker_; // last: stops before the rest goes away
};

} // namespace pcf::influence
