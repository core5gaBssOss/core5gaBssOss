#include "signalling_storm.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace nwdaf {

namespace {

using nlohmann::json;
using Time = std::chrono::system_clock::time_point;

struct Thresholds {
    std::chrono::seconds period{};
    std::optional<std::int64_t> requests;
    std::optional<std::int64_t> ue_requests;
    std::int64_t ues = 0;
};

json requirement(const json& asked) {
    const auto all = asked.value("sigStormReqs", json::array());
    return all.empty() ? json::object() : all.at(0);
}

bool has_threshold(const json& req) {
    return req.contains("sigFreqThr") || req.contains("ueReqThr");
}

Thresholds thresholds_of(const json& req, const SignallingStormConfig& config) {
    Thresholds out;
    if (!has_threshold(req)) {
        out.period = std::chrono::seconds(config.threshold_period_seconds);
        out.requests = config.requests;
        out.ue_requests = config.ue_requests;
        out.ues = config.ues;
        return out;
    }
    out.period = std::chrono::seconds(req.at("thrPeriod").get<std::int64_t>());
    if (req.contains("sigFreqThr")) {
        out.requests = req.at("sigFreqThr").get<std::int64_t>();
    }
    if (req.contains("ueReqThr")) {
        out.ue_requests = req.at("ueReqThr").get<std::int64_t>();
        out.ues = req.value("ueNumThr", std::int64_t{0});
    }
    return out;
}

using Counts = std::map<std::string, std::int64_t>; // by SUPI

struct Stretch {
    bool any = false; // whether a report is about it
    std::int64_t requests = 0;
    Counts ues;
};

// Reports carry the time of their end, and come a moment late: hence the half period.
Stretch sum(const std::map<Time, Counts>& reports,
            Time end,
            std::chrono::seconds length,
            Time::duration half) {
    Stretch out;
    for (auto it = reports.upper_bound(end - length + half);
         it != reports.end() && it->first <= end + half;
         ++it) {
        out.any = true;
        for (const auto& [supi, requests] : it->second) {
            out.requests += requests;
            out.ues[supi] += requests;
        }
    }
    return out;
}

} // namespace

std::optional<SignallingStormConfig> parse_signalling_storm_config(const json& config,
                                                                   std::string& error) {
    SignallingStormConfig out;
    try {
        const auto given = config.value("signalling_storm", json::object());
        out.report_period_seconds = given.value("report_period_seconds", out.report_period_seconds);
        out.threshold_period_seconds =
            given.value("threshold_period_seconds", out.threshold_period_seconds);
        out.requests = given.value("requests", out.requests);
        out.ue_requests = given.value("ue_requests", out.ue_requests);
        out.ues = given.value("ues", out.ues);
    } catch (const json::exception& e) {
        error = std::string("signalling_storm: ") + e.what();
        return std::nullopt;
    }
    if (out.report_period_seconds < 0 || out.requests < 1 || out.ue_requests < 1 || out.ues < 0) {
        error = "signalling_storm: a value is too small";
        return std::nullopt;
    }
    if (out.report_period_seconds > 0 &&
        (out.threshold_period_seconds < out.report_period_seconds ||
         out.threshold_period_seconds % out.report_period_seconds != 0)) {
        error = "signalling_storm: threshold_period_seconds must be a multiple of "
                "report_period_seconds";
        return std::nullopt;
    }
    return out;
}

std::vector<json> signalling_counts(const json& notification) {
    std::vector<json> out;
    if (!notification.is_object() || !notification.contains("amfId") ||
        !notification.contains("reportList")) {
        return out;
    }
    for (const auto& report : notification.at("reportList")) {
        if (report.value("type", "") != "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT" ||
            !report.contains("timeStamp")) {
            continue;
        }
        json ues = json::object();
        const auto info = report.value("signallingMeasurementUeRelatedInfo", json::object());
        for (const auto& ue : info.value("ueRelatedInfoList", json::array())) {
            std::int64_t requests = 0;
            for (const auto& one : ue.value("ueSignallingInfoList", json::array())) {
                requests += one.value("numOfReq", std::int64_t{0});
            }
            if (ue.contains("supi") && requests > 0) {
                ues[ue.at("supi").get<std::string>()] = requests;
            }
        }
        out.push_back({{"amf", notification.at("amfId")},
                       {"at", report.at("timeStamp")},
                       {"ues", std::move(ues)}});
    }
    return out;
}

