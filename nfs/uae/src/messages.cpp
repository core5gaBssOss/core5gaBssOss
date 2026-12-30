#include "messages.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

#include "TS29257_UAE_DAASupport.hpp"
#include "TS29257_UAE_NTZManagement.hpp"
#include "ue_tracking/areas.hpp"

namespace uae::messages {

using nlohmann::json;

namespace {

Element leaf(std::string name, std::string text) {
    return {.name = std::move(name), .text = std::move(text)};
}

// Another structure, or a plain string, of TS 29.257.
std::string text_of(const json& value) {
    return value.is_string() ? value.get<std::string>() : value.dump();
}

void add(Element& to, const char* name, const json& from, const char* key) {
    if (const auto it = from.find(key); it != from.end()) {
        to.children.push_back(leaf(name, text_of(*it)));
    }
}

// contentType of the schema.
Element identity(const char* name, const std::string& id) {
    return {.name = name, .children = {leaf("uaeString", id)}};
}

Element coded(const char* name, int value) { // tCoordinateType
    return {.name = name, .children = {leaf("threebytes", std::to_string(value))}};
}

constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kSwitchings{{
    {"DIRECT_TO_NETWORK_ASSISTED_C2", "direct to network-assisted"},
    {"NETWORK_ASSISTED_TO_DIRECT_C2", "network-assisted to direct"},
    {"DIRECT_TO_UTM_NAVIGATED_C2", "direct to USS/UTM navigated"},
    {"NETWORK_ASSISTED_TO_UTM_NAVIGATED_C2", "network-assisted to USS/UTM navigated"},
    {"NETWORK_ASSISTED_TO_NETWORK_ASSISTED", "network-assisted to network-assisted"},
    {"UTM_NAVIGATED_TO_UTM_NAVIGATED", "USS/UTM navigated to USS/UTM navigated"},
}};

constexpr int kHighest = 32767; // metres, of 15 bits

std::vector<Element> areas_of(const json& policy) {
    std::vector<Element> bands;
    for (const auto& band : policy.at("freqBands")) {
        Element one{.name = "restricted-frequency-band"};
        one.children.push_back(
            leaf("rat-type", band.at("name") == "EARFCN" ? "E-UTRAN" : "NG-RAN"));
        one.children.push_back(leaf("restricted-freq-band", text_of(band.at("value"))));
        if (band.contains("restrictedTimeReqs")) {
            const auto& window = band.at("restrictedTimeReqs").at("timeWindow");
            one.children.push_back({.name = "time-periods",
                                    .children = {leaf("start-time", window.at("startTime")),
                                                 leaf("end-time", window.at("stopTime"))}});
        }
        bands.push_back(std::move(one));
    }
    const auto& altitude = policy.at("altitudeReqs");
    std::vector<Element> out;
    for (const auto& area : policy.at("ntzArea").at("geographicAreaList")) {
        Element one{.name = "geographic-area-ID"};
        for (const auto& corner : area.at("pointList")) {
            one.children.push_back(
                {.name = "polygon-point",
                 .children = {
                     coded("latitude", ue_tracking::latitude_code(corner.at("lat").get<double>())),
                     coded("longitude",
                           ue_tracking::longitude_code(corner.at("lon").get<double>()))}});
        }
        one.children.push_back(coded(
            "ceiling-altitude", altitude_code(altitude.value("ceilingLimit", 1.0 * kHighest))));
        one.children.push_back(
            coded("floor-altitude", altitude_code(altitude.value("floorLimit", 0.0))));
        one.children.insert(one.children.end(), bands.begin(), bands.end());
        out.push_back(std::move(one));
    }
    return out;
}

} // namespace

int altitude_code(double metres) {
    const int value = std::min(static_cast<int>(std::abs(metres)), kHighest);
    return metres < 0 ? value | (1 << 15) : value;
}

std::string words_of(const std::string& c2_mode) {
    return c2_mode.starts_with("DIRECT")    ? "direct"
           : c2_mode.starts_with("NETWORK") ? "network assisted"
                                            : "USS/UTM navigated";
}

std::string c2_mode_of(const std::string& words, const json& allowed) {
    for (const auto& mode : allowed) {
        if (words_of(mode.get<std::string>()) == words) {
            return mode.get<std::string>();
        }
    }
    return "";
}

std::string switching_words(const std::string& type) {
    const auto* const it =
        std::ranges::find(kSwitchings, type, [](const auto& e) { return e.first; });
    return it == kSwitchings.end() ? type : std::string(it->second);
}

Element c2_configuration(const std::string& uas, const json& data) {
    const auto list = [](const json& values, auto words) {
        std::string out;
        for (const auto& one : values) {
            const std::string word = words(one.template get<std::string>());
            if (out.find(word) == std::string::npos) {
                out += (out.empty() ? "" : ", ") + word;
            }
        }
        return out;
    };
    Element config{.name = "c2-operation-mode-management-configuration"};
    config.children = {
        leaf("c2-operation-mode-management-requirement",
             list(data.at("c2CommModeSwitchTypes"), switching_words)),
        leaf("allowed-C2-communication-modes", list(data.at("allowedC2CommModes"), words_of)),
        leaf("primary-C2-communication-modes", words_of(data.at("primaryC2CommMode")))};
    if (data.contains("secondaryC2CommMode")) {
        config.children.push_back(
            leaf("secondary-C2-communication-mode", words_of(data.at("secondaryC2CommMode"))));
    }
    // "policy-of –C2-switching" in the schema, which no XML document can have (ADR-0973). The name
    // here is that of 7.3.2 without its space and dash; the user's decision.
    config.children.push_back(leaf("policy-of-C2-switching", text_of(data.at("c2SwitchPolicies"))));
    for (const char* key : {"dualNetAssistC2Info", "dualUTMNavC2Info"}) {
        if (!data.contains(key)) {
            continue;
        }
        const auto& dual = data.at(key);
        Element links{.name = "dual-network-assisted-C2-communication-links"};
        add(links,
            "policy-of-C2-switching-in-case-of-network-assisted-C2-communication-link1",
            dual,
            "link1C2SwitchPolicies");
        add(links,
            "policy-of-C2-switching-in-case-of-network-assisted-C2-communication-link2",
            dual,
            "link2C2SwitchPolicies");
        add(links,
            "C2-service-area-for-network-assisted-C2-communication-link1",
            dual,
            "link1C2ServiceArea");
        add(links,
            "C2-service-area-for-network-assisted-C2-communication-link2",
            dual,
            "link2C2ServiceArea");
        config.children.push_back(std::move(links));
        break; // the schema has room for one
    }
    return {.name = "c2-communication-modes-configuration-info",
            .children = {identity("UAS-id", uas), std::move(config)}};
}

Element c2_switching(const std::string& server, const std::string& type) {
    return {.name = "c2-operation-mode-switching",
            .children = {identity("UAE-server-id", server),
                         leaf("C2-operation-mode-switching-requirement", switching_words(type))}};
}

Element multi_uss(const std::string& uas, const std::optional<json>& policy) {
    // Flat, as the schema has it.
    Element out{.name = "Multi-USS-configuration", .children = {leaf("UAS-id", uas)}};
    if (!policy.has_value()) {
        return out;
    }
    json rest = json::object(); // where the drone may fly
    for (const char* key : {"uasRegArea", "uasAllowedRoute"}) {
        if (policy->contains(key)) {
            rest[key] = policy->at(key);
        }
    }
    out.children.push_back(leaf("Multi-USS-policy-management-configuration", rest.dump()));
    const auto multi = policy->value("multiUssPol", json::object());
    add(out, "Allowed-USS", multi, "allowedTgtUsss");
    add(out, "Serving-USS-information", multi, "servingUssId");
    add(out, "Additional-information-for-change-of-USS", multi, "servingUssInfo");
    add(out, "Area-for-change-of-USS", multi, "ussChangeArea");
    return out;
}

Element uss_change(const std::string& uas, const json& request) {
    // USSChangeReq has no authorization token, so that element is empty; and the schema's
    // "List-of-USS-DNAI(s)" is no XML name, so the DNAIs are not sent.
    Element out{.name = "USS-change-request",
                .children = {leaf("UASS-id", request.at("requestorId")),
                             leaf("UAS-id", uas),
                             leaf("USS-change-authorization-information", ""),
                             leaf("Target-USS", request.at("targetUssId"))}};
    if (request.contains("targetUssInfo")) {
        const auto& target = request.at("targetUssInfo");
        add(out, "USS-endpoint", target, "ussEdpt");
        add(out, "USS-capabilities", target, "ussServReqs");
        add(out, "LUN-id", target, "lunId");
    }
    return out;
}

Element daa_policy(const std::string& uas, const std::optional<json>& policy) {
    Element out{.name = "DAA-support-configuration-info", .children = {leaf("UAS-id", uas)}};
    if (policy.has_value()) {
        const auto& application = policy->at("daaAppPol");
        add(out, "list-of-UAS-id", *policy, "targetUasIds");
        out.children.push_back(
            leaf("DAA-application-policy", application.value("polContainer", std::string{})));
        add(out, "DAA-triggering-thresholds", application, "daaTriggThresholds");
        add(out, "time-validity", application, "validity");
        add(out, "reporting-frequency", application, "repReqs");
    }
    return out;
}

Element daa_server_event(const std::string& uas, const json& event) {
    return {.name = "DAA-server-event-info",
            .children = {leaf("UAS-id", uas),
                         leaf("UAE-layer-detected-information", event.value("alert", "")),
                         leaf("UAS-identity", text_of(event.at("uasId"))),
                         leaf("Location-information", text_of(event.at("uasLocInfo")))}};
}

Element flight_path(const std::string& uas, const std::optional<json>& config) {
    Element out{.name = "flight-path-reporting-configuration-info",
                .children = {leaf("UAS-id", uas)}};
    if (!config.has_value()) {
        return out;
    }
    constexpr std::array<std::pair<const char*, const char*>, 2> kLinks{
        {{"paramsUuPc5", "parameters-for-Uu"}, {"paramsPc5", "parameters-for-PC5"}}};
    for (const auto& [key, name] : kLinks) {
        if (config->contains(key)) {
            const auto& from = config->at(key);
            Element to{.name = name};
            add(to, "QoS-parameter", from, "qosParams");
            add(to, "QoE-parameter", from, "qoeParams");
            add(to, "time-validity", from, "validity");
            add(to, "list-of-waypoints", from, "waypointsList");
            add(to, "geographical-area", from, "area");
            add(to, "reporting-frequency", from, "repReqs");
            out.children.push_back(std::move(to));
        }
    }
    return out;
}

std::string cannot_carry(const json& policy) {
    const auto& area = policy.at("ntzArea");
    if (!area.contains("geographicAreaList") || area.contains("ncgiList") ||
        area.contains("taiList") || area.at("geographicAreaList").empty()) {
        return "/ntzArea: a drone is told of polygons only";
    }
    for (const auto& one : area.at("geographicAreaList")) {
        if (!one.contains("pointList") || one.at("pointList").size() < 3) {
            return "/ntzArea/geographicAreaList: a drone is told of polygons only";
        }
    }
    if (policy.at("freqBands").empty()) {
        return "/freqBands: at least one is needed";
    }
    for (const auto& band : policy.at("freqBands")) {
        if (band.contains("restrictedTimeReqs") &&
            !band.at("restrictedTimeReqs").contains("timeWindow")) {
            return "/freqBands: of restrictedTimeReqs a drone is told the timeWindow only";
        }
    }
    return "";
}

Element no_transmit_zones(const std::string& uas,
                          const std::vector<json>& policies,
                          const std::string& name) {
    Element out{.name = name, .children = {leaf("UAS-id", uas)}};
    if (policies.empty()) {
        return out;
    }
    Element zones{.name = "NTZ-configuration"};
    auto reporting = json::array();
    for (const auto& policy : policies) {
        std::ranges::move(areas_of(policy), std::back_inserter(zones.children));
        json one{{"ntzPolId", policy.at("ntzPolId")}};
        for (const char* key : {"ntzEvents", "repReqs"}) {
            if (policy.contains(key)) {
                one[key] = policy.at(key);
            }
        }
        reporting.push_back(std::move(one));
    }
    zones.children.push_back(leaf("reporting-configuration", reporting.dump()));
    out.children.push_back(std::move(zones));
    return out;
}

Element
enforce_zone(const std::string& uas, const std::optional<json>& policy, const std::string& time) {
    Element out{.name = "trigger-NTZ-info", .children = {leaf("UAS-id", uas)}};
    if (policy.has_value()) { // else the zone holds for this drone no longer (6.12.2.3, note)
        Element zone{.name = "NTZ-trigger-information", .children = areas_of(*policy)};
        zone.children.push_back(leaf("time", time));
        out.children.push_back(std::move(zone));
    }
    return out;
}

Element host_dynamic_info(const std::string& subscription, const json& host, const json& uavs) {
    Element out{.name = "Notification-of-host-UAV-dynamic-info",
                .children = {leaf("subscription-ID", subscription),
                             leaf("location-of-the-host-UAV", text_of(host))}};
    for (const auto& uav : uavs) {
        out.children.push_back(
            {.name = "list-of-UAVs-info",
             .children = {leaf("nearby-UAV-ID", uav.at("nearbyUavId").at("gpsi")),
                          leaf("location-information", text_of(uav.at("nearbyUavLoc"))),
                          leaf("distance-information", text_of(uav.at("nearbyUavDist")))}});
    }
    return out;
}

Element application_message(const std::string& from, const std::string& payload) {
    return {.name = "UAV-application-message-info",
            .children = {leaf("UAV-id", from), leaf("application-payload", payload)}};
}

bool agreed(const std::string& document) {
    const auto message = read_message(document);
    if (!message.has_value()) {
        return false;
    }
    // Written so in some of the schema's types.
    for (const char* name : {"result", "acknowledgement", "acknowlegement"}) {
        const auto said = message->value(name);
        if (!said.empty()) {
            return said == "success" || said == "positive" || said == "yes";
        }
    }
    return false;
}

tl::expected<json, std::string> daa_event(const Element& message) {
    // The schema has these four in a row, the text puts the last three into the second.
    const auto* detected = message.child("UAE-layer-detected-information");
    const auto of = [&](const char* name) {
        const auto inside = detected == nullptr ? "" : detected->value(name);
        return inside.empty() ? message.value(name) : inside;
    };
    try {
        const auto who = of("UAS-identity");
        if (who.empty()) {
            return tl::make_unexpected("UAS-identity is missing");
        }
        json out{{"uasId",
                  json::accept(who) && json::parse(who).is_object()
                      ? json::parse(who)
                      : json{{"individualUasId", {{{"gpsi", who}}}}}},
                 {"uasLocInfo", json::parse(of("Location-information"))}};
        const auto alert = of("associated-alert");
        if (!alert.empty()) {
            out["alert"] = alert;
        }
        for (const auto& [name, key] :
             {std::pair{"time-of-arrival", "entryTime"}, {"time-of-departure", "exitTime"}}) {
            if (const auto time = message.value(name); !time.empty()) {
                if (!sbi_core::parse_rfc3339(time).has_value()) {
                    return tl::make_unexpected(std::string(name) + " is no time");
                }
                out[key] = time;
            }
        }
        return json(out.get<sbi_gen::DAAEvent>());
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
}

PathEvents path_events(const Element& message, const json& place, const std::string& now) {
    PathEvents out;
    const auto* report = message.child("report");
    if (report == nullptr) {
        return out;
    }
    constexpr std::array<std::pair<const char*, const char*>, 4> kEvents{
        {{"QoS-event", "QOS"},
         {"QoE-event", "QOE"},
         {"waypoint-event", "WAYPOINT"},
         {"geographical-event", "AREA"}}};
    for (const auto& [name, event] : kEvents) {
        json one{{"event", event}, {"timestamp", now}};
        if (!place.empty()) {
            one["location"] = place;
        }
        if (report->child(name) != nullptr) {
            out.uu.push_back(one);
        }
        if (report->child(std::string(name) + "-PC5") != nullptr) {
            out.pc5.push_back(one);
        }
    }
    return out;
}

tl::expected<json, std::string>
ntz_event(const Element& message, const json& place, const std::string& now) {
    try {
        const auto status = message.value("NTZ-status");
        json out{{"event",
                  status == "NTZ imminent entry" ? "IMMINENT_ENTRY"
                  : status == "NTZ exit"         ? "EXIT"
                                                 : "UNKNOWN"},
                 {"ntzTransInfo", json::parse(message.value("NTZ-transmission-information"))},
                 {"timestamp", now},
                 {"location", place}};
        if (const auto time = message.value("time"); !time.empty()) {
            if (!sbi_core::parse_rfc3339(time).has_value()) {
                return tl::make_unexpected("time is no time");
            }
            out["timestamp"] = time;
        }
        if (const auto location = message.value("location-information"); !location.empty()) {
            out["location"] = json::parse(location);
        }
        if (const auto* enforced = message.child("NTZ-enforcement-time")) {
            json times = json::object();
            for (const auto& [name, key] : {std::pair{"estimated-start-time", "estStartTime"},
                                            {"estimated-completion-time", "estEndTime"},
                                            {"actual-completion-time", "compTime"}}) {
                if (const auto time = enforced->value(name); !time.empty()) {
                    if (!sbi_core::parse_rfc3339(time).has_value()) {
                        return tl::make_unexpected(std::string(name) + " is no time");
                    }
                    times[key] = time;
                }
            }
            if (!times.empty()) {
                out["ntzEnforceInfo"] = times;
            }
        }
        const auto& transmission = out.at("ntzTransInfo");
        if (transmission.at("status") != "ON" && transmission.at("status") != "OFF" &&
            transmission.at("status") != "UNKNOWN") {
            return tl::make_unexpected("the status of NTZ-transmission-information is ON or OFF");
        }
        return json(out.get<sbi_gen::NTZEventInfo>());
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
}

} // namespace uae::messages
