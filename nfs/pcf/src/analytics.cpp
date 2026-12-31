#include "analytics.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace pcf::analytics {

using nlohmann::json;

namespace {
constexpr const char* kSubscriptions = "/nnwdaf-eventssubscription/v1/subscriptions";
constexpr const char* kEvent = "ABNORMAL_BEHAVIOUR";

// What TS 29.520 ExceptionId has.
const std::set<std::string> kExceptions{"UNEXPECTED_UE_LOCATION",
                                        "UNEXPECTED_LONG_LIVE_FLOW",
                                        "UNEXPECTED_LARGE_RATE_FLOW",
                                        "UNEXPECTED_WAKEUP",
                                        "SUSPICION_OF_DDOS_ATTACK",
                                        "WRONG_DESTINATION_ADDRESS",
                                        "TOO_FREQUENT_SERVICE_ACCESS",
                                        "UNEXPECTED_RADIO_LINK_FAILURES",
                                        "PING_PONG_ACROSS_CELLS"};
} // namespace

std::optional<double> bit_rate(const std::string& text) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    static const std::map<std::string, double> kUnits{
        {" bps", 1}, {" Kbps", 1e3}, {" Mbps", 1e6}, {" Gbps", 1e9}, {" Tbps", 1e12}};
    const auto unit = kUnits.find(end);
    if (end == text.c_str() || unit == kUnits.end() || !std::isfinite(value) || value < 0) {
        return std::nullopt;
    }
    return value * unit->second;
}

tl::expected<Actions, std::string> parse(const json& config) {
    Actions actions;
    const auto fail = [&actions](const std::string& why) {
        return tl::make_unexpected("analytics_actions[" + std::to_string(actions.size()) +
                                   "]: " + why);
    };
    for (const auto& entry : config.value("analytics_actions", json::array())) {
        try {
            Action a;
            a.exception = entry.at("excepId").get<std::string>();
            a.min_level = entry.at("minLevel").get<std::int64_t>();
            a.min_confidence = entry.at("minConfidence").get<std::int64_t>();
            a.dnns = entry.at("dnns").get<std::set<std::string>>();
            a.hold = std::chrono::seconds(entry.at("holdSeconds").get<std::int64_t>());
            if (!kExceptions.contains(a.exception)) {
                return fail("unknown excepId " + a.exception);
            }
            // TS 23.288 6.7.5.1: a request for any UE names the DNN (or slice, area, application).
            if (a.dnns.empty()) {
                return fail("dnns must name at least one DNN");
            }
            if (a.hold.count() < 1 || a.min_confidence < 0 || a.min_confidence > 100) {
                return fail("holdSeconds must be at least 1 and minConfidence a percentage");
            }
            if (const auto it = entry.find("maxSessionAmbr"); it != entry.end()) {
                for (const char* direction : {"uplink", "downlink"}) {
                    if (!bit_rate(it->at(direction).get<std::string>()).value_or(0)) {
                        return fail(std::string("maxSessionAmbr.") + direction +
                                    " must be a rate above 0, such as \"5 Mbps\"");
                    }
                }
                a.max_ambr = *it;
            }
            actions.push_back(std::move(a));
        } catch (const json::exception& e) {
            return fail(e.what());
        }
    }
    return actions;
}

json limited(json sess_rules, const json& max_ambr) {
    if (!sess_rules.is_object() || !max_ambr.is_object()) {
        return sess_rules;
    }
    for (auto& rule : sess_rules) {
        auto& ambr = rule["authSessAmbr"];
        for (const char* direction : {"uplink", "downlink"}) {
            const auto now = ambr.is_object() ? bit_rate(ambr.value(direction, "")) : std::nullopt;
            const auto most = bit_rate(max_ambr.value(direction, ""));
            if (most && (!now || *now > *most)) {
                ambr[direction] = max_ambr.at(direction);
            }
        }
    }
    return sess_rules;
}

