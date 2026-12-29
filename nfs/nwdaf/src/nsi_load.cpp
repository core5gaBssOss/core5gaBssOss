#include "nsi_load.hpp"

#include <algorithm>

namespace nwdaf {

namespace {

using nlohmann::json;

constexpr const char* kExceeds = "EXCEED_LOAD_LEVEL_THR_IND";

std::optional<sbi_gen::NumberAverage> average(const std::vector<double>& counts) {
    if (counts.empty()) {
        return std::nullopt;
    }
    const auto count = static_cast<double>(counts.size());
    double mean = 0;
    for (const double one : counts) {
        mean += one / count;
    }
    double variance = 0;
    for (const double one : counts) {
        variance += (one - mean) * (one - mean) / count;
    }
    return json{{"number", mean}, {"variance", variance}}.get<sbi_gen::NumberAverage>();
}

std::vector<std::string> subsets_of(const json& asked) {
    return asked.value("listOfAnaSubsets", std::vector<std::string>{});
}

bool any_slice(const json& asked) {
    return asked.value("anySlice", false);
}

// Which of the nsiIdInfos is of this slice (instance).
std::optional<std::size_t>
index_in(const json& asked, const sbi_gen::Snssai& snssai, const std::string& nsi_id) {
    const auto infos = asked.value("nsiIdInfos", json::array());
    for (std::size_t i = 0; i < infos.size(); ++i) {
        const auto ids = infos[i].value("nsiIds", std::vector<std::string>{});
        if (slice_key(infos[i].at("snssai").get<sbi_gen::Snssai>()) == slice_key(snssai) &&
            (ids.empty() || std::ranges::find(ids, nsi_id) != ids.end())) {
            return i;
        }
    }
    return std::nullopt;
}

} // namespace

std::vector<sbi_gen::NsiLoadLevelInfo>
nsi_load_level(const std::vector<json>& sac_event_reports,
               const std::map<std::string, SliceQuota>& quotas,
               const json& asked) {
    const auto subsets = subsets_of(asked);
    const auto subset = [&](const char* name) {
        return subsets.empty() || std::ranges::find(subsets, name) != subsets.end();
    };
    std::vector<sbi_gen::NsiLoadLevelInfo> out;
    for (const auto& load : slice_loads(sac_event_reports, quotas, std::nullopt)) {
        const auto& nsi_id = quotas.at(slice_key(load.snssai)).nsi_id;
        if (!any_slice(asked) && !index_in(asked, load.snssai, nsi_id)) {
            continue;
        }
        auto& info = out.emplace_back();
        info.loadLevelInformation = load.level;
        info.snssai = load.snssai;
        if (!nsi_id.empty()) {
            info.nsiId = nsi_id;
        }
        if (subset("NUM_OF_UE_REG")) {
            info.numOfUes = average(load.ues);
        }
        if (subset("NUM_OF_PDU_SESS_ESTBL")) {
            info.numOfPduSess = average(load.pdu_sessions);
        }
    }
    return out;
}

void apply_nsi_thresholds(std::vector<sbi_gen::NsiLoadLevelInfo>& infos, const json& subscription) {
    const auto thresholds = subscription.value("nsiLevelThrds", std::vector<std::int64_t>{});
    if (thresholds.empty()) {
        return;
    }
    const auto subsets = subsets_of(subscription);
    const bool tell = std::ranges::find(subsets, kExceeds) != subsets.end();
    std::erase_if(infos, [&](sbi_gen::NsiLoadLevelInfo& info) {
        const auto at = any_slice(subscription)
                            ? std::optional<std::size_t>{0}
                            : index_in(subscription, info.snssai, info.nsiId.value_or(""));
        const bool met =
            at && *at < thresholds.size() && info.loadLevelInformation >= thresholds[*at];
        if (tell) {
            info.exceedLoadLevelThrInd = met;
        }
        return !tell && !met;
    });
}

std::optional<std::pair<std::string, std::string>> nsi_load_request_error(const json& asked) {
    using Error = std::pair<std::string, std::string>;
    const auto infos = asked.value("nsiIdInfos", json::array());
    if (infos.empty() == !any_slice(asked)) {
        return Error{"nsiIdInfos", "NSI_LOAD_LEVEL needs either nsiIdInfos or anySlice"};
    }
    for (const char* name : {"networkArea", "nfTypes"}) {
        if (asked.contains(name)) {
            return Error{name,
                         std::string("the load is known for the whole slice, so ") + name +
                             " is not served (ADR-0943)"};
        }
    }
    const auto thresholds = asked.value("nsiLevelThrds", json::array());
    for (const auto& subset : subsets_of(asked)) {
        if (subset != "NUM_OF_UE_REG" && subset != "NUM_OF_PDU_SESS_ESTBL" &&
            (subset != kExceeds || thresholds.empty())) {
            return Error{"listOfAnaSubsets",
                         subset + " is not served: the numbers of UEs and PDU sessions are, and "
                                  "for a subscription with nsiLevelThrds whether they are met"};
        }
    }
    if (!thresholds.empty() && thresholds.size() != (any_slice(asked) ? 1 : infos.size())) {
        return Error{"nsiLevelThrds", "one threshold is needed for each of the nsiIdInfos"};
    }
    if (asked.value("matchingDir", std::string("ASCENDING")) != "ASCENDING") {
        return Error{"matchingDir", "a threshold is met from below only (ADR-0943)"};
    }
    return std::nullopt;
}

} // namespace nwdaf
