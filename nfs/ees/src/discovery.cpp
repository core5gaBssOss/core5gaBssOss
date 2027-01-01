#include "discovery.hpp"

#include <algorithm>
#include <array>

namespace ees {

using nlohmann::json;

namespace {

const json& list_in(const json& object, const char* name) {
    static const json kNone = json::array();
    const auto it = object.find(name);
    return it != object.end() && it->is_array() ? *it : kNone;
}
bool has(const json& list, const json& value) {
    return std::ranges::find(list, value) != list.end();
}
bool overlap(const json& one, const json& other) {
    return std::ranges::any_of(one, [&](const json& value) { return has(other, value); });
}

// One EasCharacteristics. What it does not name does not matter.
bool has_characteristics(const json& profile, const json& wanted) {
    const auto same = [&](const char* in_filter, const char* in_profile) {
        const auto it = wanted.find(in_filter);
        return it == wanted.end() ||
               (profile.contains(in_profile) && profile.at(in_profile) == *it);
    };
    if (!same("easId", "easId") || !same("easProvId", "provId") || !same("stdEasType", "type") ||
        !same("easType", "flexEasType")) {
        return false;
    }
    if (wanted.contains("svcPermLevel") &&
        !has(list_in(profile, "permLvl"), wanted.at("svcPermLevel"))) {
        return false;
    }
    if (wanted.value("easSyncInd", false) && !profile.value("easSyncSupp", false)) {
        return false;
    }
    const auto& scenarios = list_in(wanted, "easSvcContinuity");
    return std::ranges::all_of(
               list_in(wanted, "svcFeats"),
               [&](const json& feature) { return has(list_in(profile, "easFeats"), feature); }) &&
           (scenarios.empty() || overlap(scenarios, list_in(profile, "svcContSupp")));
}

// One ACCharacteristics: the application client on the phone, and the servers it can work with.
bool serves_client(const json& profile, const json& characteristics) {
    const auto& client = characteristics.at("acProf");
    const auto& clients = list_in(profile, "acIds");
    const auto& servers = list_in(client, "eass");
    return (clients.empty() || has(clients, client.at("acId"))) &&
           (servers.empty() || std::ranges::any_of(servers, [&](const json& server) {
                const auto id = server.find("easId");
                return id != server.end() && *id == profile.at("easId");
            }));
}

// The PLMN, the tracking area and the cell of a UserLocation, as far as it has them.
struct Place {
    json plmn;
    json tai;
    json ncgi;
    json ecgi;
};
Place place_of(const json& request) {
    Place out;
    const auto location = request.value("/locInf/userLocation"_json_pointer, json::object());
    for (const char* access : {"nrLocation", "eutraLocation"}) {
        const auto part = location.value(access, json::object());
        if (out.tai.is_null()) {
            out.tai = part.value("tai", json());
        }
        out.ncgi = part.value("ncgi", out.ncgi);
        out.ecgi = part.value("ecgi", out.ecgi);
    }
    if (out.tai.is_object()) {
        out.plmn = out.tai.value("plmnId", json());
    }
    return out;
}

bool serves_place(const json& profile, const json& request) {
    const auto area = profile.value("/svcArea/topServAr"_json_pointer, json::object());
    const auto place = place_of(request);
    if (area.empty() || (place.tai.is_null() && place.ncgi.is_null() && place.ecgi.is_null())) {
        return true;
    }
    return has(list_in(area, "tais"), place.tai) || has(list_in(area, "ncgis"), place.ncgi) ||
           has(list_in(area, "ecgis"), place.ecgi) ||
           (!place.plmn.is_null() && has(list_in(area, "plmnIds"), place.plmn));
}

} // namespace

std::optional<std::string> filter_error(const json& request) {
    const auto filter = request.value("easDiscoveryFilter", json::object());
    for (const char* name : {"e2eRespTime", "expectedSvcArea"}) {
        if (filter.value("appGroupProfile", json::object()).contains(name)) {
            return std::string("easDiscoveryFilter/appGroupProfile/") + name;
        }
    }
    for (const auto& wanted : list_in(filter, "easChars")) {
        for (const char* name : {"appGrpId", "easSched", "svcArea", "easBundleInfo"}) {
            if (wanted.contains(name)) {
                return std::string("easDiscoveryFilter/easChars/") + name;
            }
        }
    }
    return std::nullopt;
}

bool fits(const json& profile, const json& request) {
    const auto status = profile.value("statusVal", profile.value("status", ""));
    if (status == "DISABLED" || !serves_place(profile, request)) {
        return false;
    }
    // "supports at least one of the ACR scenarios as indicated by EEC"
    const auto& scenarios = list_in(request, "eecSvcContinuity");
    if (!scenarios.empty() && !overlap(scenarios, list_in(profile, "svcContSupp"))) {
        return false;
    }
    const auto filter = request.value("easDiscoveryFilter", json::object());
    if (const auto group = filter.value("appGroupProfile", json());
        !group.is_null() && group.at("easId") != profile.at("easId")) {
        return false;
    }
    const auto& servers = list_in(filter, "easChars");
    const auto& clients = list_in(filter, "acChars");
    return (servers.empty() || std::ranges::any_of(servers,
                                                   [&](const json& wanted) {
                                                       return has_characteristics(profile, wanted);
                                                   })) &&
           (clients.empty() || std::ranges::any_of(clients, [&](const json& client) {
                return serves_client(profile, client);
            }));
}

} // namespace ees
