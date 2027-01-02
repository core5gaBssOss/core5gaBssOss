#include "stores.hpp"

#include "sbi_core/ip_address.hpp"

#include "media_policy.hpp"

namespace pcf {

namespace {
std::string supi_of(const nlohmann::json& sm_policy_control) {
    const auto context = sm_policy_control.find("context");
    return context == sm_policy_control.end() ? std::string{}
                                              : context->value("supi", std::string{});
}
} // namespace

std::string AmPolicyStore::create(nlohmann::json policy_association) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "polasso-" + std::to_string(next_id_++);
    associations_.put(id, std::move(policy_association));
    return id;
}

std::optional<nlohmann::json> AmPolicyStore::get(const std::string& pol_asso_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = associations_.find(pol_asso_id);
    if (it == associations_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool AmPolicyStore::put(const std::string& pol_asso_id, nlohmann::json policy_association) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = associations_.find(pol_asso_id);
    if (it == associations_.end()) {
        return false;
    }
    associations_.put(it->first, std::move(policy_association));
    return true;
}

bool AmPolicyStore::remove(const std::string& pol_asso_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return associations_.erase(pol_asso_id) > 0;
}

SmPolicyStore::SmPolicyStore(nf_config::StateMap* state, std::uint64_t first_id)
    : policies_(state), next_id_(first_id) {
    for (const auto& [id, policy] : policies_) {
        ids_by_supi_[supi_of(policy)].insert(id);
    }
}

std::string SmPolicyStore::create(nlohmann::json sm_policy_control) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "smpolicy-" + std::to_string(next_id_++);
    ids_by_supi_[supi_of(sm_policy_control)].insert(id);
    policies_.put(id, std::move(sm_policy_control));
    return id;
}

std::optional<nlohmann::json> SmPolicyStore::get(const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(sm_policy_id);
    if (it == policies_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

std::optional<std::string> SmPolicyStore::find_binding(const std::string& ue_ip,
                                                       const std::optional<std::string>& dnn,
                                                       const std::optional<nlohmann::json>& slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::optional<std::string> found;
    for (const auto& [id, policy] : policies_) {
        if (!policy.contains("context")) {
            continue;
        }
        const auto& c = policy.at("context");
        if (!sbi_core::same_ip(c.value("ipv4Address", std::string{}), ue_ip) &&
            !sbi_core::ipv6_prefix_contains(c.value("ipv6AddressPrefix", std::string{}), ue_ip)) {
            continue;
        }
        if (dnn.has_value() && c.value("dnn", std::string{}) != *dnn) {
            continue;
        }
        if (slice.has_value() && (!c.contains("sliceInfo") || c.at("sliceInfo") != *slice)) {
            continue;
        }
        if (found.has_value()) {
            return std::nullopt; // ambiguous: binding is not unique
        }
        found = id;
    }
    return found;
}

AppSessionBindings::AppSessionBindings(nf_config::StateMap* bound, nf_config::StateMap* rules)
    : sm_policy_of_(bound), rules_of_(rules) {
    for (const auto& [app, sm_policy] : sm_policy_of_) {
        apps_of_[sm_policy].insert(app);
    }
}

void AppSessionBindings::bind(const std::string& app_session_id, const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    forget(app_session_id);
    sm_policy_of_.put(app_session_id, sm_policy_id);
    apps_of_[sm_policy_id].insert(app_session_id);
}

void AppSessionBindings::forget(const std::string& app_session_id) {
    if (const auto it = sm_policy_of_.find(app_session_id); it != sm_policy_of_.end()) {
        if (const auto apps = apps_of_.find(it->second); apps != apps_of_.end()) {
            apps->second.erase(app_session_id);
            if (apps->second.empty()) {
                apps_of_.erase(apps);
            }
        }
        sm_policy_of_.erase(it);
    }
    rules_of_.erase(app_session_id);
}

void AppSessionBindings::unbind_app(const std::string& app_session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    forget(app_session_id);
}

void AppSessionBindings::restore_rules(const std::string& app_session_id, nlohmann::json before) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sm_policy_of_.contains(app_session_id)) {
        rules_of_.put(app_session_id, std::move(before));
    }
}

std::optional<std::string> AppSessionBindings::sm_policy_of(const std::string& app_session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sm_policy_of_.find(app_session_id);
    return it == sm_policy_of_.end() ? std::nullopt : std::optional(it->second);
}

