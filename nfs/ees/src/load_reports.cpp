#include "load_reports.hpp"

#include "sbi_core/nrf_heartbeat.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "clients.hpp"

namespace ees {

using nlohmann::json;
using namespace std::chrono_literals;

std::optional<std::string> load_subscription_error(const json& subscription) {
    if (subscription.at("dataColEvnId") != "EDGE_PLATFORM") {
        return "dataColEvnId: only EDGE_PLATFORM is known";
    }
    for (const char* name :
         {"repReq", "dataProdIds", "profiles", "area", "procReq", "storageReqs"}) {
        if (subscription.contains(name)) {
            return std::string(name) + " is not supported";
        }
    }
    const auto& wanted = subscription.at("dataColReq");
    if (wanted.at("dataFormat") != "JSON") {
        return "dataFormat: only JSON is supported";
    }
    if (wanted.at("repFreq").get<std::int64_t>() < 1) {
        return "repFreq: a second or more is needed";
    }
    if (!subscription.at("notifUri").get<std::string>().starts_with("https://")) {
        return "notifUri: an https URI is needed";
    }
    return std::nullopt;
}

std::string load_of(const std::vector<Registrations::Registration>& servers,
                    const std::map<std::string, json>& clients,
                    Registrations::Clock::time_point now) {
    json eas = json::object();
    for (const auto& server : servers) {
        auto& one = eas[server.profile.at("easId").get<std::string>()];
        const bool available =
            server.profile.value("statusVal", server.profile.value("status", "")) != "DISABLED";
        // Several servers of one application: one that works is enough.
        one = {{"easConn", 0}, {"available", available || one.value("available", false)}};
    }
    std::int64_t phones = 0;
    for (const auto& [id, stored] : clients) {
        const auto client = client_of(stored);
        if (client.over(now)) {
            continue;
        }
        ++phones;
        for (const auto& [application, used] : client.used.items()) {
            if (const auto it = eas.find(used.at("easId").get<std::string>()); it != eas.end()) {
                it->at("easConn") = it->at("easConn").get<std::int64_t>() + 1;
            }
        }
    }
    return json{{"eesConn", phones}, {"eas", eas}}.dump();
}

LoadReports::LoadReports(ue_tracking::Resources& subscriptions,
                         const sbi_core::http2::TlsConfig& tls,
                         std::function<std::string()> load)
    : subscriptions_(subscriptions), load_(std::move(load)), client_(tls),
      thread_([this](const std::stop_token& stop) {
          client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
          run(stop);
      }) {}

void LoadReports::run(const std::stop_token& stop) {
    while (sbi_core::nrf::sleep_unless_stopped(stop, 500ms)) {
        const auto all = subscriptions_.all();
        std::erase_if(next_, [&](const auto& one) { return !all.contains(one.first); });
        const auto wall = Registrations::Clock::now();
        for (const auto& [id, kept] : all) {
            if (kept.at("expires").get<std::int64_t>() <=
                std::chrono::duration_cast<std::chrono::milliseconds>(wall.time_since_epoch())
                    .count()) {
                subscriptions_.remove(id);
                continue;
            }
            const auto now = std::chrono::steady_clock::now();
            auto& next = next_.try_emplace(id, now).first->second;
            if (now < next) {
                continue;
            }
            const auto& content = kept.at("content");
            next = now +
                   std::chrono::seconds(content.at("dataColReq").at("repFreq").get<std::int64_t>());
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = content.at("notifUri").get<std::string>();
            req.headers.emplace("content-type", "application/json");
            req.body = json{{"dataColEvnId", "EDGE_PLATFORM"},
                            {"dataType", {{"type", "EDGE_DATA"}}},
                            {"dataOutput", {{"dataOutput", load_()}}}}
                           .dump();
            const auto resp = client_.send(req);
            if (!resp.has_value() || resp->status / 100 != 2) {
                spdlog::warn("ees: a report of the load was not taken: {}",
                             resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                              : resp.error());
            }
        }
    }
}

} // namespace ees
