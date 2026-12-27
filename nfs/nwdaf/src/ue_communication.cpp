#include "ue_communication.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <regex>
#include <tuple>

namespace nwdaf {

namespace {

using nlohmann::json;
using Clock = std::chrono::system_clock;

constexpr const char* kUserDataUsageMeasures = "USER_DATA_USAGE_MEASURES";

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

double mean(const std::vector<double>& v) {
    double s = 0;
    for (const double x : v) {
        s += x;
    }
    return v.empty() ? 0 : s / static_cast<double>(v.size());
}

// Population variance (the statistics describe the observed communications themselves).
double variance(const std::vector<double>& v) {
    if (v.empty()) {
        return 0;
    }
    const double m = mean(v);
    double s = 0;
    for (const double x : v) {
        s += (x - m) * (x - m);
    }
    return s / static_cast<double>(v.size());
}

double seconds_since_epoch(Clock::time_point t) {
    return std::chrono::duration<double>(t.time_since_epoch()).count();
}

} // namespace

bool same_snssai(const json& reported, const sbi_gen::Snssai& wanted) {
    if (!reported.is_object() || !reported.contains("sst") ||
        !reported.at("sst").is_number_integer() ||
        reported.at("sst").get<std::int64_t>() != wanted.sst) {
        return false;
    }
    const auto sd = reported.find("sd");
    const bool has_sd = sd != reported.end() && sd->is_string();
    if (has_sd != wanted.sd.has_value()) {
        return false;
    }
    return !has_sd || lower(sd->get<std::string>()) == lower(*wanted.sd);
}

std::optional<std::uint64_t> traffic_volume_octets(const std::string& volume) {
    static const std::regex kPattern(R"(^(\d+(\.\d+)?) (B|kB|MB|GB|TB)$)");
    std::smatch m;
    if (!std::regex_match(volume, m, kPattern)) {
        return std::nullopt;
    }
    const std::map<std::string, double> unit{
        {"B", 1.0}, {"kB", 1e3}, {"MB", 1e6}, {"GB", 1e9}, {"TB", 1e12}};
    const double value = std::stod(m[1].str()) * unit.at(m[3].str());
    if (!std::isfinite(value) || value < 0 || value > 1.8e19) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(std::llround(value));
}

std::vector<json> usage_items(const json& notification_data) {
    std::vector<json> out;
    if (!notification_data.is_object()) {
        return out;
    }
    const auto items = notification_data.find("notificationItems");
    if (items == notification_data.end() || !items->is_array()) {
        return out;
    }
    for (const auto& item : *items) {
        if (item.is_object() && item.value("eventType", std::string{}) == kUserDataUsageMeasures &&
            item.contains("supi") && item.at("supi").is_string()) {
            out.push_back(item);
        }
    }
    return out;
}

std::vector<UsageSession> usage_sessions(const std::vector<json>& items, const std::string& supi) {
    // Group the reports per PDU session. The UPF reports one session per subscription, and its
    // items carry no PDU Session ID, so the session is the UE address plus the subscription's
    // startTime (and the DNN and S-NSSAI the SMF put in the UPF subscription).
    std::map<std::string, UsageSession> sessions;
    for (const auto& item : items) {
        if (!item.is_object() || item.value("supi", std::string{}) != supi ||
            item.value("eventType", std::string{}) != kUserDataUsageMeasures) {
            continue;
        }
        const auto at = sbi_core::parse_rfc3339(item.value("timeStamp", std::string{}));
        const auto measures = item.find("userDataUsageMeasurements");
        if (!at || measures == item.end() || !measures->is_array() || measures->empty() ||
            !measures->front().is_object()) {
            continue;
        }
        const auto vm = measures->front().find("volumeMeasurement");
        if (vm == measures->front().end() || !vm->is_object()) {
            continue;
        }
        const auto ul = traffic_volume_octets(vm->value("ulVolume", std::string{}));
        const auto dl = traffic_volume_octets(vm->value("dlVolume", std::string{}));
        if (!ul || !dl) {
            continue;
        }
        std::optional<json> snssai;
        if (const auto s = item.find("snssai"); s != item.end() && s->is_object()) {
            snssai = *s;
        }
        const std::string dnn = item.contains("dnn") && item.at("dnn").is_string()
                                    ? item.at("dnn").get<std::string>()
                                    : std::string{};
        const std::string key = item.value("ueIpv4Addr", std::string{}) + "|" +
                                item.value("startTime", std::string{}) + "|" + dnn + "|" +
                                (snssai ? snssai->dump() : std::string{});
        auto& session = sessions[key];
        session.dnn = dnn;
        session.snssai = snssai;
        auto& report = session.reports.emplace_back(*at, *ul, *dl);
        for (const auto& one : *measures) { // ADR-0942
            const auto flow = one.value("flowInfo", json::object());
            const auto volume = one.value("volumeMeasurement", json::object());
            const auto up = traffic_volume_octets(volume.value("ulVolume", std::string{}));
            const auto down = traffic_volume_octets(volume.value("dlVolume", std::string{}));
            if (flow.contains("flowDescription") && up && down) {
                report.flows[flow.at("flowDescription").get<std::string>()] = {*up, *down};
            }
        }
    }

    std::vector<UsageSession> out;
    for (auto& [key, session] : sessions) {
        auto& reports = session.reports;
        std::ranges::stable_sort(reports, {}, &UsageReport::at);
        const auto again = std::ranges::unique(reports, {}, &UsageReport::at);
        reports.erase(again.begin(), again.end());
        out.push_back(std::move(session));
    }
    return out;
}

UsageGrowth usage_growth(const UsageReport& from, const UsageReport& to) {
    const bool reset = to.ul < from.ul || to.dl < from.dl;
    return reset ? UsageGrowth{to.ul, to.dl} : UsageGrowth{to.ul - from.ul, to.dl - from.dl};
}

std::vector<Communication> communications(const std::vector<json>& items, const std::string& supi) {
    std::vector<Communication> out;
    for (const auto& session : usage_sessions(items, supi)) {
        // The URR counts from the PDU session's start, not from the subscription's, so the first
        // report is the baseline: what the session sent before it is not attributed to any
        // communication.
        UsageReport previous = session.reports.front();
        std::optional<Communication> open;
        for (const auto& r : session.reports) {
            if (r.at <= previous.at) {
                continue; // the baseline itself
            }
            const auto [dul, ddl] = usage_growth(previous, r);
            if (dul + ddl > 0) {
                if (open && open->stop == previous.at) {
                    open->stop = r.at;
                    open->ul_octets += dul;
                    open->dl_octets += ddl;
                } else {
                    if (open) {
                        out.push_back(*open);
                    }
                    open = Communication{previous.at, r.at, dul, ddl, session.dnn, session.snssai};
                }
            }
            previous = r;
        }
        if (open) {
            out.push_back(
                *open); // still active at the last report: it stops there, as far as known
        }
    }
    std::sort(out.begin(), out.end(), [](const Communication& a, const Communication& b) {
        return a.start < b.start;
    });
    return out;
}

std::vector<sbi_gen::UeCommunication> ue_communication(const std::vector<json>& items,
                                                       const UeCommunicationQuery& query) {
    // The communications that started in the Analytics target period and pass the filters,
    // grouped per traffic characterization (DNN, S-NSSAI).
    std::map<std::pair<std::string, std::string>, std::vector<Communication>> groups;
    for (auto& c : communications(items, query.supi)) {
        if (c.start < query.from || c.start > query.to) {
            continue;
        }
        if (query.dnns &&
            std::find(query.dnns->begin(), query.dnns->end(), c.dnn) == query.dnns->end()) {
            continue;
        }
        if (query.snssais && (!c.snssai || std::none_of(query.snssais->begin(),
                                                        query.snssais->end(),
                                                        [&](const sbi_gen::Snssai& s) {
                                                            return same_snssai(*c.snssai, s);
                                                        }))) {
            continue;
        }
        groups[{c.dnn, c.snssai ? c.snssai->dump() : std::string{}}].push_back(std::move(c));
    }

    std::vector<sbi_gen::UeCommunication> out;
    for (const auto& [key, comms] : groups) {
        std::vector<double> starts;
        std::vector<double> durations;
        std::vector<double> ul;
        std::vector<double> dl;
        for (const auto& c : comms) {
            starts.push_back(seconds_since_epoch(c.start));
            durations.push_back(std::chrono::duration<double>(c.stop - c.start).count());
            ul.push_back(static_cast<double>(c.ul_octets));
            dl.push_back(static_cast<double>(c.dl_octets));
        }
        sbi_gen::UeCommunication uc;
        uc.commDur = std::llround(mean(durations));
        uc.commDurVariance = variance(durations);
        uc.ts =
            sbi_core::format_rfc3339(Clock::time_point(std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(mean(starts)))));
        uc.tsVariance = variance(starts);
        sbi_gen::TrafficCharacterization tc;
        if (!comms.front().dnn.empty()) {
            tc.dnn = comms.front().dnn;
        }
        if (comms.front().snssai) {
            try {
                tc.snssai = comms.front().snssai->get<sbi_gen::Snssai>();
            } catch (const json::exception&) {
                // a malformed S-NSSAI in the report: the characterization goes without it
            }
        }
        tc.ulVol = std::llround(mean(ul));
        tc.ulVolVariance = variance(ul);
        tc.dlVol = std::llround(mean(dl));
        tc.dlVolVariance = variance(dl);
        uc.trafChar = std::move(tc);
        uc.perioCommInd = false;
        if (comms.size() >= 3) {
            std::vector<double> intervals;
            for (std::size_t i = 1; i < starts.size(); ++i) {
                intervals.push_back(starts[i] - starts[i - 1]);
            }
            const double m = mean(intervals);
            const double v = variance(intervals);
            if (m > 0 && std::sqrt(v) <= query.periodic_max_cv * m) {
                uc.perioCommInd = true;
                uc.perioTime = std::llround(m);
                uc.perioTimeVariance = v;
            }
        }
        out.push_back(std::move(uc));
    }

