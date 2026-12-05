#include "usage_exposure.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace upf::usage_exposure {

namespace {

using nlohmann::json;

std::optional<Ipv4> parse_ipv4(const std::string& s) {
    unsigned a = 0;
    unsigned b = 0;
    unsigned c = 0;
    unsigned d = 0;
    char tail = 0;
    if (std::sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 ||
        c > 255 || d > 255) {
        return std::nullopt;
    }
    return Ipv4{static_cast<std::uint8_t>(a),
                static_cast<std::uint8_t>(b),
                static_cast<std::uint8_t>(c),
                static_cast<std::uint8_t>(d)};
}

std::string ipv4_string(const Ipv4& a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." +
           std::to_string(a[3]);
}

Rejection reject(std::string pointer, std::string reason) {
    return Rejection{"/subscription" + pointer, std::move(reason)};
}

} // namespace

PlanResult plan_for(const json& sub) {
    if (!sub.is_object()) {
        return std::monostate{};
    }
    const auto events = sub.find("eventList");
    if (events == sub.end() || !events->is_array()) {
        return std::monostate{};
    }
    std::optional<std::size_t> index;
    for (std::size_t i = 0; i < events->size(); ++i) {
        const auto& ev = (*events)[i];
        if (ev.is_object() && ev.value("type", std::string{}) == kUserDataUsageMeasures) {
            index = i;
            break;
        }
    }
    if (!index.has_value()) {
        return std::monostate{};
    }
    const auto& event = (*events)[*index];
    const std::string at = "/eventList/" + std::to_string(*index);

    if (const auto it = event.find("measurementTypes"); it != event.end() && it->is_array()) {
        for (const auto& m : *it) {
            if (m != "VOLUME_MEASUREMENT") {
                return reject(at + "/measurementTypes",
                              "only VOLUME_MEASUREMENT is supported by this UPF");
            }
        }
    }
    if (const auto it = event.find("granularityOfMeasurement");
        it != event.end() && *it != "PER_SESSION") {
        return reject(at + "/granularityOfMeasurement",
                      "only PER_SESSION is supported by this UPF");
    }
    if (event.contains("appIds") || event.contains("trafficFilters")) {
        return reject(at + (event.contains("appIds") ? "/appIds" : "/trafficFilters"),
                      "per-application and per-flow measurement are not supported by this UPF");
    }

    Plan plan;
    plan.immediate = event.value("immediateFlag", false);
    plan.notify_uri = sub.value("eventNotifyUri", std::string{});
    plan.correlation_id = sub.value("notifyCorrelationId", std::string{});

    if (sub.value("anyUe", false)) {
        return reject("/anyUe", "this UPF reports one session, selected by ueIpAddress");
    }
    const auto ue_ip = sub.find("ueIpAddress");
    if (ue_ip == sub.end() || !ue_ip->is_object() || !ue_ip->contains("ipv4Addr") ||
        !(*ue_ip)["ipv4Addr"].is_string()) {
        return reject("/ueIpAddress",
                      "this UPF selects the session by ueIpAddress.ipv4Addr, which is required");
    }
    const auto ipv4 = parse_ipv4((*ue_ip)["ipv4Addr"].get<std::string>());
    if (!ipv4.has_value()) {
        return reject("/ueIpAddress/ipv4Addr", "not an IPv4 address");
    }
    plan.ue_ipv4 = *ipv4;

    const auto mode = sub.find("eventReportingMode");
    const std::string trigger = (mode != sub.end() && mode->is_object())
                                    ? mode->value("trigger", std::string{})
                                    : std::string{};
    if (trigger == "ONE_TIME") {
        plan.trigger = Trigger::kOneTime;
    } else if (trigger == "PERIODIC") {
        plan.trigger = Trigger::kPeriodic;
        const auto period = mode->find("repPeriod");
        if (period == mode->end() || !period->is_number_integer() || period->get<long>() <= 0) {
            return reject("/eventReportingMode/repPeriod",
                          "a PERIODIC trigger needs a positive repPeriod");
        }
        plan.rep_period = std::chrono::seconds(period->get<long>());
    } else {
        return reject("/eventReportingMode/trigger",
                      "only ONE_TIME and PERIODIC are supported by this UPF");
    }
    if (const auto it = mode->find("maxReports"); it != mode->end()) {
        if (!it->is_number_integer() || it->get<int>() <= 0) {
            return reject("/eventReportingMode/maxReports", "must be a positive integer");
        }
        plan.max_reports = it->get<int>();
    }
    if (const auto it = mode->find("expiry"); it != mode->end()) {
        const auto t = it->is_string() ? parse_date_time(it->get<std::string>()) : std::nullopt;
        if (!t.has_value()) {
            return reject("/eventReportingMode/expiry",
                          "not a UTC DateTime (YYYY-MM-DDThh:mm:ss[.f]Z) this UPF can read");
        }
        plan.expiry = t;
    }
    for (const auto* key : {"supi", "dnn", "snssai"}) {
        if (const auto it = sub.find(key); it != sub.end()) {
            (std::string(key) == "supi"  ? plan.supi
             : std::string(key) == "dnn" ? plan.dnn
                                         : plan.snssai) = *it;
        }
    }
    return plan;
}

