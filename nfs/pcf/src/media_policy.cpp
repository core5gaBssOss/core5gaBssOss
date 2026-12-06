#include "media_policy.hpp"

#include <algorithm>
#include <sstream>
#include <vector>

namespace pcf::media_policy {

tl::expected<Templates, std::string> parse(const nlohmann::json& config) {
    Templates out;
    const auto it = config.find("media_component_policies");
    if (it == config.end()) {
        return out;
    }
    if (!it->is_array()) {
        return tl::unexpected(std::string("media_component_policies must be an array"));
    }
    for (const auto& entry : *it) {
        if (!entry.is_object() || !entry.contains("medType") || !entry.at("medType").is_string() ||
            !entry.contains("qosData") || !entry.at("qosData").is_object()) {
            return tl::unexpected(
                std::string("each media_component_policies entry needs medType and qosData"));
        }
        Template t;
        t.precedence = entry.value("precedence", 0);
        t.flow_direction = entry.value("flowDirection", std::string("BIDIRECTIONAL"));
        t.qos_data = entry.at("qosData");
        if (const auto chg = entry.find("chargingData"); chg != entry.end() && chg->is_object()) {
            t.charging = *chg;
        }
        const auto med_type = entry.at("medType").get<std::string>();
        if (!out.emplace(med_type, std::move(t)).second) {
            return tl::unexpected("media_component_policies lists medType " + med_type + " twice");
        }
    }
    return out;
}

std::string normalize_flow_description(const std::string& description, const std::string& ue_ipv4) {
    if (ue_ipv4.empty()) {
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
    if (source.front() == ue_ipv4) {
        // Written for the uplink (UE -> remote): flip to the downlink form.
        std::swap(source, destination);
    }
    if (destination.front() != ue_ipv4) {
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
                                                       const nlohmann::json& asc_req_data) {
    nlohmann::json decision = nlohmann::json::object();
    const auto components = asc_req_data.find("medComponents");
    if (templates.empty() || components == asc_req_data.end() || !components->is_object()) {
        return decision;
    }
    const auto ue_ipv4 = asc_req_data.value("ueIpv4", std::string{});
    for (const auto& [key, component] : components->items()) {
        const auto med_type = component.value("medType", std::string{});
        const auto t = templates.find(med_type);
        if (t == templates.end()) {
            continue;
        }
        const auto number = component.contains("medCompN")
                                ? std::to_string(component.at("medCompN").get<long long>())
                                : key;
        const auto rule_id = "af-" + app_session_id + "-" + number;
        nlohmann::json flow_infos = nlohmann::json::array();
        if (const auto subs = component.find("medSubComps");
            subs != component.end() && subs->is_object()) {
            for (const auto& [sub_key, sub] : subs->items()) {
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
                         normalize_flow_description(d.get<std::string>(), ue_ipv4)},
                        {"flowDirection", t->second.flow_direction}};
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
        auto qos = t->second.qos_data;
        qos["qosId"] = rule_id + "-qos";
        nlohmann::json rule{{"pccRuleId", rule_id},
                            {"precedence", t->second.precedence},
                            {"flowInfos", flow_infos},
                            {"refQosData", nlohmann::json::array({rule_id + "-qos"})}};
        decision["qosDecs"][rule_id + "-qos"] = qos;
        if (!t->second.charging.is_null()) {
            auto chg = t->second.charging;
            chg["chgId"] = rule_id + "-chg";
            rule["refChgData"] = nlohmann::json::array({rule_id + "-chg"});
            decision["chgDecs"][rule_id + "-chg"] = chg;
        }
        decision["pccRules"][rule_id] = rule;
    }
    return decision;
}

} // namespace pcf::media_policy