Service::Service(Actions actions,
                 Settings settings,
                 Send send,
                 PoliciesOf policies_of,
                 RulesOf rules_of,
                 Push push)
    : actions_(std::make_shared<const Actions>(std::move(actions))), settings_(std::move(settings)),
      notif_id_(sbi_core::generate_uuid_v4()), send_(std::move(send)),
      policies_of_(std::move(policies_of)), rules_of_(std::move(rules_of)), push_(std::move(push)) {
    if (!settings_.nwdaf_base_url.empty()) {
        worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
    }
}

void Service::take(Actions actions) {
    actions_.store(std::make_shared<const Actions>(std::move(actions)));
    {
        const std::lock_guard lock(mutex_);
        other_actions_ = true;
    }
    changed_.notify_all();
}

bool Service::on_notification(const json& notifications) {
    bool ours = false;
    const auto now = Clock::now();
    const auto actions = this->actions();
    std::vector<Key> started;
    for (const auto& note :
         notifications.is_array() ? notifications : json::array({notifications})) {
        if (note.value("notifCorrId", "") != notif_id_) {
            continue;
        }
        ours = true;
        for (const auto& event : note.value("eventNotifications", json::array())) {
            for (const auto& found : event.value("abnorBehavrs", json::array())) {
                const auto& exception = found.at("excep");
                const auto level = exception.value("excepLevel", std::int64_t{0});
                const auto confidence = found.value("confidence", std::int64_t{0});
                for (const auto& action : *actions) {
                    if (action.exception != exception.value("excepId", "") ||
                        level < action.min_level || confidence < action.min_confidence) {
                        continue;
                    }
                    // Without a DNN in the report: every DNN of the action.
                    auto dnns = action.dnns;
                    if (const auto dnn = found.value("dnn", std::string{}); !dnn.empty()) {
                        dnns = action.dnns.contains(dnn) ? std::set{dnn} : std::set<std::string>{};
                    }
                    for (const auto& supi : found.value("supis", std::vector<std::string>{})) {
                        for (const auto& dnn : dnns) {
                            const std::lock_guard lock(mutex_);
                            const auto [it, is_new] = limits_.try_emplace({supi, dnn});
                            auto& limit = it->second;
                            const auto before = limit.max_ambr;
                            if (!action.max_ambr.is_null()) {
                                limit.max_ambr =
                                    limit.max_ambr.is_null()
                                        ? action.max_ambr
                                        : limited({{"r", {{"authSessAmbr", limit.max_ambr}}}},
                                                  action.max_ambr)["r"]["authSessAmbr"];
                            }
                            limit.until = std::max(limit.until, now + action.hold);
                            if (is_new) {
                                ++limits_started_;
                                if (settings_.on_limit) {
                                    settings_.on_limit();
                                }
                                spdlog::warn("pcf: the NWDAF reports {} level {} (confidence {}%) "
                                             "for {} on {} -- {}",
                                             action.exception,
                                             level,
                                             confidence,
                                             supi,
                                             dnn,
                                             limit.max_ambr.is_null()
                                                 ? "no limit is configured for it"
                                                 : "its sessions are limited to " +
                                                       limit.max_ambr.dump());
                            }
                            if (limit.max_ambr != before) {
                                started.push_back(it->first);
                            }
                        }
                    }
                }
            }
        }
    }
    for (const auto& key : started) {
        for (const auto& id : policies_of_(key.first, key.second)) {
            const std::lock_guard lock(mutex_);
            to_push_[id] = key;
        }
    }
    changed_.notify_all();
    return ours;
}

json Service::apply(const std::string& supi, const std::string& dnn, json sess_rules) {
    const std::lock_guard lock(mutex_);
    const auto it = limits_.find({supi, dnn});
    return it == limits_.end() ? sess_rules : limited(std::move(sess_rules), it->second.max_ambr);
}

void Service::policy_changed(const std::string& sm_policy_id,
                             const std::string& supi,
                             const std::string& dnn) {
    const std::lock_guard lock(mutex_);
    if (limits_.contains({supi, dnn})) {
        to_push_[sm_policy_id] = {supi, dnn};
        changed_.notify_all();
    }
}

bool Service::push(const std::string& sm_policy_id, const Key& key) {
    const auto rules = rules_of_(sm_policy_id);
    if (!rules.has_value() || rules->empty()) {
        return true; // ended, or it has no session rule to limit
    }
    return push_(sm_policy_id, apply(key.first, key.second, *rules));
}

