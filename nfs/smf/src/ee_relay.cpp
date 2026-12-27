#include "ee_relay.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>

namespace smf::ee {

namespace {

using nlohmann::json;

bool has_event(const json& sub, const std::string& event) {
    const auto it = sub.find("eventSubs");
    if (it == sub.end() || !it->is_array()) {
        return false;
    }
    return std::any_of(it->begin(), it->end(), [&](const json& e) {
        return e.is_object() && e.value("event", std::string{}) == event;
    });
}

// UpfEventTrigger from NotificationMethod (TS29508 1114: PERIODIC, ONE_TIME, ON_EVENT_DETECTION).
std::string upf_trigger(const json& sub) {
    const auto method = sub.value("notifMethod", std::string{});
    if (method == "PERIODIC" || method == "ONE_TIME") {
        return method;
    }
    return "CONTINUOUS";
}

} // namespace

SessionInfo session_info(const std::string& sm_context_ref, const json& ctx) {
    SessionInfo s;
    s.sm_context_ref = sm_context_ref;
    s.supi = ctx.value("supi", std::string{});
    s.pdu_session_id = ctx.value("pduSessionId", 0);
    s.dnn = ctx.value("dnn", std::string{});
    if (const auto it = ctx.find("sNssai"); it != ctx.end()) {
        s.snssai = *it;
    }
    s.ue_ipv4 = ctx.value("ueIpv4", std::string{});
    s.ue_ipv6_prefix = ctx.value("ueIpv6Prefix", std::string{});
    s.upf_ip = ctx.value("upfIp", std::string{});
    if (s.upf_ip.contains(':')) { // ADR-0924: the I-SMF's; this SMF has the anchor UPF
        s.upf_ip = ctx.value("anchor", json::object()).value("upfIp", std::string{});
    }
    return s;
}

bool targets(const json& sub, const SessionInfo& s) {
    const auto supi = sub.value("supi", std::string{});
    if (supi.empty() ? !sub.value("anyUeInd", false) : supi != s.supi) {
        return false;
    }
    if (const auto it = sub.find("dnn"); it != sub.end() && *it != s.dnn) {
        return false;
    }
    if (const auto it = sub.find("snssai");
        it != sub.end() && !s.snssai.is_null() && *it != s.snssai) {
        return false;
    }
    if (const auto it = sub.find("pduSeId"); it != sub.end() && *it != s.pdu_session_id) {
        return false;
    }
    return true;
}

bool expired(const json& sub, std::chrono::system_clock::time_point now) {
    const auto it = sub.find("expiry");
    if (it == sub.end()) {
        return false;
    }
    const auto at = sbi_core::parse_rfc3339(it->get<std::string>());
    return !at.has_value() || *at <= now;
}

std::vector<Notification> session_event_notifications(const std::vector<json>& subs,
                                                      const std::string& event,
                                                      const SessionInfo& s,
                                                      const std::string& timestamp) {
    std::vector<Notification> out;
    for (const auto& sub : subs) {
        if (!sub.is_object() || !has_event(sub, event) || !targets(sub, s)) {
            continue;
        }
        json n{{"event", event},
               {"timeStamp", timestamp},
               {"supi", s.supi},
               {"pduSeId", s.pdu_session_id},
               {"dnn", s.dnn}};
        n.update(s.more);
        if (!s.snssai.is_null()) {
            n["snssai"] = s.snssai;
        }
        if (!s.ue_ipv4.empty()) {
            n["ipv4Addr"] = s.ue_ipv4;
        }
        if (!s.ue_ipv6_prefix.empty()) {
            n["ipv6Prefixes"] = json::array({s.ue_ipv6_prefix});
        }
        if (!s.ue_ipv4.empty() || !s.ue_ipv6_prefix.empty()) {
            n["pduSessType"] = s.ue_ipv6_prefix.empty() ? "IPV4"
                               : s.ue_ipv4.empty()      ? "IPV6"
                                                        : "IPV4V6";
        }
        Notification notification{.uri = sub.value("notifUri", std::string{}),
                                  .body = json{{"notifId", sub.value("notifId", std::string{})},
                                               {"eventNotifs", json::array({std::move(n)})}},
                                  .sub_id = sub.value("subId", std::string{}),
                                  .max_reports = std::nullopt};
        // With UPF_EVENT the UPF counts (upf_subscription_bodies).
        if (const auto it = sub.find("maxReportNbr"); it != sub.end() && !has_upf_event(sub)) {
            notification.max_reports = it->get<std::int64_t>();
        }
        out.push_back(std::move(notification));
    }
    return out;
}

bool has_upf_event(const json& sub) {
    return sub.is_object() && has_event(sub, kUpfEvent);
}

std::optional<Rejection> check_upf_event_subscription(const json& sub) {
    if (!has_upf_event(sub)) {
        return std::nullopt;
    }
    if (sub.value("supi", std::string{}).empty()) {
        return Rejection{sub.contains("anyUeInd") ? "/anyUeInd" : "/supi",
                         "UPF_EVENT is relayed for one UE, identified by supi"};
    }
    const auto& subs = sub.at("eventSubs");
    for (std::size_t i = 0; i < subs.size(); ++i) {
        const auto& e = subs[i];
        if (e.value("event", std::string{}) != kUpfEvent) {
            continue;
        }
        const auto it = e.find("upfEvents");
        if (it == e.end() || !it->is_array() || it->empty()) {
            return Rejection{"/eventSubs/" + std::to_string(i) + "/upfEvents",
                             "a UPF_EVENT subscription needs at least one UPF event"};
        }
    }
    return std::nullopt;
}

std::vector<json> upf_subscription_bodies(const json& sub, const SessionInfo& s) {
    std::vector<json> out;
    if ((s.ue_ipv4.empty() && s.ue_ipv6_prefix.empty()) || !has_upf_event(sub)) {
        return out;
    }
    // IpAddr is one address; either finds the session at the UPF.
    const json ue_ip =
        s.ue_ipv4.empty() ? json{{"ipv6Prefix", s.ue_ipv6_prefix}} : json{{"ipv4Addr", s.ue_ipv4}};
    json mode{{"trigger", upf_trigger(sub)}};
    if (const auto it = sub.find("repPeriod"); it != sub.end()) {
        mode["repPeriod"] = *it;
    }
    if (const auto it = sub.find("maxReportNbr"); it != sub.end()) {
        mode["maxReports"] = *it;
    }
    if (const auto it = sub.find("expiry"); it != sub.end()) {
        mode["expiry"] = *it;
    }
    const bool immediate = sub.value("ImmeRep", false);
    for (const auto& e : sub.at("eventSubs")) {
        if (e.value("event", std::string{}) != kUpfEvent || !e.contains("upfEvents")) {
            continue;
        }
        json events = e.at("upfEvents");
        if (immediate) {
            for (auto& ev : events) {
                if (!ev.contains("immediateFlag")) {
                    ev["immediateFlag"] = true;
                }
            }
        }
        json upf_sub{{"eventList", std::move(events)},
                     {"eventNotifyUri", sub.value("notifUri", std::string{})},
                     {"notifyCorrelationId", sub.value("notifId", std::string{})},
                     {"eventReportingMode", mode},
                     {"ueIpAddress", ue_ip},
                     {"supi", s.supi},
                     {"dnn", s.dnn}};
        if (const auto it = sub.find("nfId"); it != sub.end()) {
            upf_sub["nfId"] = *it;
        }
        if (!s.snssai.is_null()) {
            upf_sub["snssai"] = s.snssai;
        }
        out.push_back(json{{"subscription", std::move(upf_sub)}});
    }
    return out;
}

std::optional<std::string> nupf_ee_base(const json& search_result, const std::string& upf_ip) {
    const auto it = search_result.find("nfInstances");
    if (it == search_result.end() || !it->is_array()) {
        return std::nullopt;
    }
    std::optional<std::string> first;
    for (const auto& inst : *it) {
        const auto services = inst.find("nfServices");
        if (services == inst.end() || !services->is_array()) {
            continue;
        }
        for (const auto& svc : *services) {
            if (svc.value("serviceName", std::string{}) != "nupf-ee") {
                continue;
            }
            const auto eps = svc.find("ipEndPoints");
            if (eps == svc.end() || !eps->is_array() || eps->empty()) {
                continue;
            }
            const auto& ep = (*eps)[0];
            if (!ep.contains("ipv4Address") || !ep.contains("port")) {
                continue;
            }
            const auto base = svc.value("scheme", std::string{"https"}) + "://" +
                              ep.at("ipv4Address").get<std::string>() + ":" +
                              std::to_string(ep.at("port").get<int>());
            const auto addrs = inst.find("ipv4Addresses");
            if (!upf_ip.empty() && addrs != inst.end() && addrs->is_array() &&
                std::find(addrs->begin(), addrs->end(), upf_ip) != addrs->end()) {
                return base;
            }
            if (!first.has_value()) {
                first = base;
            }
        }
    }
    return first;
}

void UpfLinks::add(const std::string& sub_id, Link link) {
    std::lock_guard<std::mutex> lock(mutex_);
    by_sub_[sub_id].push_back(std::move(link));
}

std::vector<UpfLinks::Link> UpfLinks::take_subscription(const std::string& sub_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = by_sub_.find(sub_id);
    if (it == by_sub_.end()) {
        return {};
    }
    auto out = std::move(it->second);
    by_sub_.erase(it);
    return out;
}

std::vector<UpfLinks::Link> UpfLinks::take_session(const std::string& sm_context_ref) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Link> out;
    for (auto& [sub_id, links] : by_sub_) {
        std::erase_if(links, [&](Link& l) {
            if (l.sm_context_ref != sm_context_ref) {
                return false;
            }
            out.push_back(std::move(l));
            return true;
        });
    }
    return out;
}

Dispatcher::Dispatcher(std::size_t capacity)
    : capacity_(capacity), worker_([this](std::stop_token stop) { run(stop); }) {}

Dispatcher::~Dispatcher() {
    worker_.request_stop();
    cv_.notify_all();
}

bool Dispatcher::post(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (tasks_.size() >= capacity_) {
            return false;
        }
        tasks_.push_back(std::move(task));
    }
    cv_.notify_one();
    return true;
}

void Dispatcher::run(std::stop_token stop) {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, stop, [this] { return !tasks_.empty(); });
            if (stop.stop_requested()) {
                return;
            }
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        task();
    }
}

} // namespace smf::ee
