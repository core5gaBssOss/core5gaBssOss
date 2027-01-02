#include "place_service.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

namespace seal {

using nlohmann::json;

PlaceService::PlaceService(const Settings& settings,
                           const sbi_core::http2::TlsConfig& tls,
                           nf_config::StateMap& followed,
                           const Cells& cells,
                           PlaceBook& book,
                           Services services,
                           Events& events,
                           PlaceReports& reports,
                           PlaceHistory& history)
    : cells_(cells), book_(book), services_(std::move(services)), events_(events),
      reports_(reports), history_(history), client_(tls),
      tracker_(client_,
               settings.nef_base,
               settings.nrf_base,
               settings.instance_id,
               settings.callback_base,
               followed,
               [this](const std::string& gpsi) { moved(gpsi); }) {
    for (auto& [gpsi, state] : tracker_.all()) {
        book_.set(gpsi, state.location, std::nullopt);
    }
    following_ = std::jthread([this](const std::stop_token& stop) { follow(stop); });
    comparing_ = std::jthread([this](const std::stop_token& stop) { compare(stop); });
}

void PlaceService::look_soon() {
    {
        const std::lock_guard lock(waking_);
        look_ = true;
    }
    wake_.notify_all();
}

bool PlaceService::notified(const std::string& gpsi, const json& notification) {
    if (notification.contains("consentsRevoked")) {
        history_.forget(gpsi);
    }
    return tracker_.notified(gpsi, notification);
}

void PlaceService::moved(const std::string& gpsi) {
    const auto state = tracker_.state_of(gpsi);
    if (!book_.set(gpsi, state ? state->location : json::object(), Clock::now())) {
        return;
    }
    if (const auto place = book_.of(gpsi)) {
        events_.moved(*services_(), gpsi, *place);
    }
    {
        const std::lock_guard lock(waking_);
        compare_ = true;
    }
    wake_.notify_all();
}

std::set<std::string> PlaceService::wanted() const {
    const auto services = services_();
    auto out = events_.wanted(*services);
    out.merge(reports_.wanted(*services));
    out.merge(history_.wanted(*services));
    for (const auto& service : *services) {
        for (const auto& user : service.users) {
            if (service.follow_places && !user.gpsi.empty()) {
                out.insert(user.gpsi);
            }
        }
    }
    return out;
}

void PlaceService::follow(const std::stop_token& stop) {
    constexpr std::chrono::seconds kLongest{60};
    std::chrono::seconds pause{1}; // longer after each time that the NEF did not take all
    while (!stop.stop_requested()) {
        {
            // Again and again: who was refused may agree by then, and what the NEF ended is asked
            // for anew.
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, pause, [this] { return look_; });
            look_ = false;
        }
        if (stop.stop_requested()) {
            return;
        }
        try {
            const auto phones = wanted();
            const auto before = tracker_.all();
            pause = tracker_.follow(phones) ? kLongest : std::min(pause * 2, kLongest);
            for (const auto& [gpsi, _] : before) {
                if (!tracker_.state_of(gpsi).has_value()) {
                    book_.set(gpsi, json::object(), std::nullopt);
                }
            }
        } catch (const std::exception& e) {
            spdlog::error("seal: the phones cannot be followed: {}", e.what());
        }
    }
}

void PlaceService::compare(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, std::chrono::seconds(1), [this] { return compare_; });
            compare_ = false;
        }
        try {
            const auto services = services_();
            const auto now = Clock::now();
            history_.record(*services, now);
            events_.watch(*services, now);
            reports_.send(*services, now);
        } catch (const std::exception& e) {
            spdlog::error("seal: the places cannot be compared: {}", e.what());
        }
    }
}

tl::expected<json, Refusal>
PlaceService::near(const std::string& caller, const json& areas, double range) const {
    const auto services = services_();
    bool may = false;
    json out = json::array();
    for (const auto& service : *services) {
        if (!service.follow_places || !service.servers.contains(caller)) {
            continue;
        }
        may = true;
        for (const auto& user : service.users) {
            const auto place = user.gpsi.empty() ? std::nullopt : book_.of(user.gpsi);
            const auto metres = place ? metres_to(areas, place->location, cells_) : std::nullopt;
            if (!metres.has_value() || *metres > range) {
                continue;
            }
            json one{{"valTgtUe", user.target()},
                     {"locInfo", place->location},
                     {"valSvcId", service.id}};
            if (place->since.has_value()) {
                one["timeStamp"] = sbi_core::format_rfc3339(*place->since);
            }
            out.push_back(std::move(one));
        }
    }
    if (!may) {
        return tl::make_unexpected(
            Refusal{.status = 403,
                    .why = "no service of the caller has its users followed (follow_places)",
                    .where = ""});
    }
    return out;
}

} // namespace seal