std::optional<AppSessionBindings::RuleUpdate> AppSessionBindings::change_rules(
    const std::string& app_session_id, nlohmann::json wanted, const nlohmann::json& policy_rules) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto bound = sm_policy_of_.find(app_session_id);
    if (bound == sm_policy_of_.end()) {
        return std::nullopt;
    }
    auto used = media_policy::precedences(policy_rules);
    if (const auto apps = apps_of_.find(bound->second); apps != apps_of_.end()) {
        for (const auto& other : apps->second) {
            if (const auto rules = rules_of_.find(other);
                other != app_session_id && rules != rules_of_.end()) {
                used.merge(media_policy::precedences(rules->second));
            }
        }
    }
    const auto installed = rules_of_.find(app_session_id);
    auto before = installed == rules_of_.end() ? nlohmann::json::object() : installed->second;
    auto change = media_policy::change_rules(before, std::move(wanted), std::move(used));
    rules_of_.put(app_session_id, std::move(change.installed));
    if (change.update.empty()) {
        return std::nullopt;
    }
    return RuleUpdate{bound->second, std::move(change.update), std::move(before)};
}

std::vector<std::string> AppSessionBindings::unbind_sm_policy(const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    if (const auto apps = apps_of_.find(sm_policy_id); apps != apps_of_.end()) {
        out.assign(apps->second.begin(), apps->second.end());
    }
    for (const auto& app : out) {
        forget(app);
    }
    return out;
}

std::vector<std::string> SmPolicyStore::ids() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    out.reserve(policies_.size());
    for (const auto& [id, policy] : policies_) {
        out.push_back(id);
    }
    return out;
}

std::vector<std::string> SmPolicyStore::ids_of(const std::string& supi, const std::string& dnn) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    if (const auto ids = ids_by_supi_.find(supi); ids != ids_by_supi_.end()) {
        for (const auto& id : ids->second) {
            if (policies_.at(id).at("context").value("dnn", std::string{}) == dnn) {
                out.push_back(id);
            }
        }
    }
    return out;
}

bool SmPolicyStore::put(const std::string& sm_policy_id, nlohmann::json sm_policy_control) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(sm_policy_id);
    if (it == policies_.end()) {
        return false;
    }
    policies_.put(it->first, std::move(sm_policy_control));
    return true;
}

bool SmPolicyStore::remove(const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = policies_.find(sm_policy_id);
    if (it == policies_.end()) {
        return false;
    }
    if (const auto ids = ids_by_supi_.find(supi_of(it->second)); ids != ids_by_supi_.end()) {
        ids->second.erase(sm_policy_id);
        if (ids->second.empty()) {
            ids_by_supi_.erase(ids);
        }
    }
    policies_.erase(it);
    return true;
}

void SpendingLimitTrackingStore::put(const std::string& sm_policy_id, Entry entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.put(sm_policy_id, std::move(entry));
}

std::optional<SpendingLimitTrackingStore::Entry>
SpendingLimitTrackingStore::get(const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(sm_policy_id);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool SpendingLimitTrackingStore::update_status(const std::string& sm_policy_id,
                                               nlohmann::json status) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(sm_policy_id);
    if (it == entries_.end()) {
        return false;
    }
    auto next = it->second;
    next.last_status = std::move(status);
    entries_.put(sm_policy_id, std::move(next));
    return true;
}

std::optional<SpendingLimitTrackingStore::Entry>
SpendingLimitTrackingStore::remove(const std::string& sm_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(sm_policy_id);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    auto entry = it->second;
    entries_.erase(it);
    return std::make_optional(std::move(entry));
}

std::string AppSessionStore::create(nlohmann::json app_session_context) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "appsess-" + std::to_string(next_id_++);
    sessions_.put(id, std::move(app_session_context));
    return id;
}

std::optional<nlohmann::json> AppSessionStore::get(const std::string& app_session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(app_session_id);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool AppSessionStore::put(const std::string& app_session_id, nlohmann::json app_session_context) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(app_session_id);
    if (it == sessions_.end()) {
        return false;
    }
    sessions_.put(it->first, std::move(app_session_context));
    return true;
}

bool AppSessionStore::remove(const std::string& app_session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.erase(app_session_id) > 0;
}

std::string UePolicyStore::create(nlohmann::json policy_association) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "uepolasso-" + std::to_string(next_id_++);
    associations_.put(id, std::move(policy_association));
    return id;
}