    // TS 23.288 6.7.3.3: "provided by order of time" unless an ordering criterion is requested.
    const bool by_duration = query.order_criterion == sbi_gen::UeCommOrderCriterion::DURATION;
    const bool descending = query.order_direction == sbi_gen::MatchingDirection::DESCENDING;
    std::stable_sort(out.begin(),
                     out.end(),
                     [&](const sbi_gen::UeCommunication& a, const sbi_gen::UeCommunication& b) {
                         const auto ka = by_duration ? std::tuple(*a.commDur, *a.ts)
                                                     : std::tuple(std::int64_t{0}, *a.ts);
                         const auto kb = by_duration ? std::tuple(*b.commDur, *b.ts)
                                                     : std::tuple(std::int64_t{0}, *b.ts);
                         return descending ? kb < ka : ka < kb;
                     });
    if (query.max_objects && *query.max_objects >= 0 &&
        out.size() > static_cast<std::size_t>(*query.max_objects)) {
        out.resize(static_cast<std::size_t>(*query.max_objects));
    }
    return out;
}

std::optional<std::string>
ue_communication_target_error(const std::optional<sbi_gen::TargetUeInformation>& target) {
    if (!target || !target->supis || target->supis->size() != 1 || target->gpsis ||
        target->intGroupIds || target->anyUe.value_or(false)) {
        return "UE_COMMUNICATION is computed for one UE: the target must be exactly one SUPI "
               "(supis); anyUe, GPSIs and internal group ids are not served (ADR-0756)";
    }
    return std::nullopt;
}

