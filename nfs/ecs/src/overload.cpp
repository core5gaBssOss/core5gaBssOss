#include "overload.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "subscriptions.hpp"

namespace ecs {

using nlohmann::json;

tl::expected<OverloadSettings, std::string> parse_overload(const json& setting) {
    OverloadSettings out;
    try {
        for (const auto& [name, unused] : setting.items()) {
            if (name != "adaes_base_url" && name != "report_seconds" && name != "pause_seconds") {
                return tl::make_unexpected(name + " is not known");
            }
        }
        out.adaes_base = setting.at("adaes_base_url").get<std::string>();
        out.report = std::chrono::seconds(setting.at("report_seconds").get<int>());
        out.pause = std::chrono::seconds(setting.at("pause_seconds").get<int>());
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    if (!out.adaes_base.empty() && !out.adaes_base.starts_with("https://")) {
        return tl::make_unexpected("adaes_base_url is no https address");
    }
    if (out.report.count() < 1 || out.pause.count() < 0) {
        return tl::make_unexpected("report_seconds has to be 1 or more, pause_seconds 0 or more");
    }
    return out;
}

int relocation_ratio(std::int64_t connections, std::int64_t most) {
    if (most < 1 || connections <= most) {
        return 0;
    }
    return static_cast<int>(((connections - most) * 100 + connections - 1) / connections);
}

std::optional<std::string>
acr_events_error(const json& subscription, const json& profile, const std::vector<Edn>& edns) {
    for (const auto& event : subscription.at("events")) {
        if (event != "EDN_OVERLOAD") {
            return "events: " + event.get<std::string>() + " is not known";
        }
    }
    if (!subscription.at("notifUri").get<std::string>().starts_with("https://")) {
        return "notifUri: an https URI is needed";
    }
    if (!subscription.contains("ednInfo")) {
        return "ednInfo is needed for EDN_OVERLOAD";
    }
    const auto& wanted = subscription.at("ednInfo");
    const auto* edn = network_of(profile, edns);
    if (edn == nullptr || edn->dnn != wanted.at("dnn").get<std::string>()) {
        return "ednInfo: the caller's server is not in this data network";
    }
    if (edn->most_connections < 1) {
        return "ednInfo: this data network has no limit that could be exceeded";
    }
    for (const auto& dnai : wanted.value("dnais", json::array())) {
        if (std::ranges::find(edn->dnais, dnai) == edn->dnais.end()) {
            return "ednInfo: " + dnai.get<std::string>() + " is not of this data network";
        }
    }
    return std::nullopt;
}

Overload::Overload(OverloadSettings settings,
                   std::vector<Edn> edns,
                   const std::string& nrf_base,
                   const std::string& instance_id,
                   std::string callback_base,
                   ue_tracking::Resources& subscriptions,
                   const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), edns_(std::move(edns)),
      callback_base_(std::move(callback_base)), subscriptions_(subscriptions), client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, "ss-adae-el", "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void Overload::keep_up() {
    if (!enabled() || following_.exchange(true)) {
        return;
    }
    if (!worker_.try_post([this] {
            following_ = false;
            follow();
        })) {
        following_ = false;
    }
}

void Overload::follow() {
    const auto now = Clock::now();
    std::set<std::string> wanted;
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto kept = kept_of(stored);
        if (kept.over(now)) {
            subscriptions_.remove(id);
        } else {
            wanted.insert(kept.content.at("ednInfo").at("dnn").get<std::string>());
        }
    }
    std::map<std::string, Order> orders;
    {
        const std::lock_guard lock(mutex_);
        orders = orders_;
    }
    for (const auto& [dnn, order] : orders) {
        if (!wanted.contains(dnn)) {
            cancel(order);
            const std::lock_guard lock(mutex_);
            orders_.erase(dnn);
            states_.erase(dnn);
        }
    }
    for (const auto& dnn : wanted) {
        const auto old = orders.find(dnn);
        // It is renewed early, also because the ADAES may have lost it.
        if (old != orders.end() && old->second.end - now > settings_.report * 5) {
            continue;
        }
        if (order(dnn) && old != orders.end()) {
            cancel(old->second);
        }
    }
}

