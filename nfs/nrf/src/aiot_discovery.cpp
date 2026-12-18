#include "aiot_discovery.hpp"

#include <algorithm>
#include <cctype>

namespace nrf {
namespace {

using json = nlohmann::json;

bool is_hex(const std::string& s, std::size_t len) {
    return s.size() == len &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool valid_area_id(const json& a) {
    if (!a.is_object() || !a.contains("plmnId") || !a.contains("aiotAreaCode")) {
        return false;
    }
    const auto& plmn = a.at("plmnId");
    if (!plmn.is_object() || !plmn.contains("mcc") || !plmn.contains("mnc") ||
        !plmn.at("mcc").is_string() || !plmn.at("mnc").is_string()) {
        return false;
    }
    if (!a.at("aiotAreaCode").is_string() || !is_hex(a.at("aiotAreaCode").get<std::string>(), 6)) {
        return false;
    }
    return !a.contains("nid") || a.at("nid").is_string();
}

bool same_area(const json& x, const json& y) {
    if (!valid_area_id(x) || !valid_area_id(y)) {
        return false;
    }
    const auto& px = x.at("plmnId");
    const auto& py = y.at("plmnId");
    if (px.at("mcc") != py.at("mcc") || px.at("mnc") != py.at("mnc")) {
        return false;
    }
    if (x.contains("nid") != y.contains("nid")) {
        return false;
    }
    if (x.contains("nid") &&
        lower(x.at("nid").get<std::string>()) != lower(y.at("nid").get<std::string>())) {
        return false;
    }
    return lower(x.at("aiotAreaCode").get<std::string>()) ==
           lower(y.at("aiotAreaCode").get<std::string>());
}

} // namespace

std::optional<json> parse_aiot_area_ids(const std::string& value, std::string& why) {
    auto parsed = json::parse(value, nullptr, false);
    if (!parsed.is_array() || parsed.empty()) {
        why = "not a non-empty JSON array";
        return std::nullopt;
    }
    for (const auto& a : parsed) {
        if (!valid_area_id(a)) {
            why = "each item must be an AiotAreaId with plmnId and a 6-hex-digit aiotAreaCode";
            return std::nullopt;
        }
    }
    return std::optional<json>{std::move(parsed)};
}

bool profile_serves_aiot_areas(const json& profile, const json& area_ids) {
    if (!profile.is_object() || !profile.contains("aiotfInfoList") ||
        !profile.at("aiotfInfoList").is_object()) {
        return false;
    }
    std::vector<json> served;
    for (const auto& [key, info] : profile.at("aiotfInfoList").items()) {
        if (info.is_object() && info.contains("aiotAreaIDList") &&
            info.at("aiotAreaIDList").is_array()) {
            for (const auto& a : info.at("aiotAreaIDList")) {
                served.push_back(a);
            }
        }
    }
    return std::all_of(area_ids.begin(), area_ids.end(), [&served](const json& wanted) {
        return std::any_of(served.begin(), served.end(), [&wanted](const json& s) {
            return same_area(wanted, s);
        });
    });
}

} // namespace nrf
