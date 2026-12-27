#include "mns_core/objects.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <utility>

#include "mns_core/names.hpp"

namespace mns {

using nlohmann::json;

namespace {

const std::set<std::string> kTypes{
    "notifyMOICreation", "notifyMOIDeletion", "notifyMOIAttributeValueChanges"};

bool in_scope(const json& subscription, const std::string& base, const std::string& dn) {
    const auto depth = levels_below(dn, base);
    if (!depth.has_value()) {
        return false;
    }
    const auto scope = subscription.value("scope", json::object());
    const auto type =
        scope.value("scopeType", "BASE_ALL"); // absent: all objects below and the base
    const auto level = scope.value("scopeLevel", 0);
    return type == "BASE_ALL" || (type == "BASE_ONLY" && *depth == 0) ||
           (type == "BASE_NTH_LEVEL" && *depth == level) ||
           (type == "BASE_SUBTREE" && *depth <= level);
}

} // namespace

ObjectStore::ObjectStore(std::string base,
                         nf_config::StateMap* state,
                         std::string href_root,
                         Send send)
    : base_(std::move(base)), state_(state), href_root_(std::move(href_root)),
      send_(std::move(send)) {
    if (state_ != nullptr) {
        for (const auto& [dn, text] : state_->load()) {
            auto attributes = json::parse(text, nullptr, false);
            // Another base_dn since then: these objects are not of this tree.
            if (!attributes.is_object() || !levels_below(dn, base_).has_value()) {
                spdlog::error("management: the stored object {} is not used", dn);
                continue;
            }
            objects_.emplace(dn, std::move(attributes));
        }
    }
    objects_.try_emplace(base_, json::object());
}

std::optional<json> ObjectStore::get(const std::string& dn) const {
    const std::lock_guard lock(mutex_);
    const auto it = objects_.find(dn);
    return it == objects_.end() ? std::nullopt : std::make_optional<json>(it->second);
}

std::vector<std::string> ObjectStore::below(const std::string& dn) const {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [each, unused] : objects_) {
        if (levels_below(each, dn).value_or(0) > 0) {
            out.push_back(each);
        }
    }
    return out;
}

std::vector<std::string> ObjectStore::of_class(const std::string& object_class) const {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [dn, unused] : objects_) {
        if (class_of(dn) == object_class) {
            out.push_back(dn);
        }
    }
    return out;
}

void ObjectStore::put(const std::string& dn, const json& attributes) {
    const std::lock_guard lock(mutex_);
    const auto it = objects_.find(dn);
    if (it != objects_.end() && it->second == attributes) {
        return;
    }
    if (state_ != nullptr) {
        state_->put(dn, attributes.dump());
    }
    if (it == objects_.end()) {
        objects_.emplace(dn, attributes);
        publish("notifyMOICreation",
                dn,
                attributes.empty() ? json::object() : json{{"attributeList", attributes}});
        return;
    }
    const auto old = std::exchange(it->second, attributes);
    json now = json::object();
    json before = json::object();
    for (const auto& [name, value] : attributes.items()) {
        if (old.value(name, json()) != value) {
            now[name] = value;
            before[name] = old.value(name, json());
        }
    }
    for (const auto& [name, value] : old.items()) {
        if (!attributes.contains(name)) {
            now[name] = nullptr;
            before[name] = value;
        }
    }
    publish("notifyMOIAttributeValueChanges",
            dn,
            {{"attributeListValueChanges", json::array({now, before})}});
}

void ObjectStore::erase(const std::string& dn) {
    const std::lock_guard lock(mutex_);
    const auto it = objects_.find(dn);
    if (it == objects_.end() || dn == base_) {
        return;
    }
    // A deleted subscription may hear of its own end, so first the notification.
    publish("notifyMOIDeletion",
            dn,
            it->second.empty() ? json::object() : json{{"attributeList", it->second}});
    if (state_ != nullptr) {
        state_->remove(dn);
    }
    objects_.erase(it);
}

void ObjectStore::publish(const std::string& type, const std::string& dn, const json& more) {
    for (const auto& [subscription, attributes] : objects_) {
        if (class_of(subscription) != kSubscriptionClass ||
            !in_scope(attributes, parent_of(subscription), dn)) {
            continue;
        }
        const auto types = attributes.value("notificationTypes", json());
        if (types.is_array() && std::ranges::find(types, json(type)) == types.end()) {
            continue;
        }
        json body = more;
        body["href"] = href_root_ + kProvRoot + "/" + path_of(dn);
        body["notificationId"] = next_notification_++;
        body["notificationType"] = type;
        body["eventTime"] = sbi_core::format_rfc3339(std::chrono::system_clock::now());
        body["systemDN"] = base_;
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = attributes.at("notificationRecipientAddress").get<std::string>();
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const bool queued = worker_.try_post([this, req = std::move(req), subscription] {
            const auto resp = send_(req);
            if (!resp.has_value() || resp->status < 200 || resp->status > 299) {
                spdlog::warn("management: a notification for {} was not taken: {}",
                             subscription,
                             resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                              : resp.error());
            }
        });
        if (!queued) {
            spdlog::error("management: too many notifications wait, one for {} is lost",
                          subscription);
        }
    }
}

Result<void> ObjectStore::check_subscription(const json& attributes) {
    static const std::set<std::string> kNames{
        "notificationRecipientAddress", "notificationTypes", "scope"};
    for (const auto& [name, unused] : attributes.items()) {
        if (!kNames.contains(name)) {
            return tl::make_unexpected(Problem{.reason = "NEW_ATTRIBUTE_NAME_INVALID",
                                               .title = name + " is not supported",
                                               .bad_attributes = {"#/attributes/" + name}});
        }
    }
    const auto address = attributes.value("notificationRecipientAddress", json());
    if (!address.is_string()) {
        return tl::make_unexpected(missing_value("notificationRecipientAddress"));
    }
    if (!address.get<std::string>().starts_with("https://")) {
        return tl::make_unexpected(
            invalid_value("notificationRecipientAddress", "it has to be an https address"));
    }
    if (attributes.contains("notificationTypes")) {
        const auto& types = attributes.at("notificationTypes");
        if (!types.is_array() || !std::ranges::all_of(types, [](const json& t) {
                return t.is_string() && kTypes.contains(t.get<std::string>());
            })) {
            return tl::make_unexpected(invalid_value(
                "notificationTypes",
                "notifyMOICreation, notifyMOIDeletion and notifyMOIAttributeValueChanges exist"));
        }
    }
    if (attributes.contains("scope")) {
        const auto& scope = attributes.at("scope");
        static const std::set<std::string> kScopes{
            "BASE_ONLY", "BASE_ALL", "BASE_NTH_LEVEL", "BASE_SUBTREE"};
        const auto type = scope.is_object() ? scope.value("scopeType", json()) : json();
        const auto level = scope.is_object() ? scope.value("scopeLevel", json(0)) : json();
        if (!type.is_string() || !kScopes.contains(type.get<std::string>()) ||
            !level.is_number_unsigned() || level.get<std::uint64_t>() > 100) {
            return tl::make_unexpected(
                invalid_value("scope", "it needs a scopeType and a scopeLevel of 0 to 100"));
        }
    }
    return {};
}

} // namespace mns