bool Overload::order(const std::string& dnn) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("ecs: no token for the ADAES: {}", bearer.error());
        return false;
    }
    Order fresh{.key = sbi_core::generate_uuid_v4(),
                .at_adaes = "",
                .end = Clock::now() + settings_.report * 10};
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = settings_.adaes_base + "/ss-adae-el/v1/edge-load";
    req.headers.emplace("authorization", "Bearer " + *bearer);
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"analyticsId", "EDGE_PLATFORM"},
                    {"analyticsType", {{"category", "STATISTICS"}}},
                    {"dnn", dnn},
                    {"reportReq",
                     {{"notifMethod", "PERIODIC"},
                      {"repPeriod", settings_.report.count()},
                      {"monDur", sbi_core::format_rfc3339(fresh.end)}}},
                    {"notifUri", callback_base_ + "/" + fresh.key}}
                   .dump();
    std::optional<Order> before;
    {
        // Its first report may be faster than the answer.
        const std::lock_guard lock(mutex_);
        if (const auto it = orders_.find(dnn); it != orders_.end()) {
            before = it->second;
        }
        orders_[dnn] = fresh;
    }
    const auto resp = client_.send(req);
    const std::lock_guard lock(mutex_);
    if (!resp.has_value() || resp->status != 201 || !resp->headers.contains("location")) {
        spdlog::warn("ecs: the ADAES does not tell the load of {}: {}",
                     dnn,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        if (before.has_value()) {
            orders_[dnn] = *before;
        } else {
            orders_.erase(dnn);
        }
        return false;
    }
    const auto& at = resp->headers.find("location")->second;
    orders_[dnn].at_adaes = at.starts_with("/") ? settings_.adaes_base + at : at;
    return true;
}

void Overload::cancel(const Order& order) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        return; // it ends by itself
    }
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = order.at_adaes;
    req.headers.emplace("authorization", "Bearer " + *bearer);
    static_cast<void>(client_.send(req));
}

bool Overload::reported(const std::string& key, const json& notification) {
    const std::lock_guard lock(mutex_);
    const auto order =
        std::ranges::find_if(orders_, [&](const auto& one) { return one.second.key == key; });
    if (order == orders_.end()) {
        return false;
    }
    const auto connections =
        notification.at("output").at("platAnalytics").at("easConn").get<std::int64_t>();
    const auto edn = std::ranges::find_if(
        edns_, [&](const Edn& one) { return one.dnn == order->first && one.most_connections > 0; });
    const auto ratio =
        edn == edns_.end() ? 0 : relocation_ratio(connections, edn->most_connections);
    states_[order->first] = {.ratio = ratio, .at = Clock::now()};
    if (ratio > 0 && !worker_.try_post([this, dnn = order->first, ratio] { tell(dnn, ratio); })) {
        spdlog::warn("ecs: too much to do, the overload of {} is told with the next report",
                     order->first);
    }
    return true;
}

std::set<std::string> Overload::overloaded() const {
    const std::lock_guard lock(mutex_);
    std::set<std::string> out;
    for (const auto& [dnn, state] : states_) {
        if (state.ratio > 0 && Clock::now() - state.at < settings_.report * 3) {
            out.insert(dnn);
        }
    }
    return out;
}

void Overload::tell(const std::string& dnn, int ratio) {
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto kept = kept_of(stored);
        const auto now = Clock::now();
        const auto since_epoch =
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        // `told`: when it was told the last time.
        if (kept.over(now) || kept.content.at("ednInfo").at("dnn") != dnn ||
            (!kept.told.empty() && since_epoch - kept.told.at(0).get<std::int64_t>() <
                                       std::chrono::milliseconds(settings_.pause).count())) {
            continue;
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = kept.content.at("notifUri").get<std::string>();
        req.headers.emplace("content-type", "application/json");
        req.body = json{
            {"subscriptionId", id},
            {"events", json::array({"EDN_OVERLOAD"})},
            {"relocRatio",
             ratio}}.dump();
        const auto resp = client_.send(req);
        if (!resp.has_value() || resp->status / 100 != 2) {
            spdlog::warn("ecs: an EES in {} does not take that it is overloaded: {}",
                         dnn,
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            continue; // the next report tries again
        }
        spdlog::info("ecs: {} is overloaded, {}% of the applications of {} have to move",
                     dnn,
                     ratio,
                     kept.content.at("requestorId").get<std::string>());
        // It may have been changed or removed meanwhile.
        if (auto latest = subscriptions_.get(id); latest.has_value()) {
            (*latest)["told"] = json::array({since_epoch});
            subscriptions_.replace(id, std::move(*latest));
        }
    }
}

} // namespace ecs
