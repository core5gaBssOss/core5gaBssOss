#pragma once
// The decisions of the SMSF's Activate / Deactivate towards the UDM (ADR-0845). Pure: no I/O.
//
// - Which access types to register and deregister: TS 23.502 4.13.3.1 step 7a, TS 29.540 5.2.2.2.2
//   steps 2a-2c (a new access type is registered) and 5.2.2.3.3 step 2a (one no longer in the
//   context is deregistered).
// - What the SMS Management Subscription data (SmsManagementSubscriptionData,
//   TS29503_Nudm_SDM.yaml) allows: TS 29.540 5.2.2.2.2 step 2a "performs service authorization",
//   TS 23.502 4.13.3.3 steps 3-5 "checks the SMS management subscription data".
//
// Disclosed: mtSmsBarringRoaming / moSmsBarringRoaming are not applied -- the SMSF is not told
// whether the UE is roaming (the AMF sends no guamis/ueLocation at Activate, and this lab has no
// roaming SMS path). An absent attribute restricts nothing. For mtSmsSubscribed / moSmsSubscribed
// that is lenient: TS 29.503 lets them be absent only when shared data (sharedSmsMngDataIds) holds
// them, which is not resolved here, and the UDR's seeded subscribers lack moSmsSubscribed.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace smsf {

struct AccessPlan {
    std::vector<std::string> to_register;   // AccessType values new to the context
    std::vector<std::string> to_deregister; // AccessType values the context no longer has
};

// The AccessType values of a UeSmsContextData: accessType, then additionalAccessType if different.
std::vector<std::string> access_types(const nlohmann::json& ue_sms_context);

// `current` is the stored context, nullopt when there is none.
AccessPlan plan_access(const std::optional<nlohmann::json>& current,
                       const nlohmann::json& requested);

struct SmsAuthorization {
    bool mt_allowed = true;
    // The RP-Cause (TS 24.011 table 8.4 part 1) that refuses an MO SMS; nullopt = MO allowed.
    // #50 Requested facility not subscribed, #8 Operator determined barring.
    std::optional<std::uint8_t> mo_refusal_rp_cause;

    // SMS over NAS is of use to the UE in at least one direction.
    bool service_allowed() const { return mt_allowed || !mo_refusal_rp_cause.has_value(); }
};

SmsAuthorization authorize_sms(const nlohmann::json& sms_management_subscription_data);

} // namespace smsf