std::optional<nlohmann::json> UePolicyStore::get(const std::string& pol_asso_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = associations_.find(pol_asso_id);
    if (it == associations_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool UePolicyStore::put(const std::string& pol_asso_id, nlohmann::json policy_association) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = associations_.find(pol_asso_id);
    if (it == associations_.end()) {
        return false;
    }
    associations_.put(it->first, std::move(policy_association));
    return true;
}

bool UePolicyStore::remove(const std::string& pol_asso_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return associations_.erase(pol_asso_id) > 0;
}

std::string PcEventExposureStore::create(nlohmann::json subscription) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "pceesub-" + std::to_string(next_id_++);
    subscriptions_.put(id, std::move(subscription));
    return id;
}

std::optional<nlohmann::json> PcEventExposureStore::get(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(subscription_id);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool PcEventExposureStore::put(const std::string& subscription_id, nlohmann::json subscription) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(subscription_id);
    if (it == subscriptions_.end()) {
        return false;
    }
    subscriptions_.put(it->first, std::move(subscription));
    return true;
}

bool PcEventExposureStore::remove(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscriptions_.erase(subscription_id) > 0;
}

std::string AppAmContextStore::create(nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "appamctx-" + std::to_string(next_id_++);
    contexts_.put(id, std::move(context));
    return id;
}

std::optional<nlohmann::json> AppAmContextStore::get(const std::string& app_am_context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(app_am_context_id);
    if (it == contexts_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool AppAmContextStore::put(const std::string& app_am_context_id, nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(app_am_context_id);
    if (it == contexts_.end()) {
        return false;
    }
    contexts_.put(it->first, std::move(context));
    return true;
}

bool AppAmContextStore::remove(const std::string& app_am_context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return contexts_.erase(app_am_context_id) > 0;
}

std::string MbsAppSessionStore::create(nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "mbsappsess-" + std::to_string(next_id_++);
    contexts_.put(id, std::move(context));
    return id;
}

std::optional<nlohmann::json> MbsAppSessionStore::get(const std::string& context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(context_id);
    if (it == contexts_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

std::optional<nlohmann::json> MbsAppSessionStore::of_session(const nlohmann::json& mbs_session_id,
                                                             const nlohmann::json& area_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [id, context] : contexts_) {
        if (context.at("mbsSessionId") == mbs_session_id &&
            context.value("areaSessPolId", nlohmann::json()) == area_policy_id) {
            return std::make_optional(context);
        }
    }
    return std::nullopt;
}

bool MbsAppSessionStore::put(const std::string& context_id, nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(context_id);
    if (it == contexts_.end()) {
        return false;
    }
    contexts_.put(it->first, std::move(context));
    return true;
}

bool MbsAppSessionStore::remove(const std::string& context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return contexts_.erase(context_id) > 0;
}

std::string MbsPolicyStore::create(nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "mbspolicy-" + std::to_string(next_id_++);
    policies_.put(id, std::move(policy));
    return id;
}

std::optional<nlohmann::json> MbsPolicyStore::get(const std::string& mbs_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(mbs_policy_id);
    if (it == policies_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool MbsPolicyStore::put(const std::string& mbs_policy_id, nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(mbs_policy_id);
    if (it == policies_.end()) {
        return false;
    }
    policies_.put(it->first, std::move(policy));
    return true;
}

bool MbsPolicyStore::remove(const std::string& mbs_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return policies_.erase(mbs_policy_id) > 0;
}

std::string PdtqPolicyStore::create(nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "pdtqpolicy-" + std::to_string(next_id_++);
    policies_.put(id, std::move(policy));
    return id;
}

std::optional<nlohmann::json> PdtqPolicyStore::get(const std::string& pdtq_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(pdtq_policy_id);
    if (it == policies_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool PdtqPolicyStore::put(const std::string& pdtq_policy_id, nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(pdtq_policy_id);
    if (it == policies_.end()) {
        return false;
    }
    policies_.put(it->first, std::move(policy));
    return true;
}

bool PdtqPolicyStore::remove(const std::string& pdtq_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return policies_.erase(pdtq_policy_id) > 0;
}

std::string BdtPolicyStore::create(nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "bdtpolicy-" + std::to_string(next_id_++);
    policies_.put(id, std::move(policy));
    return id;
}

std::optional<nlohmann::json> BdtPolicyStore::get(const std::string& bdt_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(bdt_policy_id);
    if (it == policies_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool BdtPolicyStore::put(const std::string& bdt_policy_id, nlohmann::json policy) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = policies_.find(bdt_policy_id);
    if (it == policies_.end()) {
        return false;
    }
    policies_.put(it->first, std::move(policy));
    return true;
}

bool BdtPolicyStore::remove(const std::string& bdt_policy_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return policies_.erase(bdt_policy_id) > 0;
}

} // namespace pcf
