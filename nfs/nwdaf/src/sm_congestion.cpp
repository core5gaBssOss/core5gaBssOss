#include "sm_congestion.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "ue_communication.hpp"

namespace nwdaf {

using nlohmann::json;

std::optional<SmCongestionConfig> parse_sm_congestion_config(const json& config,
                                                             std::string& error) {
    SmCongestionConfig out;
    try {
        const auto given = config.value("sm_congestion", json::object());
        out.medium_seconds = given.value("medium_back_off_seconds", out.medium_seconds);
        out.high_seconds = given.value("high_back_off_seconds", out.high_seconds);
    } catch (const json::exception& e) {
        error = std::string("sm_congestion: ") + e.what();
        return std::nullopt;
    }
    if (out.medium_seconds < 1 || out.high_seconds <= out.medium_seconds) {
        error = "sm_congestion: medium_back_off_seconds must be 1 or more, and "
                "high_back_off_seconds more than that";
        return std::nullopt;
    }
    return out;
}

std::vector<json> smcc_events(const json& notification) {
    std::vector<json> out;
    if (!notification.is_object() || !notification.contains("eventNotifs") ||
        !notification.at("eventNotifs").is_array()) {
        return out;
    }
    for (const auto& one : notification.at("eventNotifs")) {
        if (one.is_object() && one.contains("event") && one.at("event") == "SMCC_EXP" &&
            one.contains("supi") && one.at("supi").is_string()) {
            out.push_back(one);
        }
    }
    return out;
}

std::vector<sbi_gen::SmcceInfo> sm_congestion(const std::vector<json>& events,
                                              const json& asked,
                                              const std::vector<std::string>& supis,
                                              std::chrono::system_clock::time_point from,
                                              std::chrono::system_clock::time_point to,
                                              const SmCongestionConfig& config) {
    const std::set<std::string> targets(supis.begin(), supis.end());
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
    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});

    struct Group {
        std::string dnn;
        json snssai;
        std::map<std::string, std::int64_t> waited; // seconds, by SUPI
    };
    std::map<std::pair<std::string, std::string>, Group> groups;
    for (const auto& event : events) {
        try {
            const auto& supi = event.at("supi").get_ref<const std::string&>();
            const auto at = sbi_core::parse_rfc3339(event.at("timeStamp").get<std::string>());
            const auto dnn = event.value("dnn", std::string{});
            const auto snssai = event.value("snssai", json());
            if (!targets.contains(supi) || !at || *at < from || *at > to ||
                (dnns && std::ranges::find(*dnns, dnn) == dnns->end()) ||
                (slices && std::ranges::none_of(*slices, [&](const auto& one) {
                     return same_snssai(snssai, one);
                 }))) {
                continue;
            }
            const auto told = event.value("smNasFromSmf", json::object());
            const auto wait = told.value("backoffTimer", std::int64_t{0});
            auto& group = groups[{dnn, snssai.dump()}];
            group.dnn = dnn;
            group.snssai = snssai;
            group.waited[supi] += std::max<std::int64_t>(wait, 0);
        } catch (const json::exception&) {
            continue; // a malformed event tells nothing
        }
    }

    std::vector<sbi_gen::SmcceInfo> out;
    for (const auto& [key, group] : groups) {
        sbi_gen::SmcceInfo info;
        auto& lists = info.smcceUeList;
        for (const auto& [supi, waited] : group.waited) {
            const bool high = waited >= config.high_seconds;
            const bool medium = !high && waited >= config.medium_seconds;
            const char* subset = high     ? "LIST_OF_HIGH_EXP_UE"
                                 : medium ? "LIST_OF_MEDIUM_EXP_UE"
                                          : "LIST_OF_LOW_EXP_UE";
            if (!subsets.empty() && std::ranges::find(subsets, subset) == subsets.end()) {
                continue;
            }
            auto& list = high ? lists.highLevel : medium ? lists.mediumLevel : lists.lowLevel;
            if (!list) {
                list.emplace();
            }
            list->push_back(supi);
        }
        if (!lists.highLevel && !lists.mediumLevel && !lists.lowLevel) {
            continue;
        }
        if (!group.dnn.empty()) {
            info.dnn = group.dnn;
        }
        try {
            info.snssai = group.snssai.get<sbi_gen::Snssai>();
        } catch (const json::exception&) {
            info.snssai.reset(); // none in the event
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::optional<std::pair<std::string, std::string>>
sm_congestion_request_error(const json& asked,
                            const std::optional<sbi_gen::TargetUeInformation>& target) {
    using Error = std::pair<std::string, std::string>;
    if (!target || !target->supis || target->supis->empty() || target->gpsis ||
        target->intGroupIds || target->anyUe.value_or(false)) {
        return Error{"tgtUe", "SM_CONGESTION is for the UEs named by supis (TS 29.520 4.3.2.2.2)"};
    }
    if (!asked.contains("dnns") && !asked.contains("snssais") && !asked.contains("snssaia")) {
        return Error{"dnns", "SM_CONGESTION needs dnns, S-NSSAIs or both (TS 29.520 4.3.2.2.2)"};
    }
    for (const auto& subset : asked.value("listOfAnaSubsets", std::vector<std::string>{})) {
        if (subset != "LIST_OF_HIGH_EXP_UE" && subset != "LIST_OF_MEDIUM_EXP_UE" &&
            subset != "LIST_OF_LOW_EXP_UE") {
            return Error{"listOfAnaSubsets", subset + " is not a subset of SM_CONGESTION"};
        }
    }
    return std::nullopt;
}

bool wants_prediction(const std::optional<sbi_gen::EventReportingRequirement>& requirement,
                      std::chrono::system_clock::time_point now) {
    if (!requirement || !requirement->endTs) {
        return false;
    }
    const auto end = sbi_core::parse_rfc3339(*requirement->endTs);
    return end && *end > now;
}

} // namespace nwdaf
