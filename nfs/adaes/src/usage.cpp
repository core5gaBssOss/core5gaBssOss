#include "usage.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <set>
#include <string_view>

namespace adaes {

using nlohmann::json;

namespace {

constexpr std::int64_t kHoursOfDay = 24;

std::int64_t hour_of(Clock::time_point time) {
    return std::chrono::floor<std::chrono::hours>(time).time_since_epoch().count();
}

std::string start_of(std::int64_t hour) {
    return sbi_core::format_rfc3339(Clock::time_point(std::chrono::hours(hour)));
}

// What all three have: statistics only, an https address, and what they do not support.
std::optional<std::string> common_error(const json& subscription,
                                        std::initializer_list<const char*> unsupported) {
    if (subscription.at("analyticsType").at("category") != "STATISTICS") {
        return "analyticsType: only STATISTICS are supported";
    }
    for (const char* name : unsupported) {
        if (subscription.contains(name)) {
            return std::string(name) + " is not supported";
        }
    }
    if (!subscription.at("notifUri").get<std::string>().starts_with("https://")) {
        return "notifUri: an https URI is needed";
    }
    return std::nullopt;
}

// A BitRate of TS 29.571 (^\d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps)$) in bit/s.
std::optional<double> bits_per_second(const json& rate) {
    constexpr std::array<std::pair<std::string_view, double>, 5> kUnits{
        {{" Kbps", 1e3}, {" Mbps", 1e6}, {" Gbps", 1e9}, {" Tbps", 1e12}, {" bps", 1}}};
    if (!rate.is_string()) {
        return std::nullopt;
    }
    const auto text = rate.get<std::string>();
    for (const auto& [unit, factor] : kUnits) {
        if (text.ends_with(unit)) {
            try {
                return std::stod(text) * factor;
            } catch (const std::exception&) {
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

std::string bit_rate(double value) {
    return std::to_string(std::llround(value)) + " bps";
}

std::string service_of(const json& subscription) {
    return subscription.at("valServiceId").get<std::string>();
}

// What eventCriteria may be, which the standard leaves open.
const std::map<std::string, std::set<std::string>, std::less<>>& criteria() {
    static const std::map<std::string, std::set<std::string>, std::less<>> known{
        {"ALL", {"invocations", "failures", "throttled", "averageLatencyMs", "versions"}},
        {"INVOCATIONS", {"invocations"}},
        {"FAILURES", {"invocations", "failures"}},
        {"THROTTLING", {"invocations", "throttled"}},
        {"LATENCY", {"averageLatencyMs"}},
        {"VERSIONS", {"versions"}}};
    return known;
}

} // namespace

json to_json(const SliceHistory& history) {
    json out = json::array();
    for (const auto& [hour, load] : history) {
        out.push_back({hour, load.samples, load.sum, load.highest});
    }
    return out;
}

SliceHistory slice_history_of(const json& stored) {
    SliceHistory out;
    for (const auto& one : stored) {
        out[one.at(0).get<std::int64_t>()] = {.samples = one.at(1).get<std::int64_t>(),
                                              .sum = one.at(2).get<double>(),
                                              .highest = one.at(3).get<std::int64_t>()};
    }
    return out;
}

void note_load(SliceHistory& history,
               std::int64_t load,
               Clock::time_point now,
               std::chrono::hours kept) {
    auto& hour = history[hour_of(now)];
    ++hour.samples;
    hour.sum += static_cast<double>(load);
    hour.highest = std::max(hour.highest, load);
    history.erase(history.begin(), history.lower_bound(hour_of(now) - kept.count() + 1));
}

std::string slice_key(const json& snssai) {
    auto out = std::to_string(snssai.at("sst").get<int>());
    if (snssai.contains("sd")) {
        auto sd = snssai.at("sd").get<std::string>();
        std::ranges::transform(sd, sd.begin(), [](char c) {
            return c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        out += "-" + sd;
    }
    return out;
}

std::optional<std::string> slice_error(const json& subscription) {
    if (auto error = common_error(subscription,
                                  {"dnn",
                                   "valUeIds",
                                   "valServerId",
                                   "confLevel",
                                   "area",
                                   "timeValidity",
                                   "dataId",
                                   "valServiceId"})) {
        return error;
    }
    if (subscription.contains("historicTimeInt")) {
        const auto& period = subscription.at("historicTimeInt");
        const auto from = sbi_core::parse_rfc3339(period.at("startTime").get<std::string>());
        const auto to = sbi_core::parse_rfc3339(period.at("stopTime").get<std::string>());
        if (!from.has_value() || !to.has_value() || *to <= *from) {
            return "historicTimeInt: a start and a later end are needed";
        }
    }
    return std::nullopt;
}

std::optional<json> slice_usage(const json& subscription, const SliceHistory& history) {
    auto first = history.begin();
    auto last = history.end();
    if (subscription.contains("historicTimeInt")) {
        const auto hour = [&](const char* name) {
            return hour_of(*sbi_core::parse_rfc3339(
                subscription.at("historicTimeInt").at(name).get<std::string>()));
        };
        first = history.lower_bound(hour("startTime"));
        last = history.upper_bound(hour("stopTime"));
    }
    HourOfLoad all;
    std::map<std::int64_t, HourOfLoad> by_hour_of_day;
    for (auto at = first; at != last; ++at) {
        for (auto* to : {&all, &by_hour_of_day[at->first % kHoursOfDay]}) {
            to->samples += at->second.samples;
            to->sum += at->second.sum;
            to->highest = std::max(to->highest, at->second.highest);
        }
    }
    if (all.samples == 0) {
        return std::nullopt;
    }
    const auto mean = [](const HourOfLoad& load) {
        return std::llround(load.sum / static_cast<double>(load.samples));
    };
    json day = json::object();
    std::int64_t busiest = by_hour_of_day.begin()->first;
    for (const auto& [hour, load] : by_hour_of_day) {
        day[(hour < 10 ? "0" : "") + std::to_string(hour)] = {{"average", mean(load)},
                                                              {"highest", load.highest}};
        if (mean(load) > mean(by_hour_of_day.at(busiest))) {
            busiest = hour;
        }
    }
    return std::optional<json>(std::in_place,
                               json{{"slice", subscription.at("sliceId")},
                                    {"from", start_of(first->first)},
                                    {"to", start_of(std::prev(last)->first + 1)},
                                    {"averageLoadPercent", mean(all)},
                                    {"highestLoadPercent", all.highest},
                                    {"busiestHourUtc", busiest},
                                    {"byHourUtc", std::move(day)}});
}

tl::expected<std::vector<Service>, std::string> parse_services(const json& setting) {
    std::vector<Service> out;
    try {
        for (const auto& one : setting) {
            Service service{.id = one.at("val_service_id").get<std::string>(),
                            .server_id = one.at("val_server_id").get<std::string>(),
                            .dnn = one.at("dnn").get<std::string>(),
                            .snssai = one.value("snssai", json())};
            if (service.id.empty() || service.server_id.empty() || service.dnn.empty() ||
                std::ranges::any_of(out, [&](const Service& s) { return s.id == service.id; })) {
                return tl::make_unexpected(
                    "val_service_id, val_server_id or dnn is empty, or a val_service_id is there "
                    "twice");
            }
            if (!service.snssai.is_null()) {
                (void)slice_key(service.snssai);
            }
            out.push_back(std::move(service));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

std::optional<Rates> rates_of(const json& notification) {
    double sum = 0;
    double highest = 0;
    int count = 0;
    for (const auto& event : notification.at("analyEventNotifs")) {
        for (const auto& info : event.value("dnPerfInfos", json::array())) {
            for (const auto& one : info.at("dnPerf")) {
                const auto& data = one.at("perfData");
                const auto average = bits_per_second(data.value("avgTrafficRate", json()));
                if (!average.has_value()) {
                    continue;
                }
                ++count;
                sum += *average;
                highest =
                    std::max({highest,
                              *average,
                              bits_per_second(data.value("maxTrafficRate", json())).value_or(0)});
            }
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    return Rates{.average = std::llround(sum / count), .highest = std::llround(highest)};
}

std::vector<std::string> phones_of(const json& subscription) {
    std::vector<std::string> out;
    for (const auto& one : subscription.value("valUeIds", json::array())) {
        out.push_back(one.value("valUeId", ""));
    }
    return out;
}

std::optional<std::string> performance_error(const json& subscription,
                                             const std::vector<Service>& services) {
    if (auto error = common_error(subscription,
                                  {"dataProdProfile",
                                   "clientAppData",
                                   "confLevel",
                                   "area",
                                   "repThrs",
                                   "timeValidity",
                                   "expReq"})) {
        return error;
    }
    const auto service = std::ranges::find(services, service_of(subscription), &Service::id);
    if (service == services.end()) {
        return "valServiceId: this service is not known";
    }
    if (subscription.contains("valServerId") &&
        subscription.at("valServerId") != service->server_id) {
        return "valServerId: not a server of this service";
    }
    const auto id = subscription.value("analyticsId", "VAL_SERVER_PERF");
    if (id != "VAL_SERVER_PERF" && id != "VAL_SESSION_PERF") {
        return "analyticsId: " + id + " is not known";
    }
    const auto phones = phones_of(subscription);
    constexpr std::size_t kMost = 100;
    if (phones.empty() || phones.size() > kMost) {
        return "valUeIds: between 1 and 100 phones have to be named";
    }
    if (std::ranges::any_of(phones, [](const std::string& phone) {
            return !phone.starts_with("msisdn-") && !phone.starts_with("extid-");
        })) {
        return "valUeIds: a valUeId that is a GPSI is needed (msisdn- or extid-)";
    }
    if (id == "VAL_SESSION_PERF" && phones.size() != 1) {
        return "valUeIds: VAL_SESSION_PERF is about one phone";
    }
    return std::nullopt;
}

std::optional<json> performance(const json& subscription,
                                const std::map<std::string, Rates>& by_phone) {
    double sum = 0;
    std::int64_t highest = 0;
    int count = 0;
    for (const auto& phone : phones_of(subscription)) {
        if (const auto found = by_phone.find(phone); found != by_phone.end()) {
            ++count;
            sum += static_cast<double>(found->second.average);
            highest = std::max(highest, found->second.highest);
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    const auto id = subscription.value("analyticsId", "VAL_SERVER_PERF");
    return std::optional<json>(std::in_place,
                               json{{"analyticsId", id},
                                    {id == "VAL_SESSION_PERF" ? "valSess" : "valServ",
                                     {{"avgDataRate", bit_rate(sum / count)},
                                      {"maxDataRate", bit_rate(static_cast<double>(highest))}}}});
}

json performance_notification(const json& subscription,
                              const std::vector<Service>& services,
                              const json& output) {
    const auto service = std::ranges::find(services, service_of(subscription), &Service::id);
    json out{{"valServerId",
              subscription.value("valServerId",
                                 service == services.end() ? std::string() : service->server_id)},
             {"valUeIds", subscription.at("valUeIds")}};
    if (subscription.contains("analyticsId")) {
        out["analyticsOutput"] = output;
    } else {
        out["output"] = output.dump();
    }
    return out;
}

std::optional<std::string> api_error(const json& subscription) {
    if (auto error =
            common_error(subscription, {"serviceApiType", "area", "timeValidity", "timeHorizon"})) {
        return error;
    }
    if (subscription.value("serviceApiName", "").empty()) {
        return "serviceApiName is needed";
    }
    const auto wanted = subscription.at("eventCriteria").get<std::string>();
    if (!criteria().contains(wanted)) {
        std::string known;
        for (const auto& [name, unused] : criteria()) {
            known += (known.empty() ? "" : ", ") + name;
        }
        return "eventCriteria: one of " + known + " is needed";
    }
    return std::nullopt;
}

json api_usage(const json& invocation_logs, Clock::time_point from, Clock::time_point to) {
    std::int64_t invocations = 0;
    std::int64_t failures = 0;
    std::int64_t throttled = 0;
    std::int64_t timed = 0;
    double latency = 0;
    std::map<std::string, std::int64_t> versions;
    for (const auto& of_one : invocation_logs) {
        for (const auto& log : of_one.at("logs")) {
            ++invocations;
            const auto result = log.at("result").get<std::string>();
            failures += result.starts_with("4") || result.starts_with("5") ? 1 : 0;
            throttled += result.starts_with("429") ? 1 : 0;
            ++versions[log.at("apiVersion").get<std::string>()];
            if (log.contains("invocationLatency")) {
                ++timed;
                latency += log.at("invocationLatency").get<double>();
            }
        }
    }
    json out{{"from", sbi_core::format_rfc3339(from)},
             {"to", sbi_core::format_rfc3339(to)},
             {"invocations", invocations},
             {"failures", failures},
             {"throttled", throttled},
             {"versions", versions}};
    if (timed > 0) {
        out["averageLatencyMs"] = std::llround(latency / static_cast<double>(timed));
    }
    return out;
}

json api_analytics(const json& subscription, const json& usage) {
    json out{{"serviceApiName", subscription.at("serviceApiName")},
             {"from", usage.at("from")},
             {"to", usage.at("to")}};
    const auto wanted = criteria().find(subscription.at("eventCriteria").get<std::string>());
    if (wanted != criteria().end()) {
        for (const auto& name : wanted->second) {
            if (usage.contains(name)) {
                out[name] = usage.at(name);
            }
        }
    }
    return out;
}

json without_period(json output) {
    output.erase("from");
    output.erase("to");
    return output;
}

} // namespace adaes
