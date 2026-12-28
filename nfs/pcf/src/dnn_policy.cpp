#include "dnn_policy.hpp"

#include <regex>
#include <set>
#include <utility>

namespace pcf::dnn_policy {

namespace {

using nlohmann::json;

// Checks one id-keyed map: every key equals the id attribute of its value, and the value parses
// as the generated type. Returns the keys.
template <typename T>
tl::expected<std::set<std::string>, std::string>
check_map(const json& map, const char* map_name, const char* id_name, const std::string& dnn) {
    std::set<std::string> ids;
    if (map.is_null()) {
        return ids;
    }
    if (!map.is_object() || map.empty()) {
        return tl::unexpected("dnn_policy_decisions[" + dnn + "]: " + map_name +
                              " must be a non-empty object keyed by " + id_name);
    }
    for (const auto& [key, value] : map.items()) {
        try {
            (void)value.get<T>();
        } catch (const std::exception& e) {
            return tl::unexpected("dnn_policy_decisions[" + dnn + "]: " + map_name + "." + key +
                                  " is not a valid " + id_name + " entry: " + e.what());
        }
        if (!value.contains(id_name) || value.at(id_name) != key) {
            return tl::unexpected("dnn_policy_decisions[" + dnn + "]: " + map_name + "." + key +
                                  " has " + id_name + " different from its map key");
        }
        ids.insert(key);
    }
    return ids;
}

tl::expected<void, std::string> check_refs(const json& rule,
                                           const char* ref_name,
                                           const std::set<std::string>& defined,
                                           const std::string& where) {
    if (!rule.contains(ref_name)) {
        return {};
    }
    for (const auto& ref : rule.at(ref_name)) {
        if (!ref.is_string() || defined.count(ref.get<std::string>()) == 0) {
            return tl::unexpected(where + "." + ref_name + " names '" + ref.dump() +
                                  "', which this fragment does not define");
        }
    }
    return {};
}

} // namespace

tl::expected<DnnDecisions, std::string> parse(const json& config) {
    DnnDecisions out;
    if (!config.contains("dnn_policy_decisions")) {
        return out;
    }
    const auto& list = config.at("dnn_policy_decisions");
    if (!list.is_array()) {
        return tl::unexpected("dnn_policy_decisions must be an array");
    }
    for (const auto& entry : list) {
        if (!entry.is_object() || !entry.contains("dnn") || !entry.at("dnn").is_string() ||
            !entry.contains("smPolicyDecision") || !entry.at("smPolicyDecision").is_object()) {
            return tl::unexpected(
                "each dnn_policy_decisions entry needs a string 'dnn' and an object "
                "'smPolicyDecision'");
        }
        const auto dnn = entry.at("dnn").get<std::string>();
        if (out.count(dnn) != 0) {
            return tl::unexpected("dnn_policy_decisions lists DNN '" + dnn + "' twice");
        }
        const auto& frag = entry.at("smPolicyDecision");
        for (const auto& [key, value] : frag.items()) {
            (void)value;
            if (key != "pccRules" && key != "qosDecs" && key != "chgDecs" &&
                key != "traffContDecs") {
                return tl::unexpected("dnn_policy_decisions[" + dnn + "]: '" + key +
                                      "' is not read by this PCF (only pccRules, qosDecs, "
                                      "chgDecs, traffContDecs)");
            }
        }
        const json none;
        const auto& pcc = frag.contains("pccRules") ? frag.at("pccRules") : none;
        const auto& qos = frag.contains("qosDecs") ? frag.at("qosDecs") : none;
        const auto& chg = frag.contains("chgDecs") ? frag.at("chgDecs") : none;
        const auto& tc = frag.contains("traffContDecs") ? frag.at("traffContDecs") : none;
        if (pcc.is_null()) {
            return tl::unexpected("dnn_policy_decisions[" + dnn + "]: no pccRules");
        }
        const auto pcc_ids = check_map<sbi_gen::PccRule>(pcc, "pccRules", "pccRuleId", dnn);
        if (!pcc_ids) {
            return tl::unexpected(pcc_ids.error());
        }
        const auto qos_ids = check_map<sbi_gen::QosData>(qos, "qosDecs", "qosId", dnn);
        if (!qos_ids) {
            return tl::unexpected(qos_ids.error());
        }
        const auto chg_ids = check_map<sbi_gen::ChargingData>(chg, "chgDecs", "chgId", dnn);
        if (!chg_ids) {
            return tl::unexpected(chg_ids.error());
        }
        const auto tc_ids =
            check_map<sbi_gen::TrafficControlData>(tc, "traffContDecs", "tcId", dnn);
        if (!tc_ids) {
            return tl::unexpected(tc_ids.error());
        }
        for (const auto& [id, rule] : pcc.items()) {
            const auto where = "dnn_policy_decisions[" + dnn + "]: pccRules." + id;
            if (auto r = check_refs(rule, "refQosData", *qos_ids, where); !r) {
                return tl::unexpected(r.error());
            }
            if (auto r = check_refs(rule, "refChgData", *chg_ids, where); !r) {
                return tl::unexpected(r.error());
            }
            if (auto r = check_refs(rule, "refTcData", *tc_ids, where); !r) {
                return tl::unexpected(r.error());
            }
        }
        out.emplace(dnn,
                    DnnDecision{pcc,
                                qos.is_null() ? json::object() : qos,
                                chg.is_null() ? json::object() : chg,
                                tc.is_null() ? json::object() : tc});
    }
    return out;
}

void apply(const DnnDecisions& decisions,
           const std::string& dnn,
           sbi_gen::SmPolicyDecision& decision) {
    const auto it = decisions.find(dnn);
    if (it == decisions.end()) {
        return;
    }
    const auto merge = [](std::optional<json>& target, const json& add) {
        if (add.empty()) {
            return;
        }
        if (!target.has_value() || !target->is_object()) {
            target = json::object();
        }
        target->update(add);
    };
    merge(decision.pccRules, it->second.pcc_rules);
    merge(decision.qosDecs, it->second.qos_decs);
    merge(decision.chgDecs, it->second.chg_decs);
    merge(decision.traffContDecs, it->second.tc_decs);
}

tl::expected<sbi_gen::Ambr, std::string> default_session_ambr(const json& config) {
    // The pattern of BitRate in TS29571_CommonData.yaml; "0" would block every session.
    static const std::regex kBitRate(R"(\d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps))");
    static const std::regex kZero(R"([0.]+ .*)");
    sbi_gen::Ambr ambr{};
    ambr.uplink = ambr.downlink = "1 Gbps";
    const auto setting = config.find("default_session_ambr");
    if (setting == config.end()) {
        return ambr;
    }
    const auto refused = [] {
        return tl::unexpected(std::string(
            "default_session_ambr needs 'uplink' and 'downlink', each a rate like \"1 Gbps\""));
    };
    if (!setting->is_object() || setting->size() != 2) {
        return refused();
    }
    for (const auto& [name, rate] :
         {std::pair{"uplink", &ambr.uplink}, std::pair{"downlink", &ambr.downlink}}) {
        const auto value = setting->find(name);
        if (value == setting->end() || !value->is_string()) {
            return refused();
        }
        const auto text = value->get<std::string>();
        if (!std::regex_match(text, kBitRate) || std::regex_match(text, kZero)) {
            return refused();
        }
        *rate = text;
    }
    return ambr;
}

} // namespace pcf::dnn_policy
