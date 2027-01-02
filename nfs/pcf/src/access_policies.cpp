#include "access_policies.hpp"

#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace pcf {
namespace {

using nlohmann::json;

int checked_rfsp(const json& value) {
    const auto rfsp = value.get<int>();
    if (rfsp < 1 || rfsp > 256) { // TS 29.571 RfspIndex
        throw std::invalid_argument("access_policies: an RFSP index is 1 to 256");
    }
    return rfsp;
}

json slice_of(const json& snssai) {
    json out{{"sst", snssai.at("sst")}};
    if (snssai.contains("sd")) {
        auto sd = snssai.at("sd").get<std::string>();
        std::ranges::transform(
            sd, sd.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        out["sd"] = sd;
    }
    return out;
}

// A UE has one session per address, so the address names the session (TS 29.514 4.2.5.22).
std::string address_of(const json& notification) {
    for (const char* key : {"ueIpv4", "ueIpv6", "ueMac"}) {
        if (notification.contains(key)) {
            return notification.at(key).get<std::string>();
        }
    }
    return {};
}

} // namespace

bool has_feature(const std::string& supported_features, unsigned n) {
    const auto digit = (n - 1) / 4;
    if (digit >= supported_features.size()) {
        return false;
    }
    const auto c = supported_features[supported_features.size() - 1 - digit];
    const auto value = std::string_view("0123456789abcdef")
                           .find(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return value != std::string_view::npos && ((value >> ((n - 1) % 4)) & 1U) != 0;
}

AccessPolicySettings parse_access_policies(const json& config) {
    AccessPolicySettings out;
    const auto policies = config.value("access_policies", json::object());
    for (const auto& rule : policies.value("sessions", json::array())) {
        out.rules.push_back({.dnn = rule.at("dnn").get<std::string>(),
                             .snssai = slice_of(rule.at("snssai")),
                             .rfsp = checked_rfsp(rule.at("rfsp"))});
    }
    if (!out.rules.empty()) {
        // The AMF cannot be told to forget an RFSP index, so there is one to go back to.
        out.default_rfsp = checked_rfsp(policies.at("default_rfsp"));
    }
    return out;
}

void AccessPolicies::ask_for_sessions(const std::string& association_id, json& association) const {
    if (settings_.rules.empty()) {
        return;
    }
    json sessions = json::array();
    for (const auto& rule : settings_.rules) {
        sessions.push_back({{"dnn", rule.dnn}, {"snssai", rule.snssai}});
    }
    association["pcfUeInfo"] = {{"callbackUri", callback_root_ + "/" + association_id}};
    association["matchPdus"] = std::move(sessions);
}

void AccessPolicies::add(const std::string& association_id,
                         std::string notification_uri,
                         std::optional<int> subscribed_rfsp) {
    if (settings_.rules.empty()) {
        return;
    }
    const int rfsp = subscribed_rfsp.value_or(settings_.default_rfsp);
    const std::lock_guard lock(mutex_);
    associations_.put(association_id,
                      {.notification_uri = std::move(notification_uri),
                       .sessions = {},
                       .without_session = rfsp,
                       .rfsp = rfsp});
}

void AccessPolicies::set_notification_uri(const std::string& association_id,
                                          std::string notification_uri) {
    const std::lock_guard lock(mutex_);
    if (const auto found = associations_.find(association_id); found != associations_.end()) {
        auto next = found->second;
        next.notification_uri = std::move(notification_uri);
        associations_.put(association_id, std::move(next));
    }
}

void AccessPolicies::remove(const std::string& association_id) {
    const std::lock_guard lock(mutex_);
    associations_.erase(association_id);
}

bool AccessPolicies::session_event(const std::string& association_id,
                                   const json& notification,
                                   std::optional<Change>& change) {
    const auto address = address_of(notification);
    const std::lock_guard lock(mutex_);
    const auto found = associations_.find(association_id);
    if (found == associations_.end()) {
        return false;
    }
    auto association = found->second;
    // The rules may have become fewer since an earlier start.
    std::erase_if(association.sessions,
                  [&](const auto& session) { return session.second >= settings_.rules.size(); });
    if (notification.value("status", "") == "ESTABLISHED") {
        const auto slice =
            notification.contains("snssai") ? slice_of(notification.at("snssai")) : json();
        const auto rule = std::ranges::find_if(settings_.rules, [&](const auto& one) {
            return one.dnn == notification.value("dnn", "") && one.snssai == slice;
        });
        if (rule != settings_.rules.end() && !address.empty()) {
            association.sessions[address] =
                static_cast<std::size_t>(std::distance(settings_.rules.begin(), rule));
        }
    } else {
        association.sessions.erase(address);
    }
    const auto first = std::ranges::min_element(
        association.sessions, {}, [](const auto& session) { return session.second; });
    const auto rfsp = first == association.sessions.end() ? association.without_session
                                                          : settings_.rules[first->second].rfsp;
    if (rfsp != association.rfsp) {
        association.rfsp = rfsp;
        change = Change{.notification_uri = association.notification_uri, .rfsp = rfsp};
    }
    associations_.put(association_id, std::move(association));
    return true;
}

std::optional<sbi_core::http2::ClientRequest>
session_notification(const json& context, bool established, const json& own_address) {
    const auto info = context.find("pcfUeInfo");
    if (info == context.end() || !info->is_object()) {
        return std::nullopt;
    }
    json body{{"evNotif", {{"event", "PDU_SESSION_STATUS"}}},
              {"supi", context.at("supi")},
              {"status", established ? "ESTABLISHED" : "TERMINATED"}};
    if (context.contains("ipv4Address")) {
        body["ueIpv4"] = context.at("ipv4Address");
    } else if (context.contains("ipv6AddressPrefix")) {
        const auto prefix = context.at("ipv6AddressPrefix").get<std::string>();
        body["ueIpv6"] = prefix.substr(0, prefix.find('/'));
    }
    if (established) {
        body["pcfInfo"] = own_address;
        body["dnn"] = context.at("dnn");
        body["snssai"] = context.at("sliceInfo");
        if (context.contains("gpsi")) {
            body["gpsi"] = context.at("gpsi");
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = info->at("callbackUri").get<std::string>() + "/pdu-session";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace(sbi_core::headers::kCallback,
                        "Npcf_PolicyAuthorization_eventNotificationPduSession");
    if (info->contains("bindingInfo")) {
        req.headers.emplace("3gpp-Sbi-Routing-Binding", info->at("bindingInfo").get<std::string>());
    }
    req.body = body.dump();
    return req;
}

Notifier::Notifier(Send send)
    : send_(std::move(send)), worker_([this](const std::stop_token& stop) { run(stop); }) {}

void Notifier::post(sbi_core::http2::ClientRequest request) {
    {
        const std::lock_guard lock(mutex_);
        if (waiting_.size() >= kMaxWaiting) {
            spdlog::error("pcf: {} notifications wait, the one to {} is dropped",
                          waiting_.size(),
                          request.url);
            return;
        }
        waiting_.push_back(std::move(request));
    }
    arrived_.notify_one();
}

void Notifier::run(const std::stop_token& stop) {
    while (true) {
        sbi_core::http2::ClientRequest request;
        {
            std::unique_lock lock(mutex_);
            if (!arrived_.wait(lock, stop, [this] { return !waiting_.empty(); })) {
                return;
            }
            request = std::move(waiting_.front());
            waiting_.pop_front();
        }
        for (int attempt = 1; !send_(request); ++attempt) {
            if (attempt == 3 || stop.stop_requested()) {
                spdlog::warn("pcf: {} got no notification", request.url);
                break;
            }
            std::unique_lock lock(mutex_);
            arrived_.wait_for(lock, stop, std::chrono::milliseconds(200), [] { return false; });
        }
    }
}

} // namespace pcf
