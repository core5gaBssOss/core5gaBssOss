#include "pdu_session_traffic.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

#include "ue_communication.hpp"

namespace nwdaf {

namespace {

using nlohmann::json;

std::string one_spaced(const std::string& text) {
    std::istringstream in(text);
    std::string out;
    for (std::string word; in >> word;) {
        out += (out.empty() ? "" : " ") + word;
    }
    return out;
}

struct Traffic {
    json described; // a PduSesTrafficReq, or null
    UsageGrowth volume;
};

void add(UsageGrowth& to, const UsageGrowth& more) {
    to.ul += more.ul;
    to.dl += more.dl;
}

// "The list is ordered by descending volume" (table 6.20.3-1 NOTE 1).
std::optional<std::vector<sbi_gen::TdTraffic>> listed(std::vector<Traffic> all) {
    std::erase_if(all, [](const Traffic& one) { return one.volume.ul + one.volume.dl == 0; });
    if (all.empty()) {
        return std::nullopt;
    }
    std::ranges::stable_sort(all, std::ranges::greater{}, [](const Traffic& one) {
        return one.volume.ul + one.volume.dl;
    });
    std::vector<sbi_gen::TdTraffic> out;
    for (const auto& one : all) {
        json made{{"ulVol", one.volume.ul},
                  {"dlVol", one.volume.dl},
                  {"allVol", one.volume.ul + one.volume.dl}};
        if (!one.described.is_null()) {
            made["pduSesTrafReqs"] = json::array({one.described});
        }
        out.push_back(made.get<sbi_gen::TdTraffic>());
    }
    return out;
}

} // namespace

std::vector<sbi_gen::PduSesTrafficInfo> pdu_session_traffic(const std::vector<json>& usage,
                                                            const json& asked,
                                                            const std::vector<std::string>& supis,
                                                            const TrafficPeriod& period) {
    std::optional<std::vector<std::string>> dnns;
    if (asked.contains("dnns")) {
        dnns = asked.at("dnns").get<std::vector<std::string>>();
    }
    std::optional<std::vector<sbi_gen::Snssai>> slices;
    for (const char* name : {"snssais", "snssaia"}) { // the EventSubscription spells it so
        if (asked.contains(name)) {
            slices = asked.at(name).get<std::vector<sbi_gen::Snssai>>();
        }
    }
    const auto expected = asked.value("pduSesTrafReqs", json::array());
    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    const auto subset = [&](const char* name) {
        return subsets.empty() || std::ranges::find(subsets, name) != subsets.end();
    };

    struct Group {
        std::string supi;
        std::string dnn;
        std::optional<json> snssai;
        UsageGrowth all;
        std::map<std::string, UsageGrowth> flows; // by one_spaced description
    };
    std::map<std::string, Group> groups;
    for (const auto& supi : std::set(supis.begin(), supis.end())) {
        for (const auto& session : usage_sessions(usage, supi)) {
            if ((dnns && std::ranges::find(*dnns, session.dnn) == dnns->end()) ||
                (slices && (!session.snssai || std::ranges::none_of(*slices, [&](const auto& one) {
                     return same_snssai(*session.snssai, one);
                 })))) {
                continue;
            }
            auto& group = groups[json{supi, session.dnn, session.snssai.value_or(json())}.dump()];
            group.supi = supi;
            group.dnn = session.dnn;
            group.snssai = session.snssai;
            for (std::size_t i = 1; i < session.reports.size(); ++i) {
                const auto& from = session.reports[i - 1];
                const auto& to = session.reports[i];
                if (from.at < period.from || to.at > period.to) {
                    continue;
                }
                add(group.all, usage_growth(from, to));
                for (const auto& [flow, volume] : to.flows) {
                    // Not told before: it had no traffic yet.
                    const auto before = from.flows.find(flow);
                    const auto old = before == from.flows.end()
                                         ? std::pair<std::uint64_t, std::uint64_t>{}
                                         : before->second;
                    add(group.flows[one_spaced(flow)],
                        usage_growth({from.at, old.first, old.second},
                                     {to.at, volume.first, volume.second}));
                }
            }
        }
    }

    std::vector<sbi_gen::PduSesTrafficInfo> out;
    for (auto& [key, group] : groups) {
        if (period.max_objects && std::cmp_greater_equal(out.size(), *period.max_objects)) {
            break;
        }
        UsageGrowth rest = group.all;
        for (const auto& [flow, volume] : group.flows) {
            rest.ul -= std::min(rest.ul, volume.ul);
            rest.dl -= std::min(rest.dl, volume.dl);
        }
        std::vector<Traffic> matching;
        std::set<std::string> matched;
        for (const auto& one : expected) {
            Traffic traffic{one, {}};
            for (const auto& description : one.at("flowDescs")) {
                const auto flow = one_spaced(description.get<std::string>());
                if (const auto found = group.flows.find(flow);
                    found != group.flows.end() && matched.insert(flow).second) {
                    add(traffic.volume, found->second);
                }
            }
            matching.push_back(std::move(traffic));
        }
        std::vector<Traffic> others{{json(), rest}};
        for (const auto& [flow, volume] : group.flows) {
            if (!matched.contains(flow)) {
                others.push_back({{{"flowDescs", json::array({flow})}}, volume});
            }
        }
        sbi_gen::PduSesTrafficInfo info;
        if (subset("TRAFFIC_MATCH_TD")) {
            info.tdMatchTrafs = listed(std::move(matching));
        }
        if (subset("TRAFFIC_UNMATCH_TD")) {
            info.tdUnmatchTrafs = listed(std::move(others));
        }
        if (!info.tdMatchTrafs && !info.tdUnmatchTrafs) {
            continue;
        }
        info.supis = std::vector<sbi_gen::Supi>{group.supi};
        if (!group.dnn.empty()) {
            info.dnn = group.dnn;
        }
        if (group.snssai) {
            try {
                info.snssai = group.snssai->get<sbi_gen::Snssai>();
            } catch (const json::exception&) {
                info.snssai.reset(); // not the shape of TS 29.571
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::optional<std::pair<std::string, std::string>>
pdu_session_traffic_request_error(const json& asked,
                                  const std::optional<sbi_gen::TargetUeInformation>& target) {
    using Error = std::pair<std::string, std::string>;
    if (!target || !target->supis || target->supis->empty() || target->gpsis ||
        target->intGroupIds || target->anyUe.value_or(false)) {
        return Error{"tgtUe",
                     "PDU_SESSION_TRAFFIC is computed for the UEs named by supis: the usage of any "
                     "UE or of a group is not collected (ADR-0942)"};
    }
    if (!asked.contains("dnns") && !asked.contains("snssais") && !asked.contains("snssaia")) {
        return Error{"dnns", "PDU_SESSION_TRAFFIC needs dnns, S-NSSAIs or both"};
    }
    if (asked.contains("networkArea")) {
        return Error{"networkArea", "the traffic is not told by area (ADR-0942)"};
    }
    const auto expected = asked.value("pduSesTrafReqs", json::array());
    if (expected.empty() ||
        std::ranges::any_of(expected, [](const json& one) { return !one.contains("flowDescs"); })) {
        return Error{"pduSesTrafReqs",
                     "the expected traffic is needed, as flowDescs: applications and domains are "
                     "not detected by the UPF (ADR-0942)"};
    }
    for (const auto& subset : asked.value("listOfAnaSubsets", std::vector<std::string>{})) {
        if (subset != "TRAFFIC_MATCH_TD" && subset != "TRAFFIC_UNMATCH_TD") {
            return Error{"listOfAnaSubsets", subset + " is not a subset of PDU_SESSION_TRAFFIC"};
        }
    }
    return std::nullopt;
}

} // namespace nwdaf
