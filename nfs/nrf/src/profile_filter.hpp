#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <optional>
#include <string>
#include <utility>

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

// What an NF must serve to be discovered (TS 29.510 table 6.2.3.2.3.1-1, ADR-0869).
struct ServedQuery {
    nlohmann::json snssais; // `snssais`, an array, or null
    nlohmann::json tai;     // `tai`, or null
    std::string dnn;        // `dnn`, or empty
    nlohmann::json guami;   // `guami`, for an AMF (ADR-0903), or null
    // ADR-0933: `amf-region-id` and `amf-set-id`, for an AMF, or empty.
    std::string amf_region_id;
    std::string amf_set_id;
    // ADR-0977: what a PCF must have in its pcfInfo, by the names there: `v2xSupportInd` and the
    // like with their value, `v2xCapability` and the like with the capabilities asked for.
    nlohmann::json pcf_info = nlohmann::json::object();
};

// The query parameters of pcf_info (TS 29.510 table 6.2.3.2.3.1-1): the name in the query, the one
// in the pcfInfo.
inline constexpr std::array<std::pair<const char*, const char*>, 3> kPcfSupport{
    {{"v2x-support-ind", "v2xSupportInd"},
     {"a2x-support-ind", "a2xSupportInd"},
     {"prose-support-ind", "proseSupportInd"}}};
inline constexpr std::array<std::pair<const char*, const char*>, 3> kPcfCapabilities{
    {{"v2x-capability", "v2xCapability"},
     {"a2x-capability", "a2xCapability"},
     {"prose-capability", "proseCapability"}}};

// The profile with its sNssais reduced to those asked for, or nullopt when it does not serve what
// is asked. An SMF or UPF must have the slice and the DNN in the same item of its smfInfo or
// upfInfo; one without that information serves any (NOTE 12). A PCF or BSF is checked against its
// dnnList. Other NF types are not filtered on the DNN. An Operator Identifier in a profile's DNN
// is not interpreted.
std::optional<nlohmann::json> profile_serving(const nlohmann::json& profile,
                                              const ServedQuery& query);

} // namespace nrf
