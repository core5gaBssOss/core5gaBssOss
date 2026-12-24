#pragma once

// Application influence on traffic routing (ADR-0883; TS 23.501 5.6.7, TS 23.502 4.3.6, TS 29.512
// 4.2.6.2.20): an AF asks for some traffic to leave at a location (DNAI). The request reaches the
// PCF as TrafficInfluData from the UDR (any UE, a group, a SUPI) or as afRoutReq on N5 (one UE
// address), and becomes a PCC rule with the locations in its traffic control data.
//
// Whether an AF may do that for a DNN and slice, where its traffic may leave, and what QoS and
// charging it gets is the operator's setting `traffic_influence_policies` of config/pcf.json.

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

namespace pcf::influence {

struct Policy {
    std::string dnn;
    std::optional<nlohmann::json> slice; // Snssai; std::nullopt: every slice
    std::vector<std::string> dnais;      // where the traffic may leave
    int precedence = 0;
    nlohmann::json qos_data; // QosData without qosId
    nlohmann::json charging; // ChargingData without chgId; null: none
};
using Policies = std::vector<Policy>;

tl::expected<Policies, std::string> parse(const nlohmann::json& config);

// The policy for a PDU session, the one with a slice before the one without.
const Policy*
policy_for(const Policies& policies, const std::string& dnn, const nlohmann::json& slice);

// The locations of `routes` (array of RouteToLocation) the policy allows, in their order.
nlohmann::json allowed_routes(const Policy& policy, const nlohmann::json& routes);

// The locations an AF session asks for on N5 for one of its media components (afRoutReq of the
// component, else of the session); null when it does not ask.
nlohmann::json routes_for(const nlohmann::json& asc_req_data, const nlohmann::json& component);
// Why the routing requirements of an AF session cannot be met; std::nullopt when they can, or when
// there are none. `policy`: the one of its PDU session, or nullptr.
std::optional<std::string> refusal(const Policy* policy, const nlohmann::json& asc_req_data);

// `description` (RFC 6733 IPFilterRule) as N7 and N4 have it: "permit out ... from <server> to
// assigned". A rule for the uplink ("permit in") is turned round. An address of a UE stays.
std::string downlink_form(const std::string& description);

// The subscription for all of the policies at the UDR (TS 29.519 TrafficInfluSub).
nlohmann::json subscription(const Policies& policies,
                            const std::string& notification_uri,
                            const std::string& notif_id,
                            const std::string& expiry);

// Is `data` (TrafficInfluData) about the PDU session with `context` (SmPolicyContextData)?
bool applies(const nlohmann::json& data, const nlohmann::json& context);

// The PCC rule for `data`, with everything it refers to, as an SmPolicyDecision; the error says
// why this PCF does not act on the data.
tl::expected<nlohmann::json, std::string>
decision_for(const Policy& policy, const std::string& res_uri, const nlohmann::json& data);

// This PCF's copy of the influence data in the UDR.
class DataStore {
public:
    // Everything there is now (the immediate report of a subscription). Returns the resource URIs
    // whose data is new, different or gone.
    std::vector<std::string> replace_all(const nlohmann::json& reports);
    // One notification (array of TrafficInfluDataNotif). Returns the URIs that changed.
    std::vector<std::string> apply(const nlohmann::json& notification);
    std::map<std::string, nlohmann::json> all() const;
    std::optional<nlohmann::json> get(const std::string& res_uri) const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, nlohmann::json> data_; // by resUri
};

} // namespace pcf::influence
