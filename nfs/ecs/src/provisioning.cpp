#include "provisioning.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace ecs {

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
void add_once(json& list, const json& value) {
    if (!value.is_null() && !has(list, value)) {
        list.push_back(value);
    }
}

json servers_of(const json& ac_profile) {
    json out = json::array();
    for (const auto& server : list_in(ac_profile, "eass")) {
        out.push_back(server.at("easId"));
    }
    return out;
}

// "Only the subscribers of the allowed PLMN(s) can consume" (table 9.1.5.2.3-1).
bool allowed_in(const json& profile, const json& eas_id, const json& plmns) {
    const auto all = profile.value("allowedMNOsInfo", json::object());
    const auto of_server = all.find(eas_id.get<std::string>());
    return of_server == all.end() || plmns.empty() || overlap(plmns, *of_server);
}

// The application servers of this EES that the application can use; nothing: it cannot use it.
std::optional<json> fits_client(const json& profile, const json& client, const Wanted& wanted) {
    const auto& scenarios = list_in(client, "acSvcContSupp");
    if (!scenarios.empty() && !overlap(scenarios, list_in(profile, "svcContSupp"))) {
        return std::nullopt;
    }
    const auto asked = servers_of(client);
    json found = json::array();
    for (const auto& id : asked) {
        if (has(list_in(profile, "easIds"), id) && allowed_in(profile, id, wanted.place.plmns)) {
            found.push_back(id);
        }
    }
    return asked.empty() || !found.empty() ? std::optional(found) : std::nullopt;
}

// "EECs in the UE that are outside the area shall not be served."
bool serves_place(const json& profile, const Place& place) {
    const auto area = profile.value("/svcArea/topServAr"_json_pointer, json::object());
    if (area.empty() || (!place.known() && place.plmns.empty())) {
        return true;
    }
    if (overlap(place.tais, list_in(area, "tais")) ||
        overlap(place.ncgis, list_in(area, "ncgis")) ||
        overlap(place.ecgis, list_in(area, "ecgis")) ||
        overlap(place.plmns, list_in(area, "plmnIds"))) {
        return true;
    }
    // With the network alone, only an area that is made of networks can be told apart.
    return !place.known() && list_in(area, "plmnIds").empty();
}

// EESInfo has the area as a LocationArea5G.
json area_of(const json& service_area) {
    json out = json::object();
    const auto cells = service_area.value("topServAr", json::object());
    for (const char* name : {"tais", "ncgis", "ecgis"}) {
        if (const auto& list = list_in(cells, name); !list.empty()) {
            out["nwAreaInfo"][name] = list;
        }
    }
    const auto places = service_area.value("geoServAr", json::object());
    if (const auto& list = list_in(places, "geoArs"); !list.empty()) {
        out["geographicAreas"] = list;
    }
    if (const auto& list = list_in(places, "civicAddrs"); !list.empty()) {
        out["civicAddresses"] = list;
    }
    return out;
}

json info_of(const json& profile, const Wanted& wanted) {
    json out{{"eesId", profile.at("eesId")},
             {"endPt", profile.at("endPt")},
             {"eecRegConf", profile.at("eecRegConf")}};
    for (const auto& [from, to] : {std::pair{"provId", "ecspInfo"},
                                   std::pair{"appLocs", "dnais"},
                                   std::pair{"svcContSupp", "eesSvcContSupp"}}) {
        if (profile.contains(from) && !profile.at(from).empty()) {
            out[to] = profile.at(from);
        }
    }
    if (const auto area = area_of(profile.value("svcArea", json::object())); !area.empty()) {
        out["svcArea"] = area;
    }
    if (const auto satellite = profile.value("/ueServingSat/satId"_json_pointer, "");
        !satellite.empty()) {
        out["satelliteId"] = satellite;
    }
    // "EAS information is limited to the EEC requested applications" (table 8.3.3.3.3-2).
    json ids = json::array();
    for (const auto& client : wanted.ac_profiles) {
        for (const auto& id : fits_client(profile, client, wanted).value_or(json::array())) {
            add_once(ids, id);
        }
    }
    const auto states = profile.value("easInstInfo", json::object());
    for (const auto& id : ids) {
        if (const auto state = states.find(id.get<std::string>()); state != states.end()) {
            out["easInstInfos"].push_back(*state);
        }
    }
    if (!ids.empty()) {
        out["easIds"] = std::move(ids);
    }
    return out;
}

} // namespace

const Edn* network_of(const json& profile, const std::vector<Edn>& edns) {
    const auto dnn = profile.value("/ednInfoSets/dnn"_json_pointer, "");
    const auto found = std::ranges::find_if(edns, [&](const Edn& edn) {
        return dnn.empty() ? overlap(edn.dnais, list_in(profile, "appLocs")) : edn.dnn == dnn;
    });
    if (found != edns.end()) {
        return &*found;
    }
    return dnn.empty() && !edns.empty() ? &edns.front() : nullptr;
}

