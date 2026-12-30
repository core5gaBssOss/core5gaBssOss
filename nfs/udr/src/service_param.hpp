#pragma once

// ADR-0998, TS 29.519 6.4.2 (ApplicationDataSubs) and the callback applicationDataChangeNotif:
// what the subscriptions to application data are told of a change of service parameter data.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

#include "influence.hpp"

namespace udr::service_param {

// `subs`: ApplicationDataSubs. The data at `res_uri` goes from `before` to `after` (std::nullopt:
// not there). Of data that is gone, or that a subscription no longer asks for, only its URI is
// told.
std::vector<influence::Notification> notifications(const std::vector<nlohmann::json>& subs,
                                                   const std::string& res_uri,
                                                   const std::optional<nlohmann::json>& before,
                                                   const std::optional<nlohmann::json>& after);

} // namespace udr::service_param
