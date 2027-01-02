#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nf_config/kept_map.hpp"

// N43 (ADR-0917): the PCF of a UE and the PCF of its PDU session. TS 23.502 4.16.14.2, TS 29.507
// 4.2.2.2, TS 29.514 4.2.5.22, feature AMInfluence.
namespace pcf {

// Whether feature `n` is in a SupportedFeatures string (TS 29.571: n is bit n-1).
bool has_feature(const std::string& supported_features, unsigned n);
inline constexpr unsigned kAmInfluence = 10; // Npcf_AMPolicyControl, TS 29.507 5.8

// Access policy that depends on the UE's sessions: while it has one to `dnn` in `snssai`, its RFSP
// index is `rfsp`. The first of the list with a session counts, `default_rfsp` without one.
struct AccessPolicySettings {
    struct Rule {
        std::string dnn;
        nlohmann::json snssai;
        int rfsp = 0;
    };
    std::vector<Rule> rules;
    int default_rfsp = 0;
};
// Of the member `access_policies`. Throws std::invalid_argument for what cannot be used.
AccessPolicySettings parse_access_policies(const nlohmann::json& config);

// The PCF of the UE: which sessions each AM policy association has, and what follows for the AMF.
class AccessPolicies {
public:
    AccessPolicies(AccessPolicySettings settings,
                   std::string callback_root,
                   nf_config::StateMap* state = nullptr)
        : settings_(std::move(settings)), callback_root_(std::move(callback_root)),
          associations_(state) {}

    // Asks the AMF, in the PolicyAssociation, to have the sessions reported here.
    void ask_for_sessions(const std::string& association_id, nlohmann::json& association) const;
    // A PduSessionEventNotification. The new RFSP index if it changes; false: unknown association.
    struct Change {
        std::string notification_uri; // of the AMF
        int rfsp = 0;
    };
    bool session_event(const std::string& association_id,
                       const nlohmann::json& notification,
                       std::optional<Change>& change);
    // `subscribed_rfsp`: the one the AMF sent, which then stands for the default.
    void add(const std::string& association_id,
             std::string notification_uri,
             std::optional<int> subscribed_rfsp = {});
    void set_notification_uri(const std::string& association_id, std::string notification_uri);
    void remove(const std::string& association_id);

private:
    struct Association {
        std::string notification_uri;
        std::map<std::string, std::size_t> sessions; // by UE address: its rule
        int without_session = 0;
        int rfsp = 0;

        NLOHMANN_DEFINE_TYPE_INTRUSIVE(
            Association, notification_uri, sessions, without_session, rfsp)
    };
    const AccessPolicySettings settings_;
    const std::string callback_root_;
    std::mutex mutex_;
    nf_config::KeptMap<Association> associations_;
};

// The PCF of the session: what it reports of an SM policy (SmPolicyContextData), nullopt when the
// SMF named no PCF of the UE.
std::optional<sbi_core::http2::ClientRequest> session_notification(
    const nlohmann::json& context, bool established, const nlohmann::json& own_address);

// Sends notifications one after the other, away from the request that caused them. A receiver that
// gives no answer is asked twice more.
class Notifier {
public:
    using Send = std::function<bool(const sbi_core::http2::ClientRequest&)>; // false: again
    explicit Notifier(Send send);
    void post(sbi_core::http2::ClientRequest request);

private:
    void run(const std::stop_token& stop);

    static constexpr std::size_t kMaxWaiting = 100000;
    Send send_;
    std::mutex mutex_;
    std::condition_variable_any arrived_;
    std::deque<sbi_core::http2::ClientRequest> waiting_;
    std::jthread worker_;
};

} // namespace pcf
