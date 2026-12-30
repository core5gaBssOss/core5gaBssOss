#include "media_policy.hpp"

#include "sbi_core/ip_address.hpp"

#include <algorithm>
#include <sstream>
#include <vector>

namespace pcf::media_policy {

namespace {

// One entry of either list, by what `key` says in it.
tl::expected<void, std::string> parse_list(const nlohmann::json& config,
                                           const std::string& list,
                                           const char* key,
                                           const std::string& prefix,
                                           Templates& out) {
    const auto it = config.find(list);
    if (it == config.end()) {
        return {};
    }
    if (!it->is_array()) {
        return tl::unexpected(list + " must be an array");
    }
    for (const auto& entry : *it) {
        if (!entry.is_object() || !entry.contains(key) || !entry.at(key).is_string() ||
            !entry.contains("qosData") || !entry.at("qosData").is_object()) {
            return tl::unexpected("each " + list + " entry needs " + key + " and qosData");
        }
        Template t;
        t.precedence = entry.value("precedence", 0);
        t.flow_direction = entry.value("flowDirection", std::string("BIDIRECTIONAL"));
        t.qos_data = entry.at("qosData");
        if (const auto chg = entry.find("chargingData"); chg != entry.end() && chg->is_object()) {
            t.charging = *chg;
        }
        const auto name = entry.at(key).get<std::string>();
        if (!out.emplace(prefix + name, std::move(t)).second) {
            return tl::unexpected(list + " lists " + key + " " + name + " twice");
        }
    }
    return {};
}

constexpr const char* kReference = "qosReference "; // no MediaType has a space

} // namespace

tl::expected<Templates, std::string> parse(const nlohmann::json& config) {
    Templates out;
    if (auto done = parse_list(config, "media_component_policies", "medType", "", out); !done) {
        return tl::unexpected(done.error());
    }
    if (auto done = parse_list(config, "qos_reference_policies", "qosReference", kReference, out);
        !done) {
        return tl::unexpected(done.error());
    }
    return out;
}

std::string normalize_flow_description(const std::string& description, const std::string& ue_ip) {
    if (ue_ip.empty()) {
        return description;
    }
    // "permit out <proto> from <addr> [ports] to <addr> [ports]" (TS 29.214 / IPFilterRule).
    std::istringstream in(description);
    std::vector<std::string> tokens;
    for (std::string t; in >> t;) {
        tokens.push_back(t);
    }
    const auto from = std::find(tokens.begin(), tokens.end(), "from");
    const auto to = std::find(tokens.begin(), tokens.end(), "to");
    if (from == tokens.end() || to == tokens.end() || from + 1 >= to || to + 1 == tokens.end()) {
        return description;
    }
    std::vector<std::string> source(from + 1, to);
    std::vector<std::string> destination(to + 1, tokens.end());
    const auto is_ue = [&](const std::string& a) { return sbi_core::same_ip(a, ue_ip); };
    // "in" is the uplink (RFC 6733 4.3.1); an "out" rule from the UE is taken as written for the
    // uplink too, unless it also goes to the UE.
    const bool uplink = tokens[1] == "in" || (is_ue(source.front()) && !is_ue(destination.front()));
    if (uplink) {
        // Written for the uplink (UE -> remote): flip to the downlink form. An AF writes it as
        // "permit in" (RFC 6733 4.3.1), N7 and N4 know "permit out" only.
        std::swap(source, destination);
        std::replace(tokens.begin(), from, std::string("in"), std::string("out"));
    }
    if (!is_ue(destination.front())) {
        return description;
    }
    destination.front() = "assigned";
    std::string out;
    for (auto it = tokens.begin(); it != from; ++it) {
        out += *it + " ";
    }
    out += "from";
    for (const auto& t : source) {
        out += " " + t;
    }
    out += " to";
    for (const auto& t : destination) {
        out += " " + t;
    }
    return out;
}

tl::expected<nlohmann::json, std::string> decision_for(const Templates& templates,
                                                       const std::string& app_session_id,
                                                       const nlohmann::json& asc_req_data,
                                                       const influence::Policy* routing) {
    nlohmann::json decision = nlohmann::json::object();
    const auto components = asc_req_data.find("medComponents");
    if ((templates.empty() && routing == nullptr) || components == asc_req_data.end() ||
        !components->is_object()) {
        return decision;
    }
    const auto ue_ip = asc_req_data.value("ueIpv4", asc_req_data.value("ueIpv6", std::string{}));
    for (const auto& [key, component] : components->items()) {
        if (component.value("fStatus", std::string{}) == "REMOVED") {
            continue;
        }
        const auto med_type = component.value("medType", std::string{});
        // ADR-0997: a QoS reference that the operator has comes before the kind of media.
        const auto named =
            component.contains("qosReference")
                ? templates.find(kReference + component.at("qosReference").get<std::string>())
                : templates.end();
        const auto t = named != templates.end() ? named : templates.find(med_type);
        // ADR-0883: the component's own routing requirement, else the AF session's.
        const auto routes = influence::routes_for(asc_req_data, component);
        const bool routed = !routes.is_null() && routing != nullptr;
        if (t == templates.end() && !routed) {
            continue;
        }
        const auto rule_data =
            t != templates.end()
                ? t->second
                : Template{
                      routing->precedence, "BIDIRECTIONAL", routing->qos_data, routing->charging};
        const auto number = component.contains("medCompN")
                                ? std::to_string(component.at("medCompN").get<long long>())
                                : key;
        const auto rule_id = "af-" + app_session_id + "-" + number;
        nlohmann::json flow_infos = nlohmann::json::array();
        if (const auto subs = component.find("medSubComps");
            subs != component.end() && subs->is_object()) {
            for (const auto& [sub_key, sub] : subs->items()) {
                if (sub.value("fStatus", std::string{}) == "REMOVED") {
                    continue;
                }
                const auto descs = sub.find("fDescs");
                if (descs == sub.end() || !descs->is_array()) {
                    continue;
                }
                for (const auto& d : *descs) {
                    if (!d.is_string()) {
                        continue;
                    }
                    const nlohmann::json info{
                        {"flowDescription",
                         normalize_flow_description(d.get<std::string>(), ue_ip)},
                        {"flowDirection", rule_data.flow_direction},
                        {"packetFilterUsage", true}}; // the UE needs it for its uplink
                    // An uplink/downlink pair of one flow normalizes to one filter.
                    if (std::find(flow_infos.begin(), flow_infos.end(), info) == flow_infos.end()) {
                        flow_infos.push_back(info);
                    }
                }
            }
        }
        if (flow_infos.empty()) {
            return tl::unexpected("media component " + number + " (" + med_type +
                                  ") carries no fDescs -- no service data flow to authorize");
        }
        auto qos = rule_data.qos_data;
        qos["qosId"] = rule_id + "-qos";
        nlohmann::json rule{{"pccRuleId", rule_id},
                            {"precedence", rule_data.precedence},
                            {"flowInfos", flow_infos},
                            {"refQosData", nlohmann::json::array({rule_id + "-qos"})}};
        decision["qosDecs"][rule_id + "-qos"] = qos;
        if (!rule_data.charging.is_null()) {
            auto chg = rule_data.charging;
            chg["chgId"] = rule_id + "-chg";
            rule["refChgData"] = nlohmann::json::array({rule_id + "-chg"});
            decision["chgDecs"][rule_id + "-chg"] = chg;
        }
        if (routed) {
            const auto allowed = influence::allowed_routes(*routing, routes);
            if (allowed.empty()) {
                return tl::unexpected("media component " + number +
                                      " asks for a location that is not allowed");
            }
            rule["refTcData"] = nlohmann::json::array({rule_id + "-tc"});
            decision["traffContDecs"][rule_id + "-tc"] = {{"tcId", rule_id + "-tc"},
                                                          {"routeToLocs", allowed}};
        }
        decision["pccRules"][rule_id] = rule;
    }
    return decision;
}

std::set<int> precedences(const nlohmann::json& decision) {
    std::set<int> out;
    if (const auto rules = decision.find("pccRules");
        rules != decision.end() && rules->is_object()) {
        for (const auto& rule : *rules) {
            if (rule.is_object() && rule.contains("precedence")) {
                out.insert(rule.at("precedence").get<int>());
            }
        }
    }
    return out;
}

Change change_rules(const nlohmann::json& installed,
                    nlohmann::json wanted,
                    std::set<int> used_precedences) {
    const auto entry = [](const nlohmann::json& decision,
                          const char* map,
                          const std::string& id) -> const nlohmann::json* {
        const auto m = decision.find(map);
        if (m == decision.end() || !m->is_object()) {
            return nullptr;
        }
        const auto it = m->find(id);
        return it == m->end() ? nullptr : &*it;
    };
    if (wanted.contains("pccRules")) {
        for (auto& [id, rule] : wanted.at("pccRules").items()) {
            if (const auto* before = entry(installed, "pccRules", id); before != nullptr) {
                rule["precedence"] = before->at("precedence");
            }
            used_precedences.insert(entry(installed, "pccRules", id) != nullptr
                                        ? rule.at("precedence").get<int>()
                                        : -1);
        }
        for (auto& [id, rule] : wanted.at("pccRules").items()) {
            if (entry(installed, "pccRules", id) == nullptr) {
                int precedence = rule.at("precedence").get<int>();
                while (!used_precedences.insert(precedence).second) {
                    ++precedence;
                }
                rule["precedence"] = precedence;
            }
        }
    }
    Change change{nlohmann::json::object(), wanted};
    for (const char* map : {"pccRules", "qosDecs", "chgDecs", "traffContDecs"}) {
        if (wanted.contains(map)) {
            for (const auto& [id, value] : wanted.at(map).items()) {
                const auto* before = entry(installed, map, id);
                if (before == nullptr || *before != value) {
                    change.update[map][id] = value;
                }
            }
        }
        if (installed.contains(map)) {
            for (const auto& [id, value] : installed.at(map).items()) {
                if (entry(wanted, map, id) == nullptr) {
                    change.update[map][id] = nullptr;
                }
            }
        }
    }
    // A changed QosData or ChargingData alone still changes its rule's flow: the rule goes with it,
    // and a changed rule brings the data it refers to.
    if (wanted.contains("pccRules")) {
        for (const auto& [id, rule] : wanted.at("pccRules").items()) {
            const auto touched = [&](const char* map, const std::string& data_id) {
                return entry(change.update, map, data_id) != nullptr;
            };
            if (!touched("pccRules", id) && !touched("qosDecs", id + "-qos") &&
                !touched("chgDecs", id + "-chg") && !touched("traffContDecs", id + "-tc")) {
                continue;
            }
            change.update["pccRules"][id] = rule;
            for (const auto& [map, suffix] : {std::pair{"qosDecs", "-qos"},
                                              std::pair{"chgDecs", "-chg"},
                                              std::pair{"traffContDecs", "-tc"}}) {
                if (const auto* data = entry(wanted, map, id + suffix); data != nullptr) {
                    change.update[map][id + suffix] = *data;
                }
            }
        }
    }
    return change;
}

} // namespace pcf::media_policy
