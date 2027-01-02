#pragma once

// ADR-1114: the business table udr.location_privacy as LcsPrivacyData of TS 29.503.

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace udr {

// For each subscriber: the row without a client is the defaultUnrelatedClass, and each other one an
// AfExternal. Without a row for all others, these may not.
inline std::unordered_map<std::string, nlohmann::json>
privacy_of(const std::vector<nlohmann::json>& rows) {
    using nlohmann::json;
    std::unordered_map<std::string, json> out;
    for (const auto& row : rows) {
        auto& unrelated = out[row.at("subscriber").get<std::string>()]["unrelatedClass"];
        if (!unrelated.contains("defaultUnrelatedClass")) {
            unrelated["defaultUnrelatedClass"] = {
                {"privacyCheckRelatedAction", "LOCATION_NOT_ALLOWED"}};
        }
        json one{{"privacyCheckRelatedAction", row.at("action")}};
        for (const auto& [column, name] :
             {std::pair{"valid_from", "startTime"}, {"valid_until", "endTime"}}) {
            if (const auto time = row.value(column, json()); time.is_string()) {
                one["validTimePeriod"][name] = time;
            }
        }
        if (const auto client = row.value("client", ""); client.empty()) {
            unrelated["defaultUnrelatedClass"] = std::move(one);
        } else {
            one["afId"] = client;
            unrelated["externalUnrelatedClass"]["afExternals"].push_back(std::move(one));
        }
    }
    return out;
}

} // namespace udr