std::optional<std::string>
ue_communication_app_error(const std::optional<std::vector<std::string>>& app_ids) {
    if (app_ids && !app_ids->empty()) {
        return "UE_COMMUNICATION is computed per PDU session: the UPF measures no per-application "
               "volume, so appIds are not served (ADR-0756)";
    }
    return std::nullopt;
}

json smf_usage_subscription(const std::string& supi,
                            const std::string& notif_id,
                            const std::string& notif_uri,
                            std::int64_t report_period_seconds) {
    return json{{"supi", supi},
                {"notifId", notif_id},
                {"notifUri", notif_uri},
                {"notifMethod", "PERIODIC"},
                {"repPeriod", report_period_seconds},
                {"eventSubs",
                 json::array({json{
                     {"event", "UPF_EVENT"},
                     {"upfEvents",
                      json::array({json{{"type", kUserDataUsageMeasures},
                                        {"measurementTypes", json::array({"VOLUME_MEASUREMENT"})},
                                        {"granularityOfMeasurement", "PER_FLOW"}}})}}})}};
}

std::optional<UeCommunicationConfig> parse_ue_communication_config(const json& config,
                                                                   std::string& error) {
    UeCommunicationConfig cfg;
    const auto it = config.find("ue_communication");
    if (it == config.end()) {
        return cfg;
    }
    if (!it->is_object()) {
        error = "ue_communication must be an object";
        return std::nullopt;
    }
    if (const auto p = it->find("report_period_seconds"); p != it->end()) {
        if (!p->is_number_integer() || p->get<std::int64_t>() <= 0) {
            error = "ue_communication.report_period_seconds must be a positive integer";
            return std::nullopt;
        }
        cfg.report_period_seconds = p->get<std::int64_t>();
    }
    if (const auto c = it->find("periodic_max_cv"); c != it->end()) {
        if (!c->is_number() || c->get<double>() < 0) {
            error = "ue_communication.periodic_max_cv must be a number >= 0";
            return std::nullopt;
        }
        cfg.periodic_max_cv = c->get<double>();
    }
    return cfg;
}

} // namespace nwdaf
