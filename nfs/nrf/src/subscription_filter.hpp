#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

#include "discovery_authz.hpp"

// Which subscriber gets which NFStatusNotify (TS 29.510 5.2.2.5, 5.2.2.6.2, 6.1.6.2.16,
// 6.1.6.2.17, 6.1.6.2.35; TS29510_Nnrf_NFManagement.yaml SubscriptionData, SubscrCond,
// NotifCondition, NotificationData). Pure functions, private to nfs/nrf (ADR-0868).
namespace nrf {

struct SubscriptionProblem {
    int status; // 400: not a SubscrCond / NotifCondition of the YAML; 501: not implemented here
    std::string detail;
    std::string pointer; // JSON Pointer into SubscriptionData
};

// Checked when the subscription is made, so that a filter this NRF cannot apply is refused rather
// than ignored.
std::optional<SubscriptionProblem> subscription_problem(const nlohmann::json& subscription_data);

// Whether `profile` belongs to the set `subscr_cond` describes.
bool condition_matches(const nlohmann::json& subscr_cond, const nlohmann::json& profile);

// The requester the NF profiles' allowed* attributes are checked against, from reqNfType,
// reqNfFqdn, reqPlmnList and reqSnssais.
DiscoveryRequester subscription_requester(const nlohmann::json& subscription_data);

// The NotificationData for this subscriber, or nullopt when it must get none. `before` is absent
// for a new NF, `after` for a removed one.
std::optional<nlohmann::json> notification_for(const nlohmann::json& subscription_data,
                                               const std::string& nf_instance_uri,
                                               const std::optional<nlohmann::json>& before,
                                               const std::optional<nlohmann::json>& after);

} // namespace nrf
