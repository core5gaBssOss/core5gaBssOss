#include "usage_exposure.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <charconv>
#include <cstdio>
#include <ctime>

namespace upf::usage_exposure {

namespace {

using nlohmann::json;

Rejection reject(std::string pointer, std::string reason) {
    return Rejection{"/subscription" + pointer, std::move(reason)};
}

// An IpAddr of TS29571_CommonData.yaml, exactly one of ipv4Addr, ipv6Addr and ipv6Prefix.
std::variant<pfcp_core::UeAddresses, Rejection> selected_address(const json& ip) {
    const auto text = [&ip](const char* name) {
        const auto it = ip.find(name);
        return it != ip.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    pfcp_core::UeAddresses ue;
    if (const auto v4 = text("ipv4Addr"); !v4.empty()) {
        if (inet_pton(AF_INET, v4.c_str(), ue.ipv4.emplace().data()) != 1) {
            return reject("/ueIpAddress/ipv4Addr", "not an IPv4 address");
        }
        return ue;
    }
    const bool is_prefix = ip.contains("ipv6Prefix");
    const std::string member = is_prefix ? "ipv6Prefix" : "ipv6Addr";
    auto v6 = text(member.c_str());
    if (v6.empty()) {
        return reject("/ueIpAddress", "this UPF selects the session by the UE's IP address");
    }
    if (is_prefix) {
        const auto slash = v6.find('/');
        int length = 0;
        if (slash != std::string::npos) {
            const char* const end = v6.data() + v6.size();
            const auto [stop, error] = std::from_chars(v6.data() + slash + 1, end, length);
            length = error == std::errc{} && stop == end ? length : 0;
        }
        if (length < 64 || length > 128) {
            return reject("/ueIpAddress/ipv6Prefix", "a session has a /64 prefix");
        }
        v6.resize(slash);
    }
    if (inet_pton(AF_INET6, v6.c_str(), ue.ipv6_prefix.emplace().data()) != 1) {
        return reject("/ueIpAddress/" + member, "not an IPv6 address");
    }
    std::fill(ue.ipv6_prefix->begin() + 8, ue.ipv6_prefix->end(), std::uint8_t{0});
    return ue;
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
        it != event.end() && *it != "PER_SESSION" && *it != "PER_FLOW") {
        return reject(at + "/granularityOfMeasurement",
                      "only PER_SESSION and PER_FLOW are supported by this UPF");
    }
    if (event.contains("appIds") || event.contains("trafficFilters")) {
        return reject(at + (event.contains("appIds") ? "/appIds" : "/trafficFilters"),
                      "this UPF measures the flows of the session's PDRs, not chosen ones");
    }

    Plan plan;
    plan.immediate = event.value("immediateFlag", false);
    plan.per_flow = event.value("granularityOfMeasurement", json()) == "PER_FLOW";
    plan.notify_uri = sub.value("eventNotifyUri", std::string{});
    plan.correlation_id = sub.value("notifyCorrelationId", std::string{});

    if (sub.value("anyUe", false)) {
        return reject("/anyUe", "this UPF reports one session, selected by ueIpAddress");
    }
    const auto ue_ip = sub.find("ueIpAddress");
    if (ue_ip == sub.end() || !ue_ip->is_object()) {
        return reject("/ueIpAddress", "this UPF selects the session by the UE's IP address");
    }
    auto ue = selected_address(*ue_ip);
    if (auto* const rejection = std::get_if<Rejection>(&ue); rejection != nullptr) {
        return std::move(*rejection);
    }
    plan.ue = std::get<pfcp_core::UeAddresses>(ue);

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
                       const Measured& measured,
                       Clock::time_point now,
                       Clock::time_point start) {
    const auto measurement = [](const usage::Volumes& volumes) {
        return json{{"volumeMeasurement",
                     {{"totalVolume", traffic_volume(volumes.total)},
                      {"ulVolume", traffic_volume(volumes.uplink)},
                      {"dlVolume", traffic_volume(volumes.downlink)}}}};
    };
    json item{
        {"eventType", kUserDataUsageMeasures},
        {"timeStamp", date_time(now)},
        {"startTime", date_time(start)},
        {"userDataUsageMeasurements", json::array({measurement(measured.session)})},
    };
    for (const auto& [description, volumes] : measured.flows) {
        if (plan.per_flow && volumes.total > 0) {
            auto one = measurement(volumes);
            one["flowInfo"] = {{"flowDescription", description}};
            item["userDataUsageMeasurements"].push_back(std::move(one));
        }
    }
    std::array<char, INET6_ADDRSTRLEN> text{};
    if (plan.ue.ipv4.has_value()) {
        inet_ntop(AF_INET, plan.ue.ipv4->data(), text.data(), text.size());
        item["ueIpv4Addr"] = text.data();
    } else if (plan.ue.ipv6_prefix.has_value()) {
        inet_ntop(AF_INET6, plan.ue.ipv6_prefix->data(), text.data(), text.size());
        item["ueIpv6Prefix"] = std::string(text.data()) + "/64";
    }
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

void SessionByUeIp::put(const pfcp_core::UeAddresses& ue, std::uint32_t teid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& known = addresses_by_teid_[teid];
    teid_by_address_.remove(known, teid);
    known = ue;
    teid_by_address_.put(ue, teid);
}

std::optional<std::uint32_t> SessionByUeIp::get(const pfcp_core::UeAddresses& ue) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ue.ipv4.has_value()) {
        return teid_by_address_.find(*ue.ipv4);
    }
    return ue.ipv6_prefix.has_value() ? teid_by_address_.find(*ue.ipv6_prefix) : std::nullopt;
}

void SessionByUeIp::remove_teid(std::uint32_t teid) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = addresses_by_teid_.find(teid);
    if (it != addresses_by_teid_.end()) {
        teid_by_address_.remove(it->second, teid);
        addresses_by_teid_.erase(it);
    }
}

} // namespace upf::usage_exposure
