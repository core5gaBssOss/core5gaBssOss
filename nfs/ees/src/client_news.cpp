#include "client_news.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <utility>

#include "discovery.hpp"

namespace ees {

using nlohmann::json;
using Clock = std::chrono::system_clock;

namespace {

bool among(const json& filter, const char* name, const json& value) {
    const auto it = filter.find(name);
    return it == filter.end() || std::ranges::find(*it, value) != it->end();
}

// All that one ACFilters names. What it cannot name here, client_news_error() refuses.
bool passes(const json& filter, const json& client, const json& registration) {
    if (!among(filter, "acIdsList", client.at("acId")) ||
        !among(filter, "acTypesList", client.value("acType", json())) ||
        !among(filter, "ueIds", registration.value("ueId", json()))) {
        return false;
    }
    const auto preferred = client.value("prefEcsps", json::array());
    return !filter.contains("ecspIdsList") || std::ranges::any_of(preferred, [&](const json& one) {
        return among(filter, "ecspIdsList", one);
    });
}

json information(json clients, const std::string& gpsi) {
    json out{{"acProfs", std::move(clients)}};
    if (!gpsi.empty()) {
        out["ueIds"] = {gpsi};
    }
    return out;
}

} // namespace

std::optional<std::string> client_news_error(const json& subscription) {
    if (!subscription.value("notificationDestination", "").starts_with("https://")) {
        return "notificationDestination: an https URI is needed";
    }
    for (const auto& filter : subscription.value("acFltrs", json::array())) {
        for (const auto& [name, value] : filter.items()) {
            if (name != "acTypesList" && name != "ecspIdsList" && name != "acIdsList" &&
                name != "ueIds") {
                return "acFltrs: " + name + " is not supported";
            }
        }
    }
    for (const auto& trigger : subscription.value("trigCondParams", json::array())) {
        if (trigger != "EEC_REGISTRATION" && trigger != "UNSPECIFIED") {
            return "trigCondParams: only EEC_REGISTRATION is supported";
        }
    }
    return event_request_error(subscription);
}

json clients_for(const json& subscription, const json& server, const json& registration) {
    const auto filters = subscription.value("acFltrs", json::array());
    auto out = json::array();
    for (const auto& client : registration.value("acProfs", json::array())) {
        const json request{
            {"easDiscoveryFilter", {{"acChars", json::array({{{"acProf", client}}})}}}};
        if (fits(server, request) &&
            (filters.empty() || std::ranges::any_of(filters, [&](const json& filter) {
                 return passes(filter, client, registration);
             }))) {
            out.push_back(client);
        }
    }
    return out;
}

ClientNews::ClientNews(ue_tracking::Resources& kept,
                       Server server,
                       Told told,
                       const sbi_core::http2::TlsConfig& tls)
    : kept_(kept), server_(std::move(server)), told_(std::move(told)), servers_(tls) {
    servers_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void ClientNews::came(const json& registration, const json& before) {
    if (!worker_.try_post([this, registration, before] {
            for (const auto& [id, stored] : kept_.all()) {
                const auto watch = place_watch_of(stored);
                const auto server = server_(watch);
                if (!server.has_value()) {
                    continue;
                }
                auto clients = clients_for(watch.content, *server, registration);
                if (!before.is_null()) { // only what is new
                    const auto known = clients_for(watch.content, *server, before);
                    std::erase_if(clients.get_ref<json::array_t&>(), [&](const json& one) {
                        return std::ranges::find(known, one) != known.end();
                    });
                }
                if (!clients.empty()) {
                    const auto gpsi = registration.value("ueId", "");
                    deliver(id, json::array({information(std::move(clients), gpsi)}), gpsi);
                }
            }
        })) {
        spdlog::warn("ees: nobody is told of a phone's application: too much to do");
    }
}

void ClientNews::tell_all(const std::string& id, const std::vector<json>& registrations) {
    if (!worker_.try_post([this, id, registrations] {
            constexpr std::size_t kMost = 100; // phones in one message
            const auto stored = kept_.get(id);
            const auto server =
                stored.has_value() ? server_(place_watch_of(*stored)) : std::nullopt;
            if (!server.has_value()) {
                return;
            }
            auto all = json::array();
            for (const auto& registration : registrations) {
                auto clients = clients_for(stored->at("content"), *server, registration);
                if (!clients.empty()) {
                    all.push_back(information(std::move(clients), registration.value("ueId", "")));
                }
                if (all.size() == kMost) {
                    deliver(id, std::exchange(all, json::array()), "");
                }
            }
            if (!all.empty()) {
                deliver(id, all, "");
            }
        })) {
        spdlog::warn("ees: a server is not told of the phones here: too much to do");
    }
}

void ClientNews::deliver(const std::string& id, const json& clients, const std::string& gpsi) {
    const auto stored = kept_.get(id);
    if (!stored.has_value() || place_watch_of(*stored).over(Clock::now())) {
        return;
    }
    const auto watch = place_watch_of(*stored);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = watch.content.at("notificationDestination").get<std::string>();
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"subId", id}, {"acInfs", clients}}.dump();
    const auto resp = servers_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ees: news of phones' applications were not taken: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return;
    }
    told_(watch, gpsi);
    // It may have been changed or removed meanwhile.
    if (const auto latest = kept_.get(id); latest.has_value()) {
        auto kept = place_watch_of(*latest);
        ++kept.reports;
        kept_.replace(id, to_json(kept));
    }
}

void ClientNews::expire() {
    for (const auto& [id, stored] : kept_.all()) {
        if (place_watch_of(stored).over(Clock::now())) {
            kept_.remove(id);
        }
    }
}

} // namespace ees
