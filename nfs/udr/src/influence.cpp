#include "influence.hpp"

#include "sbi_core/http2_server.hpp"

#include <algorithm>
#include <cctype>
#include <set>

namespace udr::influence {
namespace {

using nlohmann::json;

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    const auto lower = std::tolower(static_cast<unsigned char>(c));
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : 0;
}

bool same_slice(const json& a, const json& b) {
    const auto sd = [](const json& s) {
        auto text = s.value("sd", std::string{});
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return text;
    };
    return a.value("sst", -1) == b.value("sst", -2) && sd(a) == sd(b);
}

bool same_value(const json& a, const json& b) {
    return a.is_object() && b.is_object() && a.contains("sst") ? same_slice(a, b) : a == b;
}

// Table 6.2.5.3.1-1: "match one of the provided ...". A filter that is not there matches all.
bool one_of(const json& filter, const char* name, const json& data, const char* field) {
    const auto wanted = filter.find(name);
    if (wanted == filter.end() || !wanted->is_array()) {
        return true;
    }
    const auto value = data.find(field);
    return value != data.end() && std::any_of(wanted->begin(), wanted->end(), [&](const json& w) {
               return same_value(w, *value);
           });
}

bool list_matches(
    const json& filter, const char* name, const json& data, const char* field, ListRule rule) {
    const auto wanted = filter.find(name);
    if (wanted == filter.end() || !wanted->is_array()) {
        return true;
    }
    const auto value = data.find(field);
    if (value == data.end() || !value->is_array()) {
        return false;
    }
    const std::set<json> a(wanted->begin(), wanted->end());
    const std::set<json> b(value->begin(), value->end());
    return rule == ListRule::Same ? a == b : std::includes(b.begin(), b.end(), a.begin(), a.end());
}

bool equal_if_given(const json& filter, const char* name, const json& data) {
    const auto wanted = filter.find(name);
    return wanted == filter.end() || (data.contains(name) && data.at(name) == *wanted);
}

// TS 29.519 table 6.4.2.2-1 NOTE 3: a deletion for a subscriber without
// EnhancedInfluDataNotification names only the UE or group and the traffic.
json legacy_deletion(const json& data) {
    json out = json::object();
    for (const char* field : {"supi",
                              "interGroupId",
                              "afAppId",
                              "trafficFilters",
                              "ethTrafficFilters",
                              "trafficDataSets"}) {
        if (const auto it = data.find(field); it != data.end()) {
            out[field] = *it;
        }
    }
    return out;
}

} // namespace

bool has_feature(const std::string& supported_features, unsigned feature) {
    const std::size_t from_end = (feature - 1) / 4;
    return from_end < supported_features.size() &&
           ((hex_value(supported_features[supported_features.size() - 1 - from_end]) >>
             ((feature - 1) % 4)) &
            1) != 0;
}

std::string common_features(const std::string& requested) {
    std::string out(requested.size(), '0');
    for (const auto feature :
         {kEnhancedInfluDataNotification, kImmediateReportPcc, kNotifCorreIdsSupport}) {
        if (has_feature(requested, feature)) {
            auto& digit = out[out.size() - 1 - (feature - 1) / 4];
            digit = "0123456789ABCDEF"[hex_value(digit) | (1 << ((feature - 1) % 4))];
        }
    }
    return out;
}

tl::expected<json, std::string>
filter_of_query(const std::multimap<std::string, std::string>& query) {
    json filter = json::object();
    const auto list = [&](const char* parameter, const char* attribute) {
        if (const auto it = query.find(parameter); it != query.end() && !it->second.empty()) {
            filter[attribute] = sbi_core::http2::split_form_array(it->second);
        }
    };
    list("dnns", "dnns");
    list("internal-Group-Ids", "internalGroupIds");
    list("internal-group-ids-Add", "internalGroupIdsAdd");
    list("subscriber-categories", "subscriberCatList");
    list("supis", "supis");
    if (const auto it = query.find("snssais"); it != query.end()) {
        const auto slices = json::parse(it->second, nullptr, false);
        if (!slices.is_array() || slices.empty() ||
            !std::all_of(slices.begin(), slices.end(), [](const json& s) {
                return s.is_object() && s.contains("sst") && s.at("sst").is_number_integer() &&
                       (!s.contains("sd") || s.at("sd").is_string());
            })) {
            return tl::unexpected(std::string("snssais"));
        }
        filter["snssais"] = slices;
    }
    return filter;
}

bool matches(const json& filter, const json& data, ListRule lists) {
    return one_of(filter, "dnns", data, "dnn") && one_of(filter, "snssais", data, "snssai") &&
           one_of(filter, "supis", data, "supi") &&
           one_of(filter, "internalGroupIds", data, "interGroupId") &&
           list_matches(filter, "internalGroupIdsAdd", data, "interGroupIdList", lists) &&
           list_matches(filter, "subscriberCatList", data, "subscriberCatList", lists) &&
           equal_if_given(filter, "plmnId", data) && equal_if_given(filter, "ipv4Addr", data) &&
           equal_if_given(filter, "ipv6Addr", data);
}

json immediate_reports(const json& sub, const std::vector<std::pair<std::string, json>>& rows) {
    json out = json::array();
    if (!sub.value("immRep", false) ||
        !has_feature(sub.value("supportedFeatures", std::string{}), kImmediateReportPcc)) {
        return out;
    }
    for (const auto& [uri, data] : rows) {
        if (matches(sub, data, ListRule::Same)) {
            out.push_back({{"resUri", uri}, {"trafficInfluData", data}});
        }
    }
    return out;
}

std::vector<Notification> notifications(const std::vector<json>& subs,
                                        const std::string& res_uri,
                                        const std::optional<json>& before,
                                        const std::optional<json>& after) {
    std::vector<Notification> out;
    if (before == after) {
        return out;
    }
    for (const auto& sub : subs) {
        const bool now = after.has_value() && matches(sub, *after, ListRule::Same);
        const bool then = before.has_value() && matches(sub, *before, ListRule::Same);
        const auto uri = sub.value("notificationUri", std::string{});
        if ((!now && !then) || uri.empty()) {
            continue;
        }
        const auto features = sub.value("supportedFeatures", std::string{});
        json item;
        if (has_feature(features, kEnhancedInfluDataNotification)) {
            item["resUri"] = res_uri; // "For notifying deletion, only resUri shall be provided"
            if (now) {
                item["trafficInfluData"] = *after;
            }
            if (has_feature(features, kNotifCorreIdsSupport) && sub.contains("notifId")) {
                item["notifId"] = sub.at("notifId");
            }
        } else {
            item = now ? *after : legacy_deletion(*before);
        }
        out.push_back({uri, json::array({std::move(item)})});
    }
    return out;
}

} // namespace udr::influence
