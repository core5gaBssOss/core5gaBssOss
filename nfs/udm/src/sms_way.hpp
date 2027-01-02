#pragma once

// ADR-1106: what the UDM tells an SMS-GMSC that asks where a user is (Nudm_UECM
// SendRoutingInfoForSM): the SMSF, or instead of it the SMS router or the IP-SM-GW that takes the
// SMS for the user. TS 23.540 V19.2.0 5.1.3, 5.1.4, 5.1.6 and 5.1.9, TS 29.577 V19.4.0.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "sms_routing/sms_routing.hpp"

namespace udm {

// The setting `sms_routing`. Throws std::invalid_argument when it makes no sense.
struct SmsRouterUse {
    enum class For { Nobody, Listed, Everybody };
    For who = For::Nobody;
    std::vector<std::pair<std::string, std::string>> numbers; // MSISDN digits, first and last
    explicit SmsRouterUse(const nlohmann::json& setting);
    bool wants(const std::string& gpsi) const;
};

struct SmsNodes {
    std::optional<nlohmann::json> smsf_3gpp;     // SmsfRegistration
    std::optional<nlohmann::json> smsf_non_3gpp; // SmsfRegistration
    std::optional<nlohmann::json> ip_sm_gw;      // IpSmGwRegistration
};

enum class SmsWayError {
    Absent,     // no node has the user
    NodeFailed, // the SMS router or the IP-SM-GW did not take the routing information
};

// A RoutingInfoSmResponse. `asked_for`: the ueId of the request. With an SMS router or an IP-SM-GW
// it has neither the SUPI nor the SMSF, and never falls back to them for a user who is to have the
// router.
tl::expected<nlohmann::json, SmsWayError> sms_way(const SmsRouterUse& use,
                                                  const SmsNodes& nodes,
                                                  const std::string& asked_for,
                                                  const std::string& supi,
                                                  const sms_routing::Send& send,
                                                  sms_routing::Finder& finder);

} // namespace udm