std::optional<std::string> profile_error(const json& profile) {
    if (profile.at("eesId").get<std::string>().empty()) {
        return "eesId is empty";
    }
    if (profile.contains("provId") && profile.at("provId").get<std::string>().empty()) {
        return "provId is empty";
    }
    const auto& address = profile.at("endPt");
    int kinds = 0;
    for (const char* name : {"uri", "fqdn", "ipv4Addrs", "ipv6Addrs"}) {
        kinds += address.contains(name) ? 1 : 0;
        if (address.contains(name) && address.at(name).empty()) {
            return std::string("endPt.") + name + " is empty";
        }
    }
    if (kinds != 1) {
        return "endPt needs exactly one of uri, fqdn, ipv4Addrs and ipv6Addrs";
    }
    // The keys of these maps are among easIds.
    for (const char* name : {"easBdlInfos", "allowedMNOsInfo", "easInstInfo", "easLoadInfoList"}) {
        const auto by_server = profile.value(name, json::object());
        for (const auto& [id, unused] : by_server.items()) {
            if (!has(list_in(profile, "easIds"), id)) {
                return std::string(name) + ": " + id + " is not in easIds";
            }
        }
    }
    return std::nullopt;
}

tl::expected<std::vector<Edn>, std::string> parse_edns(const json& setting) {
    std::vector<Edn> out;
    try {
        for (const auto& one : setting) {
            for (const auto& [name, unused] : one.items()) {
                if (name != "dnn" && name != "snssai" && name != "dnais" && name != "tais" &&
                    name != "max_connections") {
                    return tl::make_unexpected(name + " is not known");
                }
            }
            Edn edn{.dnn = one.at("dnn").get<std::string>(),
                    .snssai = one.value("snssai", json()),
                    .dnais = one.value("dnais", json::array()),
                    .tais = one.value("tais", json::array()),
                    .most_connections = one.value("max_connections", std::int64_t{0})};
            // The ADAES is asked for the load of a DNN as a whole.
            if (edn.most_connections < 0 ||
                (edn.most_connections > 0 && std::ranges::any_of(out, [&](const Edn& other) {
                     return other.dnn == edn.dnn && other.most_connections > 0;
                 }))) {
                return tl::make_unexpected(edn.dnn + ": one max_connections, 0 or more");
            }
            if (edn.dnn.empty() || !edn.dnais.is_array() || !edn.tais.is_array()) {
                return tl::make_unexpected("a data network needs a dnn, and lists of dnais, tais");
            }
            if (!edn.snssai.is_null()) {
                edn.snssai.at("sst").get<int>();
            }
            for (const auto& tai : edn.tais) {
                tai.at("tac").get<std::string>();
                tai.at("plmnId").at("mcc").get<std::string>();
                tai.at("plmnId").at("mnc").get<std::string>();
            }
            out.push_back(std::move(edn));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

void add_user_location(Place& place, const json& user_location) {
    for (const char* access : {"nrLocation", "eutraLocation"}) {
        const auto part = user_location.value(access, json::object());
        const auto tai = part.value("tai", json());
        add_once(place.tais, tai);
        add_once(place.ncgis, part.value("ncgi", json()));
        add_once(place.ecgis, part.value("ecgi", json()));
        if (tai.is_object()) {
            add_once(place.plmns, tai.value("plmnId", json()));
        }
    }
}

void add_area(Place& place, const json& network_area) {
    for (const auto& tai : list_in(network_area, "tais")) {
        add_once(place.tais, tai);
        add_once(place.plmns, tai.at("plmnId"));
    }
    for (const auto& cell : list_in(network_area, "ncgis")) {
        add_once(place.ncgis, cell);
    }
    for (const auto& cell : list_in(network_area, "ecgis")) {
        add_once(place.ecgis, cell);
    }
}

std::optional<std::string> not_supported(const json& request) {
    for (const char* name : {"tunnel_Info", "eecTriggerRequest"}) {
        if (request.contains(name) && request.at(name) != json(false)) {
            return name;
        }
    }
    for (const auto& client : list_in(request, "acProfs")) {
        if (client.contains("easBundleInfos")) {
            return "acProfs/easBundleInfos";
        }
    }
    for (const auto& application : list_in(request, "appInfo")) {
        if (application.contains("appGroupProfile")) {
            return "appInfo/appGroupProfile";
        }
        if (application.at("acProf").contains("easBundleInfos")) {
            return "appInfo/acProf/easBundleInfos";
        }
    }
    return std::nullopt;
}

Wanted wanted_of(const json& request) {
    Wanted out;
    out.ac_profiles = list_in(request, "acProfs");
    for (const auto& application : list_in(request, "appInfo")) {
        out.ac_profiles.push_back(application.at("acProf"));
    }
    out.scenarios = list_in(request, "eecSvcContSupp");
    out.providers = list_in(request, "ecspIds");
    out.satellite = request.value("satelliteId", "");
    for (const auto& connection : list_in(request, "connInfo")) {
        add_once(out.place.plmns, connection.value("plmnId", json()));
    }
    return out;
}

bool serves(const json& profile, const Wanted& wanted) {
    if (!wanted.not_ees.empty() && profile.at("eesId") == wanted.not_ees) {
        return false;
    }
    if (!wanted.providers.empty() && !has(wanted.providers, profile.value("provId", json()))) {
        return false;
    }
    if (!wanted.satellite.empty() &&
        profile.value("/ueServingSat/satId"_json_pointer, "") != wanted.satellite) {
        return false;
    }
    if (!wanted.dnai.empty() && !has(list_in(profile, "appLocs"), wanted.dnai)) {
        return false;
    }
    if (!wanted.scenarios.empty() && !overlap(wanted.scenarios, list_in(profile, "svcContSupp"))) {
        return false;
    }
    return serves_place(profile, wanted.place) &&
           (wanted.ac_profiles.empty() ||
            std::ranges::any_of(wanted.ac_profiles, [&](const json& client) {
                return fits_client(profile, client, wanted).has_value();
            }));
}

json edn_configuration(const std::vector<Server>& servers,
                       const Wanted& wanted,
                       const std::vector<Edn>& edns,
                       Clock::time_point now,
                       std::chrono::seconds valid) {
    const auto is_full = [&](const json& profile) {
        const auto* edn = wanted.not_dnns.empty() ? nullptr : network_of(profile, edns);
        return edn != nullptr && wanted.not_dnns.contains(edn->dnn);
    };
    std::vector<const Server*> found;
    for (const auto& server : servers) {
        if ((!server.expires.has_value() || *server.expires > now) &&
            serves(server.profile, wanted) && !is_full(server.profile)) {
            found.push_back(&server);
        }
    }
    json preferred = json::array();
    for (const auto& client : wanted.ac_profiles) {
        for (const auto& provider : list_in(client, "prefEcsps")) {
            add_once(preferred, provider);
        }
    }
    std::ranges::sort(found, {}, [&](const Server* server) {
        return std::pair{!has(preferred, server->profile.value("provId", json())),
                         server->profile.at("eesId").get<std::string>()};
    });

    json out = json::array();
    std::map<std::string, std::size_t> where; // by DNN, the place in `out`
    std::map<std::string, Clock::time_point> until;
    for (const auto* server : found) {
        const auto* edn = network_of(server->profile, edns);
        const auto dnn =
            edn != nullptr ? edn->dnn : server->profile.value("/ednInfoSets/dnn"_json_pointer, "");
        const auto key = edn != nullptr && !edn->snssai.is_null() ? dnn + edn->snssai.dump() : dnn;
        const auto [it, is_new] = where.try_emplace(key, out.size());
        if (is_new) {
            json connection = json::object();
            if (!dnn.empty()) {
                connection["dnn"] = dnn;
            }
            if (edn != nullptr && !edn->snssai.is_null()) {
                connection["snssai"] = edn->snssai;
            }
            if (edn != nullptr && !edn->tais.empty()) {
                connection["ednTopoSrvArea"]["nwAreaInfo"]["tais"] = edn->tais;
            }
            out.push_back({{"ednConInfo", std::move(connection)}, {"eess", json::array()}});
        }
        auto& network = out.at(it->second);
        network["eess"].push_back(info_of(server->profile, wanted));
        // It is valid as long as all of it is.
        auto end = server->expires;
        if (valid.count() > 0) {
            end = std::min(end.value_or(now + valid), now + valid);
        }
        if (end.has_value()) {
            auto& last = until.try_emplace(key, *end).first->second;
            last = std::min(last, *end);
            network["lifeTime"] = sbi_core::format_rfc3339(last);
        }
    }
    return out;
}

json without_times(json configuration) {
    for (auto& network : configuration) {
        network.erase("lifeTime");
    }
    return configuration;
}

bool same_common(const json& stored, const json& wanted) {
    if (stored.at("appGroupId") != wanted.at("appGroupId") ||
        stored.at("easId") != wanted.at("easId")) {
        return false;
    }
    // "within the same EDN": only two that both say it can be in different ones.
    if (stored.contains("ednInfo") && wanted.contains("ednInfo") &&
        stored.at("ednInfo").at("dnn") != wanted.at("ednInfo").at("dnn")) {
        return false;
    }
    const auto asked = wanted.value("commEasBdlInfo", json());
    if (!asked.is_object()) {
        return true;
    }
    const auto has_bundle = stored.value("commEasBdlInfo", json::object());
    for (const char* name : {"mainEasId", "bdlId"}) {
        if (asked.contains(name) && asked.at(name) != has_bundle.value(name, json())) {
            return false;
        }
    }
    const auto all = list_in(has_bundle, "easIdsList");
    return std::ranges::all_of(list_in(asked, "easIdsList"),
                               [&](const json& one) { return has(all, one); });
}

std::optional<std::string> wrong_bundle(const json& binding) {
    const auto it = binding.find("commEasBdlInfo");
    if (it == binding.end()) {
        return std::nullopt;
    }
    if (it->contains("mainEasId") && it->contains("bdlId")) {
        return "mainEasId and bdlId exclude each other";
    }
    const auto names = list_in(*it, "easIdsList");
    for (const auto& [name, where] : it->at("easEndpoints").items()) {
        if (!has(names, name)) {
            return name + " is not in easIdsList";
        }
    }
    return std::nullopt;
}

} // namespace ecs
