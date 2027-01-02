#include "qos_flows.hpp"

#include <algorithm>

#include "mbs_policy/decision.hpp"

namespace mbsmf {

using nlohmann::json;
namespace bc = ngap::broadcast;

bc::QosFlow flow_of(const json& qos) {
    bc::QosFlow flow{.five_qi = static_cast<std::uint8_t>(qos.value("5qi", 9))};
    if (qos.contains("arp")) {
        const auto& arp = qos.at("arp");
        flow.priority = static_cast<std::uint8_t>(arp.at("priorityLevel").get<int>());
        flow.may_preempt = arp.at("preemptCap") == "MAY_PREEMPT";
        flow.preemptable = arp.at("preemptVuln") == "PREEMPTABLE";
    }
    if (qos.contains("gbrDl")) {
        flow.guaranteed = mbs_policy::bits_per_second(qos.at("gbrDl")).value_or(0);
        flow.most = qos.contains("mbrDl") ? mbs_policy::bits_per_second(qos.at("mbrDl")).value_or(0)
                                          : flow.guaranteed;
    }
    if (qos.contains("averWindow")) {
        flow.window_ms = qos.at("averWindow").get<std::uint16_t>();
    }
    return flow;
}

void add_flows(const json& decision, const bc::QosFlow& standard, std::vector<bc::QosFlow>& out) {
    const auto add = [&out](bc::QosFlow flow) {
        const auto same = [&flow](bc::QosFlow other) {
            other.id = flow.id;
            return other == flow;
        };
        if (std::ranges::none_of(out, same)) { // the areas of a service share them
            flow.id = static_cast<std::uint8_t>(out.size() + 1);
            out.push_back(flow);
        }
    };
    const auto qualities =
        decision.is_object() ? decision.value("mbsQosDecs", json::object()) : json::object();
    for (const auto& [name, qos] : qualities.items()) {
        add(flow_of(qos));
    }
    if (qualities.empty()) {
        add(standard);
    }
}

std::vector<std::pair<std::string, json>> in_order(const std::map<std::string, json>& all) {
    std::vector<std::pair<std::string, json>> out(all.begin(), all.end());
    std::ranges::stable_sort(
        out, {}, [](const auto& one) { return one.second.value("areaSessionId", 0); });
    return out;
}

} // namespace mbsmf
