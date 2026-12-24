#pragma once

// Traffic influence data in the UDR (ADR-0883): which Individual Influence Data a query or a
// subscription is about, and what the subscriber is told about a change of it.
// TS 29.519 6.2.5.3.1 (query), 6.4.2.4 (TrafficInfluSub), 6.3.3 (Influence Data Update
// Notification); TS 23.502 4.3.6.2 steps 3 and 4.

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

namespace udr::influence {

// Optional features of TS 29.504 table 6.1.8-1 this UDR has for the Influence Data resources.
inline constexpr unsigned kEnhancedInfluDataNotification = 11;
inline constexpr unsigned kImmediateReportPcc = 31;
inline constexpr unsigned kNotifCorreIdsSupport = 78;

bool has_feature(const std::string& supported_features, unsigned feature);
// The ones of `requested` that this UDR has too (TS 29.500 6.6.2).
std::string common_features(const std::string& requested);

// The query of GET .../influenceData as a TrafficInfluSub with the same filters. An error is the
// name of a parameter whose value is not what the YAML says.
tl::expected<nlohmann::json, std::string>
filter_of_query(const std::multimap<std::string, std::string>& query);

enum class ListRule {
    Same,    // a subscription's group and category lists are the data's (6.4.2.4 NOTE 4 and 6)
    Includes // a query's are among the data's (table 6.2.5.3.1-1)
};

// Does the Individual Influence Data `data` match the filters of `filter` (a TrafficInfluSub)?
// Every filter that is there must match; one of its values is enough.
bool matches(const nlohmann::json& filter, const nlohmann::json& data, ListRule lists);

// The entries a new subscription gets at once (attribute immReports); empty unless it asked for
// them with immRep and both sides have the feature. `rows`: resource URI and data.
nlohmann::json immediate_reports(const nlohmann::json& sub,
                                 const std::vector<std::pair<std::string, nlohmann::json>>& rows);

struct Notification {
    std::string uri;
    nlohmann::json body; // array(TrafficInfluData or TrafficInfluDataNotif)
};
// What the subscriptions `subs` are told when the data at `res_uri` goes from `before` to `after`
// (std::nullopt: not there). A subscription the data no longer matches is told that it is gone.
std::vector<Notification> notifications(const std::vector<nlohmann::json>& subs,
                                        const std::string& res_uri,
                                        const std::optional<nlohmann::json>& before,
                                        const std::optional<nlohmann::json>& after);

} // namespace udr::influence