std::string traffic_volume(std::uint64_t octets) {
    return std::to_string(octets) + " B";
}

std::string date_time(Clock::time_point t) {
    const std::time_t tt = Clock::to_time_t(t);
    std::tm tm{};
    gmtime_r(&tt, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::optional<Clock::time_point> parse_date_time(const std::string& s) {
    std::tm tm{};
    int consumed = 0;
    if (std::sscanf(s.c_str(),
                    "%4d-%2d-%2dT%2d:%2d:%2d%n",
                    &tm.tm_year,
                    &tm.tm_mon,
                    &tm.tm_mday,
                    &tm.tm_hour,
                    &tm.tm_min,
                    &tm.tm_sec,
                    &consumed) != 6) {
        return std::nullopt;
    }
    std::string rest = s.substr(static_cast<std::size_t>(consumed));
    if (!rest.empty() && rest[0] == '.') {
        const auto end = rest.find_first_not_of("0123456789", 1);
        rest = end == std::string::npos ? std::string{} : rest.substr(end);
    }
    if (rest != "Z" && rest != "+00:00") {
        return std::nullopt; // other offsets are not read; disclosed in the header
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    const std::time_t tt = timegm(&tm);
    if (tt == static_cast<std::time_t>(-1)) {
        return std::nullopt;
    }
    return Clock::from_time_t(tt);
}

json notification_item(const Plan& plan,
                       const usage::Volumes& volumes,
                       Clock::time_point now,
                       Clock::time_point start) {
    json item{
        {"eventType", kUserDataUsageMeasures},
        {"ueIpv4Addr", ipv4_string(plan.ue_ipv4)},
        {"timeStamp", date_time(now)},
        {"startTime", date_time(start)},
        {"userDataUsageMeasurements",
         json::array({json{{"volumeMeasurement",
                            {{"totalVolume", traffic_volume(volumes.total)},
                             {"ulVolume", traffic_volume(volumes.uplink)},
                             {"dlVolume", traffic_volume(volumes.downlink)}}}}})},
    };
    if (!plan.supi.is_null()) {
        item["supi"] = plan.supi;
    }
    if (!plan.dnn.is_null()) {
        item["dnn"] = plan.dnn;
    }
    if (!plan.snssai.is_null()) {
        item["snssai"] = plan.snssai;
    }
    return item;
}

json notification_data(const Plan& plan, json item) {
    return json{{"notificationItems", json::array({std::move(item)})},
                {"correlationId", plan.correlation_id}};
}

void Reporter::add(const std::string& subscription_id, Plan plan, Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    Entry e;
    e.start = now;
    // ONE_TIME without immediateFlag is due at once too: there is nothing else to wait for.
    e.next = (plan.trigger == Trigger::kPeriodic && !plan.immediate) ? now + plan.rep_period : now;
    e.plan = std::move(plan);
    entries_[subscription_id] = std::move(e);
}

void Reporter::remove(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.erase(subscription_id);
}

bool Reporter::last_after_send(const Entry& e) const {
    return e.plan.trigger == Trigger::kOneTime ||
           (e.plan.max_reports.has_value() && e.sent >= *e.plan.max_reports);
}

std::vector<Reporter::Due> Reporter::due(Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Due> out;
    for (auto it = entries_.begin(); it != entries_.end();) {
        auto& e = it->second;
        if (e.plan.expiry.has_value() && now >= *e.plan.expiry) {
            out.push_back(Due{it->first, e.plan, e.start, true, true});
            it = entries_.erase(it);
            continue;
        }
        if (now < e.next) {
            ++it;
            continue;
        }
        ++e.sent;
        const bool last = last_after_send(e);
        out.push_back(Due{it->first, e.plan, e.start, last, false});
        if (last) {
            it = entries_.erase(it);
            continue;
        }
        e.next = now + e.plan.rep_period;
        ++it;
    }
    return out;
}

bool Reporter::count_report(const std::string& subscription_id, Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(subscription_id);
    if (it == entries_.end()) {
        return false;
    }
    auto& e = it->second;
    ++e.sent;
    if (last_after_send(e)) {
        entries_.erase(it);
        return false;
    }
    e.next = now + e.plan.rep_period;
    return true;
}

std::size_t Reporter::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

std::uint32_t SessionByUeIp::key(const Ipv4& a) {
    return (static_cast<std::uint32_t>(a[0]) << 24) | (static_cast<std::uint32_t>(a[1]) << 16) |
           (static_cast<std::uint32_t>(a[2]) << 8) | a[3];
}

void SessionByUeIp::put(const Ipv4& ue_ipv4, std::uint32_t teid) {
    std::lock_guard<std::mutex> lock(mutex_);
    teid_by_ip_[key(ue_ipv4)] = teid;
}

std::optional<std::uint32_t> SessionByUeIp::get(const Ipv4& ue_ipv4) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = teid_by_ip_.find(key(ue_ipv4));
    if (it == teid_by_ip_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void SessionByUeIp::remove_teid(std::uint32_t teid) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::erase_if(teid_by_ip_, [teid](const auto& kv) { return kv.second == teid; });
}

} // namespace upf::usage_exposure