std::vector<sbi_gen::SignalStormInfo> signalling_storm(const std::vector<json>& counts,
                                                       const json& asked,
                                                       Time from,
                                                       Time to,
                                                       const SignallingStormConfig& config) {
    const auto req = requirement(asked);
    const auto limits = thresholds_of(req, config);
    const auto listed = [&](const char* name) {
        const auto names = req.value(name, std::vector<std::string>{});
        return std::set<std::string>(names.begin(), names.end());
    };
    const auto amfs = listed("tgtNfInstanceIds");
    const auto supis = listed("supis");

    std::map<std::string, std::map<Time, Counts>> by_amf;
    for (const auto& one : counts) {
        const auto amf = one.at("amf").get<std::string>();
        const auto at = sbi_core::parse_rfc3339(one.at("at").get<std::string>());
        if (!at || (!amfs.empty() && !amfs.contains(amf))) {
            continue;
        }
        auto& here = by_amf[amf][*at]; // a report of many UEs comes in parts
        for (const auto& [supi, requests] : one.at("ues").items()) {
            if (supis.empty() || supis.contains(supi)) {
                here[supi] += requests.get<std::int64_t>();
            }
        }
    }

    const Time::duration half = std::chrono::seconds(config.report_period_seconds) / 2;
    std::vector<sbi_gen::SignalStormInfo> out;
    for (const auto& [amf, reports] : by_amf) {
        std::optional<Stretch> worst;
        Time worst_end;
        std::set<std::string> sources;
        for (const auto& [end, unused] : reports) {
            if (end <= from || end > to) {
                continue;
            }
            auto now = sum(reports, end, limits.period, half);
            std::vector<std::string> busy;
            for (const auto& [supi, requests] : now.ues) {
                if (limits.ue_requests && requests > *limits.ue_requests) {
                    busy.push_back(supi);
                }
            }
            const bool many_ues =
                limits.ue_requests && static_cast<std::int64_t>(busy.size()) > limits.ues;
            if (!many_ues && !(limits.requests && now.requests > *limits.requests)) {
                continue;
            }
            sources.insert(busy.begin(), busy.end());
            if (!worst || now.requests > worst->requests) {
                worst = std::move(now);
                worst_end = end;
            }
        }
        if (!worst) {
            continue;
        }
        sbi_gen::SignalAnalytics analytics;
        analytics.recvSigNum = worst->requests;
        analytics.recvSigNumFromUe = worst->requests;
        const auto before = sum(reports, worst_end - limits.period, limits.period, half);
        if (before.any && before.requests <= worst->requests) {
            analytics.sigGrowthRate = worst->requests - before.requests;
        }
        sbi_gen::SignalInfo signalling;
        signalling.impactRefPoints = {"N1"};
        signalling.sigAnalytics = {analytics};
        auto& info = out.emplace_back();
        info.tgtNfInstanceIds = {amf};
        info.sigStormCauses = {{.value = sbi_gen::TargetCauseId::SIGNALLING_STORM_CAUSED_BY_UE}};
        info.sigInfo = {std::move(signalling)};
        if (!sources.empty()) {
            info.srcSupis.emplace(sources.begin(), sources.end());
        }
    }
    return out;
}

std::optional<std::pair<std::string, std::string>>
signalling_storm_request_error(const json& asked,
                               const std::optional<sbi_gen::TargetUeInformation>& target,
                               const SignallingStormConfig& config) {
    using Error = std::pair<std::string, std::string>;
    if (config.report_period_seconds == 0) {
        return Error{"event", "this NWDAF does not collect signalling (signalling_storm)"};
    }
    if (target && json(*target) != json{{"anyUe", true}}) {
        return Error{"tgtUe", "the UEs of a storm are named in sigStormReqs"};
    }
    for (const char* name :
         {"nfInstanceIds", "nfSetIds", "dnns", "snssais", "networkArea", "listOfAnaSubsets"}) {
        if (asked.contains(name)) {
            return Error{name, std::string("the counts are not kept by ") + name + " (ADR-0946)"};
        }
    }
    const Error bad{"sigStormReqs", ""};
    const auto refused = [&](const std::string& why) { return Error{bad.first, why}; };
    if (asked.value("sigStormReqs", json::array()).size() > 1) {
        return refused("one requirement at a time is served");
    }
    const auto req = requirement(asked);
    for (const char* name : {"tgtNfSetIds", "intGroupIds", "exterGroupIds", "gpsis"}) {
        if (req.contains(name)) {
            return refused(std::string(name) + " is not served, tgtNfInstanceIds and supis are");
        }
    }
    const auto causes = req.value("tgtCauseIds", std::vector<std::string>{});
    if (!causes.empty() &&
        std::ranges::find(causes, sbi_gen::TargetCauseId::SIGNALLING_STORM_CAUSED_BY_UE) ==
            causes.end()) {
        return refused("only storms that UEs cause are seen");
    }
    if (req.contains("ueNumThr") && !req.contains("ueReqThr")) {
        return refused("ueNumThr needs ueReqThr");
    }
    if (has_threshold(req)) {
        const auto period = req.value("thrPeriod", std::int64_t{1}); // the default of TS 29.520
        if (period < config.report_period_seconds || period % config.report_period_seconds != 0) {
            return refused("requests are counted every " +
                           std::to_string(config.report_period_seconds) +
                           " seconds, so thrPeriod must be a multiple of that");
        }
    }
    return std::nullopt;
}

} // namespace nwdaf