bool Service::subscribe() {
    json exceptions = json::array();
    std::set<std::string> dnns;
    for (const auto& action : *actions()) {
        exceptions.push_back({{"excepId", action.exception}, {"excepLevel", action.min_level}});
        dnns.insert(action.dnns.begin(), action.dnns.end());
    }
    const json body{{"eventSubscriptions",
                     json::array({{{"event", kEvent},
                                   {"tgtUe", {{"anyUe", true}}},
                                   {"dnns", dnns},
                                   {"excepRequs", exceptions}}})},
                    {"notificationURI", settings_.notification_uri},
                    {"notifCorrId", notif_id_}};
    const auto send = [&](const char* method, const std::string& url) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        return send_(std::move(req));
    };
    if (!subscription_.empty()) {
        const auto resp = send("PUT", subscription_);
        if (resp.has_value() && (resp->status == 200 || resp->status == 204)) {
            return true;
        }
        if (resp.has_value() && resp->status == 404) {
            subscription_.clear();
        }
    }
    if (subscription_.empty()) {
        const auto resp = send("POST", settings_.nwdaf_base_url + kSubscriptions);
        if (resp.has_value() && resp->status == 201) {
            if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
                subscription_ = it->second.starts_with('/') ? settings_.nwdaf_base_url + it->second
                                                            : it->second;
                spdlog::info("pcf: subscribed to {} at the NWDAF ({})", kEvent, subscription_);
                return true;
            }
        }
        spdlog::warn("pcf: no subscription to {} at the NWDAF ({}); it is tried again, the "
                     "sessions keep their own policy",
                     kEvent,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
    return false;
}

void Service::unsubscribe() {
    if (!subscription_.empty()) {
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = subscription_;
        static_cast<void>(send_(std::move(req)));
        subscription_.clear();
    }
}

void Service::run(const std::stop_token& stop) {
    auto next_subscribe = Clock::time_point::min();
    while (!stop.stop_requested()) {
        if (Clock::now() >= next_subscribe) {
            if (actions()->empty()) {
                unsubscribe();
                next_subscribe = Clock::time_point::max();
            } else {
                next_subscribe = Clock::now() + (subscribe() ? settings_.resync : settings_.retry);
            }
        }
        std::vector<Key> ended;
        std::map<std::string, Key> work;
        {
            std::unique_lock lock(mutex_);
            auto wake = next_subscribe;
            for (const auto& [key, limit] : limits_) {
                wake = std::min(wake, limit.until);
            }
            changed_.wait_until(
                lock, stop, wake, [this] { return !to_push_.empty() || other_actions_; });
            if (std::exchange(other_actions_, false)) {
                next_subscribe = Clock::time_point::min();
            }
            const auto now = Clock::now();
            for (auto it = limits_.begin(); it != limits_.end();) {
                if (it->second.until <= now) {
                    if (!it->second.max_ambr.is_null()) {
                        ended.push_back(it->first);
                    }
                    it = limits_.erase(it);
                } else {
                    ++it;
                }
            }
            work.swap(to_push_);
        }
        for (const auto& key : ended) {
            spdlog::info("pcf: nothing abnormal of {} on {} any more, its sessions get their own "
                         "rules back",
                         key.first,
                         key.second);
            for (auto& id : policies_of_(key.first, key.second)) {
                work[std::move(id)] = key;
            }
        }
        bool failed = false;
        for (const auto& [id, key] : work) {
            if (stop.stop_requested()) {
                break;
            }
            if (!push(id, key)) {
                spdlog::warn("pcf: the SMF of SM policy {} did not take its session rules; they "
                             "are sent again",
                             id);
                const std::lock_guard lock(mutex_);
                to_push_.try_emplace(id, key);
                failed = true;
            }
        }
        if (failed) {
            std::unique_lock lock(mutex_);
            changed_.wait_for(lock, stop, settings_.retry, [] { return false; });
        }
    }
    unsubscribe();
}

} // namespace pcf::analytics
