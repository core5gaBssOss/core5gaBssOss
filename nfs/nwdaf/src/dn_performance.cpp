#include "dn_performance.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

#include "ue_communication.hpp"

namespace nwdaf {

namespace {

using nlohmann::json;
using Clock = std::chrono::system_clock;

constexpr std::array kSubsets{
    "AVG_TRAFFIC_RATE", "MAX_TRAFFIC_RATE", "AGG_TRAFFIC_RATE", "VAR_TRAFFIC_RATE", "NUMBER_OF_UE"};

struct Group {
    std::string dnn;
    std::optional<json> snssai;
    std::vector<double> rates; // bit/s, one per active reporting period of a session
    double bits = 0;
    double active_seconds = 0;
    Clock::time_point first = Clock::time_point::max();
    Clock::time_point last = Clock::time_point::min();
    std::set<std::string> supis;
};

double seconds(Clock::duration d) {
    return std::chrono::duration<double>(d).count();
}

std::string bit_rate(double bits_per_second) {
    return std::to_string(std::llround(bits_per_second)) + " bps";
}

bool wanted(const UsageSession& session, const DnPerformanceQuery& query) {
    if (query.dnns && std::ranges::find(*query.dnns, session.dnn) == query.dnns->end()) {
        return false;
    }
    return !query.snssais ||
           (session.snssai && std::ranges::any_of(*query.snssais, [&](const auto& one) {
                return same_snssai(*session.snssai, one);
            }));
}

} // namespace

DnPerformanceQuery dn_performance_query(const json& asked) {
    DnPerformanceQuery query;
    if (asked.contains("dnns")) {
        query.dnns = asked.at("dnns").get<std::vector<std::string>>();
    }
    for (const char* name : {"snssais", "snssaia"}) { // the EventSubscription spells it so
        if (asked.contains(name)) {
            query.snssais = asked.at(name).get<std::vector<sbi_gen::Snssai>>();
        }
    }
    query.subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    if (const auto reqs = asked.find("dnPerfReqs"); reqs != asked.end() && !reqs->empty()) {
        const auto& req = reqs->front();
        if (req.contains("dnPerfOrderCriter")) {
            query.order_criterion = req.at("dnPerfOrderCriter").get<std::string>();
        }
        query.descending = req.value("order", std::string{}) == "DESCENDING";
    }
    return query;
}

std::vector<sbi_gen::DnPerfInfo> dn_performance(const std::vector<json>& items,
                                                const DnPerformanceQuery& query) {
    std::map<std::pair<std::string, std::string>, Group> groups;
    for (const auto& supi : std::set(query.supis.begin(), query.supis.end())) {
        for (const auto& session : usage_sessions(items, supi)) {
            if (!wanted(session, query)) {
                continue;
            }
            auto& group =
                groups[{session.dnn, session.snssai ? session.snssai->dump() : std::string{}}];
            group.dnn = session.dnn;
            group.snssai = session.snssai;
            for (std::size_t i = 1; i < session.reports.size(); ++i) {
                const auto& from = session.reports[i - 1];
                const auto& to = session.reports[i];
                if (from.at < query.from || to.at > query.to) {
                    continue;
                }
                group.first = std::min(group.first, from.at);
                group.last = std::max(group.last, to.at);
                const auto [ul, dl] = usage_growth(from, to);
                const double bits = 8.0 * (static_cast<double>(ul) + static_cast<double>(dl));
                if (bits > 0) {
                    const double lasted = seconds(to.at - from.at);
                    group.rates.push_back(bits / lasted);
                    group.bits += bits;
                    group.active_seconds += lasted;
                    group.supis.insert(supi);
                }
            }
        }
    }

    struct Result {
        double key = 0;
        sbi_gen::DnPerfInfo info;
    };
    std::vector<Result> results;
    const bool by_maximum = query.order_criterion == "MAXIMUM_TRAFFIC_RATE";
    const auto asked = [&](const char* subset) {
        return std::ranges::find(query.subsets, subset) != query.subsets.end();
    };
    for (const auto& [key, group] : groups) {
        if (group.rates.empty()) {
            continue;
        }
        const double average = group.bits / group.active_seconds;
        const auto [least, most] = std::ranges::minmax(group.rates);
        sbi_gen::PerfData_Nnwdaf_EventsSubscription perf;
        if (query.subsets.empty() || asked("AVG_TRAFFIC_RATE")) {
            perf.avgTrafficRate = bit_rate(average);
        }
        if (query.subsets.empty() || asked("MAX_TRAFFIC_RATE")) {
            perf.maxTrafficRate = bit_rate(most);
        }
        // The attributes of the later features go only to a consumer that asks for one of them.
        if (asked("AGG_TRAFFIC_RATE")) {
            perf.aggTrafficRate = bit_rate(group.bits / seconds(group.last - group.first));
        }
        if (asked("VAR_TRAFFIC_RATE")) {
            const auto count = static_cast<double>(group.rates.size());
            double mean = 0;
            for (const double rate : group.rates) {
                mean += rate / count;
            }
            double variance = 0;
            for (const double rate : group.rates) {
                variance += (rate - mean) * (rate - mean) / count;
            }
            perf.varTrafficRate = variance;
        }
        if (asked("AGG_TRAFFIC_RATE") || asked("VAR_TRAFFIC_RATE")) {
            perf.minTrafficRate = bit_rate(least);
        }
        if (asked("NUMBER_OF_UE")) {
            perf.numOfUe = static_cast<std::int64_t>(group.supis.size());
        }
        Result result{by_maximum ? most : average, {}};
        if (!group.dnn.empty()) {
            result.info.dnn = group.dnn;
        }
        if (group.snssai) {
            try {
                result.info.snssai = group.snssai->get<sbi_gen::Snssai>();
            } catch (const json::exception&) {
                // a malformed S-NSSAI in the report: the entry goes without it
            }
        }
        result.info.dnPerf.emplace_back().perfData = std::move(perf);
        results.push_back(std::move(result));
    }
    if (query.order_criterion) {
        std::ranges::stable_sort(results, [&](const Result& a, const Result& b) {
            return query.descending ? a.key > b.key : a.key < b.key;
        });
    }
    std::vector<sbi_gen::DnPerfInfo> out;
    for (auto& result : results) {
        if (query.max_objects && std::cmp_greater_equal(out.size(), *query.max_objects)) {
            break;
        }
        out.push_back(std::move(result.info));
    }
    return out;
}

std::optional<std::pair<std::string, std::string>>
dn_performance_request_error(const json& asked,
                             const std::optional<sbi_gen::TargetUeInformation>& target) {
    using Error = std::pair<std::string, std::string>;
    if (!target || !target->supis || target->supis->empty() || target->gpsis ||
        target->intGroupIds || target->anyUe.value_or(false)) {
        return Error{
            "tgtUe",
            "DN_PERFORMANCE is computed for the UEs named by supis: the usage of any UE or "
            "of a group is not collected (ADR-0938)"};
    }
    // What the UPF's reports do not tell, so an answer would not be the one asked for.
    for (const char* name : {"appIds",
                             "appServerAddrs",
                             "dnais",
                             "upfInfo",
                             "networkArea",
                             "nsiIdInfos",
                             "fineGranAreas",
                             "spatialGranSizeTa",
                             "spatialGranSizeCell",
                             "temporalGranSize"}) {
        if (asked.contains(name)) {
            return Error{name,
                         "the traffic rate is known per DNN and S-NSSAI only, so " +
                             std::string(name) + " is not served (ADR-0938)"};
        }
    }
    for (const auto& subset : asked.value("listOfAnaSubsets", std::vector<std::string>{})) {
        if (std::ranges::find(kSubsets, subset) == kSubsets.end()) {
            return Error{"listOfAnaSubsets",
                         subset + " is not measured; the traffic rates and NUMBER_OF_UE are"};
        }
    }
    const auto reqs = asked.value("dnPerfReqs", json::array());
    for (const auto& req : reqs) {
        const auto by = req.value("dnPerfOrderCriter", std::string("AVERAGE_TRAFFIC_RATE"));
        if (reqs.size() > 1 || req.contains("reportThresholds") ||
            (by != "AVERAGE_TRAFFIC_RATE" && by != "MAXIMUM_TRAFFIC_RATE") ||
            req.value("order", std::string{}) == "CROSSED") {
            return Error{"dnPerfReqs",
                         "one requirement is served: the order, ascending or descending, by the "
                         "average or the maximum traffic rate; no reportThresholds (ADR-0938)"};
        }
    }
    return std::nullopt;
}

} // namespace nwdaf
