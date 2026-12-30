#include "service_param.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace udr::service_param {

using nlohmann::json;

namespace {

// The lists of a DataFilter and the attribute of ServiceParameterData that each is about.
constexpr std::array<std::pair<const char*, const char*>, 8> kLists{
    {{"dnns", "dnn"},
     {"snssais", "snssai"},
     {"internalGroupIds", "interGroupId"},
     {"supis", "supi"},
     {"appIds", "appId"},
     {"ueIpv4s", "ueIpv4"},
     {"ueIpv6s", "ueIpv6"},
     {"ueMacs", "ueMac"}}};

bool fits(const json& filter, const json& data) {
    if (filter.value("dataInd", "") != "SVC_PARAM" ||
        (filter.value("anyUeInd", false) && !data.value("anyUeInd", false))) {
        return false;
    }
    if (filter.contains("roamUeNetDescs")) {
        const auto& wanted = filter.at("roamUeNetDescs");
        const auto here = data.value("roamUeNetDescs", json::array());
        if (std::ranges::none_of(here, [&](const json& network) {
                return std::ranges::find(wanted, network) != wanted.end();
            })) {
            return false;
        }
    }
    return std::ranges::all_of(kLists, [&](const auto& names) {
        const auto [list, attribute] = names;
        return !filter.contains(list) ||
               (data.contains(attribute) &&
                std::ranges::find(filter.at(list), data.at(attribute)) != filter.at(list).end());
    });
}

bool wants(const json& sub, const std::optional<json>& data) {
    if (!data.has_value()) {
        return false;
    }
    const auto filters = sub.find("dataFilters");
    return filters == sub.end() ||
           std::ranges::any_of(*filters, [&](const json& filter) { return fits(filter, *data); });
}

} // namespace

std::vector<influence::Notification> notifications(const std::vector<json>& subs,
                                                   const std::string& res_uri,
                                                   const std::optional<json>& before,
                                                   const std::optional<json>& after) {
    std::vector<influence::Notification> out;
    if (before == after) {
        return out;
    }
    for (const auto& sub : subs) {
        const bool now = wants(sub, after);
        if (!now && !wants(sub, before)) {
            continue;
        }
        json change{{"resUri", res_uri}};
        if (now) {
            change["serParamData"] = *after;
        }
        if (sub.contains("notifId")) {
            change["notifId"] = sub.at("notifId");
        }
        out.push_back({sub.at("notificationUri").get<std::string>(), json::array({change})});
    }
    return out;
}

} // namespace udr::service_param
