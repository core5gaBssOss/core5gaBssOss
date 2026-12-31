#include "influence_service.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <vector>

namespace pcf::influence {
namespace {

using nlohmann::json;

std::string key_of(const std::string& res_uri, const std::string& sm_policy_id) {
    return "influence:" + res_uri + "|" + sm_policy_id;
}

} // namespace

Service::Service(Policies policies,
                 Settings settings,
                 SmPolicyStore& sm_policies,
                 AppSessionBindings& bindings,
                 Send send,
                 Push push)
    : policies_(std::make_shared<const Policies>(std::move(policies))),
      settings_(std::move(settings)), notif_id_(sbi_core::generate_uuid_v4()),
      sm_policies_(sm_policies), bindings_(bindings), send_(std::move(send)),
      push_(std::move(push)) {
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

std::shared_ptr<const Policies> Service::policies() const {
    return policies_.load();
}

void Service::take(Policies policies) {
    std::vector<std::string> uris;
    {
        const std::lock_guard one_at_a_time(create_);
        policies_.store(std::make_shared<const Policies>(std::move(policies)));
        for (const auto& [uri, data] : data_.all()) {
            uris.push_back(uri);
        }
    }
    {
        const std::lock_guard lock(mutex_);
        changed_uris_.insert(uris.begin(), uris.end());
        other_policies_ = true;
    }
    changed_.notify_all();
}

std::optional<Policy> Service::policy_of(const std::string& sm_policy_id) const {
    const auto control = sm_policies_.get(sm_policy_id);
    if (!control.has_value() || !control->contains("context")) {
        return std::nullopt;
    }
    const auto& context = control->at("context");
    const auto now = policies();
    const auto* policy =
        policy_for(*now, context.value("dnn", std::string{}), context.value("sliceInfo", json()));
    return policy == nullptr ? std::nullopt : std::optional(*policy);
}

json Service::rules_for(const std::string& res_uri, const json& context) const {
    const auto data = data_.get(res_uri);
    const auto now = policies();
    const auto* policy =
        policy_for(*now, context.value("dnn", std::string{}), context.value("sliceInfo", json()));
    if (!data.has_value() || policy == nullptr || !applies(*data, context)) {
        return json::object();
    }
    auto rules = decision_for(*policy, res_uri, *data);
    if (!rules.has_value()) {
        spdlog::warn("pcf: influence data {} has no effect: {}", res_uri, rules.error());
        return json::object();
    }
    return std::move(*rules);
}

std::string Service::create_sm_policy(json& control) {
    const std::lock_guard one_at_a_time(create_);
    const auto id = sm_policies_.create(control);
    if (policies()->empty()) {
        return id;
    }
    auto& decision = control["policy"];
    for (const auto& [uri, data] : data_.all()) {
        auto wanted = rules_for(uri, control.at("context"));
        if (wanted.empty()) {
            continue;
        }
        const auto key = key_of(uri, id);
        bindings_.bind(key, id);
        if (auto change = bindings_.change_rules(key, std::move(wanted), decision)) {
            decision.merge_patch(change->decision);
        }
    }
    sm_policies_.put(id, control);
    return id;
}

bool Service::on_notification(const json& notification) {
    if (!notification.is_array() || notification.empty()) {
        return false;
    }
    for (const auto& item : notification) {
        if (!item.is_object() || item.value("notifId", std::string{}) != notif_id_) {
            return false;
        }
    }
    std::vector<std::string> uris;
    {
        const std::lock_guard one_at_a_time(create_);
        uris = data_.apply(notification);
    }
    {
        const std::lock_guard lock(mutex_);
        changed_uris_.insert(uris.begin(), uris.end());
    }
    changed_.notify_all();
    return true;
}

bool Service::subscribe() {
    const auto expiry = std::chrono::system_clock::now() + 3 * settings_.resync;
    const auto collection =
        settings_.udr_base_url + "/nudr-dr/v2/application-data/influenceData/subs-to-notify";
    sbi_core::http2::ClientRequest req;
    req.method = subscription_.empty() ? "POST" : "PUT";
    req.url = subscription_.empty() ? collection : collection + "/" + subscription_;
    req.headers.emplace("content-type", "application/json");
    req.body =
        subscription(
            *policies(), settings_.notification_uri, notif_id_, sbi_core::format_rfc3339(expiry))
            .dump();
    const auto resp = send_(std::move(req));
    if (!resp.has_value() || (resp->status != 200 && resp->status != 201)) {
        spdlog::warn("pcf: no subscription to influence data at the UDR ({}); it is tried again",
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return false;
    }
    if (const auto loc = resp->headers.find("location"); loc != resp->headers.end()) {
        subscription_ = loc->second.substr(loc->second.rfind('/') + 1);
        spdlog::info("pcf: subscribed to influence data at the UDR ({})", subscription_);
    }
    const auto body = json::parse(resp->body, nullptr, false);
    if (!body.is_object()) {
        return false;
    }
    std::vector<std::string> uris;
    {
        const std::lock_guard one_at_a_time(create_);
        uris = data_.replace_all(body.value("immReports", json::array()));
    }
    const std::lock_guard lock(mutex_);
    changed_uris_.insert(uris.begin(), uris.end());
    return true;
}

void Service::unsubscribe() {
    if (subscription_.empty()) {
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = settings_.udr_base_url +
              "/nudr-dr/v2/application-data/influenceData/subs-to-notify/" + subscription_;
    (void)send_(std::move(req));
    subscription_.clear();
}

bool Service::apply(const Work& work) {
    const auto& [uri, sm_policy_id] = work;
    const auto control = sm_policies_.get(sm_policy_id);
    if (!control.has_value()) {
        return true; // its PDU session is gone
    }
    const auto key = key_of(uri, sm_policy_id);
    auto wanted = rules_for(uri, control->value("context", json::object()));
    const bool remove = wanted.empty();
    if (bindings_.sm_policy_of(key) == std::nullopt) {
        if (remove) {
            return true;
        }
        bindings_.bind(key, sm_policy_id);
    }
    const auto update =
        bindings_.change_rules(key, std::move(wanted), control->value("policy", json::object()));
    if (update.has_value()) {
        if (!push_(sm_policy_id, update->decision)) {
            if (sm_policies_.get(sm_policy_id).has_value()) {
                bindings_.restore_rules(key, update->before);
                spdlog::warn("pcf: the SMF of SM policy {} did not take the change of influence "
                             "data {}; it is sent again",
                             sm_policy_id,
                             uri);
                return false;
            }
        } else {
            spdlog::info("pcf: influence data {} {} SM policy {}",
                         uri,
                         remove ? "no longer applies to" : "now applies to",
                         sm_policy_id);
        }
    }
    if (remove || !sm_policies_.get(sm_policy_id).has_value()) {
        bindings_.unbind_app(key);
    }
    return true;
}

void Service::run(const std::stop_token& stop) {
    using Clock = std::chrono::steady_clock;
    auto next_subscribe = Clock::time_point::min();
    std::set<Work> again; // what an SMF did not take
    auto next_again = Clock::time_point::max();
    while (!stop.stop_requested()) {
        if (Clock::now() >= next_subscribe) {
            if (policies()->empty()) {
                unsubscribe();
                next_subscribe = Clock::time_point::max();
            } else {
                const bool ok = subscribe();
                next_subscribe = Clock::now() + (ok ? settings_.resync : settings_.retry);
            }
        }
        std::set<std::string> uris;
        {
            std::unique_lock lock(mutex_);
            changed_.wait_until(lock, stop, std::min(next_subscribe, next_again), [this] {
                return !changed_uris_.empty() || other_policies_;
            });
            uris.swap(changed_uris_);
            if (std::exchange(other_policies_, false)) {
                next_subscribe = Clock::time_point::min();
            }
        }
        std::set<Work> work;
        if (!uris.empty()) {
            const auto ids = sm_policies_.ids();
            for (const auto& uri : uris) {
                for (const auto& id : ids) {
                    work.emplace(uri, id);
                }
            }
        }
        if (Clock::now() >= next_again) {
            work.merge(again);
            again.clear();
        }
        for (const auto& w : work) {
            if (stop.stop_requested()) {
                break;
            }
            if (!apply(w)) {
                again.insert(w);
            }
        }
        next_again = again.empty() ? Clock::time_point::max() : Clock::now() + settings_.retry;
    }
    unsubscribe();
}

} // namespace pcf::influence
