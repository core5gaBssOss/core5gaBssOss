#include "influence.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

#include "TS26510_CommonData_grp.hpp"

namespace pcf::influence {
namespace {

using nlohmann::json;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

bool same_slice(const json& a, const json& b) {
    return a.is_object() && b.is_object() && a.value("sst", -1) == b.value("sst", -2) &&
           lower(a.value("sd", std::string{})) == lower(b.value("sd", std::string{}));
}

// The last part of the resource URI names the rule; what is not a letter, digit or '-' becomes '_'.
std::string rule_id_for(const std::string& res_uri) {
    auto id = res_uri.substr(res_uri.rfind('/') + 1);
    std::replace_if(
        id.begin(),
        id.end(),
        [](unsigned char c) { return std::isalnum(c) == 0 && c != '-'; },
        '_');
    return "influence-" + id;
}

} // namespace

tl::expected<Policies, std::string> parse(const json& config) {
    Policies out;
    const auto list = config.find("traffic_influence_policies");
    if (list == config.end()) {
        return out;
    }
    const std::string name = "traffic_influence_policies";
    if (!list->is_array()) {
        return tl::unexpected(name + " must be an array");
    }
    for (const auto& entry : *list) {
        if (!entry.is_object() || !entry.contains("dnn") || !entry.at("dnn").is_string() ||
            !entry.contains("dnais") || !entry.at("dnais").is_array() ||
            entry.at("dnais").empty() || !entry.contains("qosData")) {
            return tl::unexpected("each " + name + " entry needs dnn, dnais and qosData");
        }
        Policy p;
        p.dnn = entry.at("dnn").get<std::string>();
        const auto where = name + "[" + p.dnn + "]";
        try {
            p.dnais = entry.at("dnais").get<std::vector<std::string>>();
            p.precedence = entry.value("precedence", 50); // before the default rule of a session
            p.qos_data = entry.at("qosData");
            auto qos = p.qos_data;
            qos["qosId"] = "check";
            (void)qos.get<sbi_gen::QosData>();
            if (const auto slice = entry.find("sNssai"); slice != entry.end()) {
                (void)slice->get<sbi_gen::Snssai>();
                p.slice = *slice;
            }
            if (const auto chg = entry.find("chargingData"); chg != entry.end()) {
                p.charging = *chg;
                auto check = p.charging;
                check["chgId"] = "check";
                (void)check.get<sbi_gen::ChargingData>();
            }
        } catch (const json::exception& e) {
            return tl::unexpected(where + ": " + e.what());
        }
        if (std::any_of(out.begin(), out.end(), [&](const Policy& other) {
                return other.dnn == p.dnn && other.slice.has_value() == p.slice.has_value() &&
                       (!p.slice.has_value() || same_slice(*other.slice, *p.slice));
            })) {
            return tl::unexpected(where + " is there twice for the same slice");
        }
        out.push_back(std::move(p));
    }
    return out;
}

const Policy* policy_for(const Policies& policies, const std::string& dnn, const json& slice) {
    const Policy* any_slice = nullptr;
    for (const auto& p : policies) {
        if (p.dnn != dnn) {
            continue;
        }
        if (!p.slice.has_value()) {
            any_slice = &p;
        } else if (same_slice(*p.slice, slice)) {
            return &p;
        }
    }
    return any_slice;
}

json allowed_routes(const Policy& policy, const json& routes) {
    json out = json::array();
    if (!routes.is_array()) {
        return out;
    }
    for (const auto& route : routes) {
        if (route.is_object() &&
            std::find(policy.dnais.begin(),
                      policy.dnais.end(),
                      route.value("dnai", std::string{})) != policy.dnais.end()) {
            out.push_back(route);
        }
    }
    return out;
}

json routes_for(const json& asc_req_data, const json& component) {
    for (const auto* from : {&component, &asc_req_data}) {
        const auto req = from->find("afRoutReq");
        if (req != from->end() && req->is_object() && req->contains("routeToLocs") &&
            req->at("routeToLocs").is_array()) {
            return req->at("routeToLocs");
        }
    }
    return {};
}

std::optional<std::string> refusal(const Policy* policy, const json& asc_req_data) {
    const auto components = asc_req_data.value("medComponents", json::object());
    if (asc_req_data.contains("afRoutReq") && components.empty()) {
        return "afRoutReq without medComponents: this PCF needs flow descriptions";
    }
    for (const auto& [key, component] : components.items()) {
        if (component.value("fStatus", std::string{}) == "REMOVED") {
            continue;
        }
        for (const auto* from : {&component, &asc_req_data}) {
            const auto req = from->find("afRoutReq");
            if (req != from->end() && req->is_object() &&
                (req->contains("spVal") || req->contains("tempVals"))) {
                return "a spatial or temporal validity is not supported by this PCF";
            }
        }
        const auto routes = routes_for(asc_req_data, component);
        if (routes.is_null()) {
            continue;
        }
        if (policy == nullptr) {
            return "traffic influence is not allowed for the DNN and slice of this PDU session";
        }
        if (allowed_routes(*policy, routes).empty()) {
            return "no location of media component " + key + " is allowed";
        }
    }
    return std::nullopt;
}

std::string downlink_form(const std::string& description) {
    std::istringstream in(description);
    std::vector<std::string> tokens;
    for (std::string t; in >> t;) {
        tokens.push_back(t);
    }
    const auto from = std::find(tokens.begin(), tokens.end(), "from");
    const auto to = std::find(tokens.begin(), tokens.end(), "to");
    if (from == tokens.end() || to == tokens.end() || from - tokens.begin() < 3 || from + 1 >= to ||
        to + 1 == tokens.end()) {
        return description;
    }
    std::vector<std::string> server(from + 1, to);
    std::vector<std::string> ue(to + 1, tokens.end());
    if (tokens[1] == "in") {
        std::swap(server, ue);
        tokens[1] = "out";
    }
    if (ue.front() == "any") {
        ue.front() = "assigned";
    }
    std::string out;
    for (auto it = tokens.begin(); it != from; ++it) {
        out += *it + " ";
    }
    out += "from";
    for (const auto& t : server) {
        out += " " + t;
    }
    out += " to";
    for (const auto& t : ue) {
        out += " " + t;
    }
    return out;
}

json subscription(const Policies& policies,
                  const std::string& notification_uri,
                  const std::string& notif_id,
                  const std::string& expiry) {
    std::set<std::string> dnns;
    for (const auto& p : policies) {
        dnns.insert(p.dnn);
    }
    // TS 29.504 table 6.1.8-1: EnhancedInfluDataNotification (11), ImmediateReportPcc (31),
    // NotifCorreIdsSupport (78).
    return json{{"dnns", dnns},
                {"notificationUri", notification_uri},
                {"notifId", notif_id},
                {"expiry", expiry},
                {"immRep", true},
                {"supportedFeatures", "20000000000040000400"}};
}

bool applies(const json& data, const json& context) {
    if (data.contains("dnn") && data.at("dnn") != context.value("dnn", json())) {
        return false;
    }
    if (data.contains("snssai") &&
        !same_slice(data.at("snssai"), context.value("sliceInfo", json()))) {
        return false;
    }
    // TS 29.519 table 6.4.2.2-1 NOTE 5: "AnyUE" is every UE. A list of groups is about the UEs
    // that are in all of them (TS 29.512 4.2.6.2.20 NOTE 1).
    const auto groups = context.value("interGrpIds", json::array());
    const auto in_group = [&](const json& group) {
        return std::find(groups.begin(), groups.end(), group) != groups.end();
    };
    if (data.contains("supi")) {
        return data.at("supi") == context.value("supi", json());
    }
    if (const auto group = data.find("interGroupId"); group != data.end()) {
        return *group == "AnyUE" || in_group(*group);
    }
    if (const auto list = data.find("interGroupIdList"); list != data.end() && list->is_array()) {
        return !list->empty() && std::all_of(list->begin(), list->end(), in_group);
    }
    return false; // names no UE this PCF can find
}

tl::expected<json, std::string>
decision_for(const Policy& policy, const std::string& res_uri, const json& data) {
    // Limits of the request that this PCF cannot keep: better no rule than one that is too wide.
    for (const char* limit : {"validStartTime",
                              "validEndTime",
                              "tempValidities",
                              "nwAreaInfo",
                              "subscriberCatList",
                              "plmnId",
                              "ipv4Addr",
                              "ipv6Addr"}) {
        if (data.contains(limit)) {
            return tl::unexpected(std::string(limit) + " is not supported by this PCF");
        }
    }
    const auto filters = data.find("trafficFilters");
    if (filters == data.end() || !filters->is_array()) {
        return tl::unexpected(std::string("only traffic given by trafficFilters is supported"));
    }
    json flow_infos = json::array();
    for (const auto& flow : *filters) {
        for (const auto& description : flow.value("flowDescriptions", json::array())) {
            const json info{{"flowDescription", downlink_form(description.get<std::string>())},
                            {"flowDirection", "BIDIRECTIONAL"}};
            // The two descriptions of one flow, uplink and downlink, are one filter.
            if (std::find(flow_infos.begin(), flow_infos.end(), info) == flow_infos.end()) {
                flow_infos.push_back(info);
            }
        }
    }
    if (flow_infos.empty()) {
        return tl::unexpected(std::string("trafficFilters without a flow description"));
    }
    const auto routes = allowed_routes(policy, data.value("trafficRoutes", json::array()));
    if (routes.empty()) {
        return tl::unexpected("no location of the request is allowed for DNN " + policy.dnn);
    }
    const auto id = rule_id_for(res_uri);
    auto qos = policy.qos_data;
    qos["qosId"] = id + "-qos";
    json decision{
        {"pccRules",
         {{id,
           {{"pccRuleId", id},
            {"precedence", policy.precedence},
            {"flowInfos", flow_infos},
            {"refQosData", json::array({id + "-qos"})},
            {"refTcData", json::array({id + "-tc"})}}}}},
        {"qosDecs", {{id + "-qos", qos}}},
        {"traffContDecs", {{id + "-tc", {{"tcId", id + "-tc"}, {"routeToLocs", routes}}}}}};
    if (!policy.charging.is_null()) {
        auto chg = policy.charging;
        chg["chgId"] = id + "-chg";
        decision["pccRules"][id]["refChgData"] = json::array({id + "-chg"});
        decision["chgDecs"][id + "-chg"] = chg;
    }
    return decision;
}

std::vector<std::string> DataStore::replace_all(const json& reports) {
    std::map<std::string, json> now;
    if (reports.is_array()) {
        for (const auto& r : reports) {
            if (r.contains("resUri") && r.contains("trafficInfluData")) {
                now[r.at("resUri").get<std::string>()] = r.at("trafficInfluData");
            }
        }
    }
    const std::lock_guard lock(mutex_);
    std::vector<std::string> changed;
    for (const auto& [uri, data] : now) {
        const auto it = data_.find(uri);
        if (it == data_.end() || it->second != data) {
            changed.push_back(uri);
        }
    }
    for (const auto& [uri, data] : data_) {
        if (!now.contains(uri)) {
            changed.push_back(uri);
        }
    }
    data_ = std::move(now);
    return changed;
}

std::vector<std::string> DataStore::apply(const json& notification) {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> changed;
    for (const auto& item : notification) {
        if (!item.is_object() || !item.contains("resUri") || !item.at("resUri").is_string()) {
            continue;
        }
        const auto uri = item.at("resUri").get<std::string>();
        if (const auto data = item.find("trafficInfluData"); data != item.end()) {
            data_[uri] = *data;
        } else {
            data_.erase(uri);
        }
        changed.push_back(uri);
    }
    return changed;
}

std::map<std::string, json> DataStore::all() const {
    const std::lock_guard lock(mutex_);
    return data_;
}

std::optional<json> DataStore::get(const std::string& res_uri) const {
    const std::lock_guard lock(mutex_);
    const auto it = data_.find(res_uri);
    return it == data_.end() ? std::nullopt : std::optional(it->second);
}

} // namespace pcf::influence
