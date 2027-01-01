#include "places.hpp"

#include <utility>

namespace ees {

using nlohmann::json;
using Clock = std::chrono::system_clock;

std::optional<std::string> place_error(const json& request) {
    for (const char* name : {"gran", "locGran"}) {
        // The core knows the cell. Which form a coarser place has, the YAML leaves open.
        if (request.value(name, "CGI_ECGI") != "CGI_ECGI") {
            return std::string(name) + ": only CGI_ECGI is supported";
        }
    }
    if (request.contains("locQos")) {
        return "locQos is not supported";
    }
    const auto gpsi = request.value("ueId", "");
    if (!gpsi.starts_with("msisdn-") && !gpsi.starts_with("extid-")) {
        return "ueId: one phone is needed, by msisdn- or extid-";
    }
    return std::nullopt;
}

std::optional<std::string> place_events_error(const json& subscription) {
    if (const auto error = place_error(subscription)) {
        return error;
    }
    if (!subscription.value("notificationDestination", "").starts_with("https://")) {
        return "notificationDestination: an https URI is needed";
    }
    return event_request_error(subscription);
}

std::optional<std::string> event_request_error(const json& subscription) {
    for (const auto& [name, value] : subscription.value("eventReq", json::object()).items()) {
        if (name == "immRep" || name == "monDur" || name == "maxReportNbr" ||
            (name == "notifMethod" && value == "ON_EVENT_DETECTION")) {
            continue;
        }
        return "eventReq: " + name + " is not supported";
    }
    return std::nullopt;
}

bool PlaceWatch::over(Clock::time_point now) const {
    const auto most = content.value("/eventReq/maxReportNbr"_json_pointer, std::int64_t{0});
    return (expires.has_value() && *expires <= now) || (most > 0 && reports >= most);
}

json to_json(const PlaceWatch& watch) {
    json out{{"owner", watch.owner},
             {"content", watch.content},
             {"told", watch.told},
             {"reports", watch.reports}};
    if (watch.expires.has_value()) {
        out["expires"] =
            std::chrono::duration_cast<std::chrono::milliseconds>(watch.expires->time_since_epoch())
                .count();
    }
    return out;
}

PlaceWatch place_watch_of(const json& stored) {
    PlaceWatch out{.owner = stored.at("owner").get<std::string>(),
                   .expires = std::nullopt,
                   .content = stored.at("content"),
                   .told = stored.at("told"),
                   .reports = stored.at("reports").get<std::int64_t>()};
    if (stored.contains("expires")) {
        out.expires =
            Clock::time_point(std::chrono::milliseconds(stored.at("expires").get<std::int64_t>()));
    }
    return out;
}

std::set<std::string> Places::phones() const {
    std::set<std::string> out;
    for (const auto& [id, stored] : kept_.all()) {
        if (!place_watch_of(stored).over(Clock::now())) {
            out.insert(stored.at("content").at("ueId").get<std::string>());
        }
    }
    return out;
}

void Places::tell(const Place& place, const Send& send, const Told& told) {
    for (const auto& [id, stored] : kept_.all()) {
        const auto watch = place_watch_of(stored);
        const auto gpsi = watch.content.at("ueId").get<std::string>();
        const auto now = place(gpsi);
        if (watch.over(Clock::now()) || now.empty() || now == watch.told) {
            continue;
        }
        if (!send(watch.content.at("notificationDestination").get<std::string>(),
                  {{"subId", id},
                   {"locEvs", {{{"ueId", gpsi}, {"locInf", {{"userLocation", now}}}}}}})) {
            continue; // the next change tries again
        }
        told(watch);
        // It may have been changed or removed meanwhile.
        if (const auto latest = kept_.get(id); latest.has_value()) {
            auto kept = place_watch_of(*latest);
            kept.told = now;
            ++kept.reports;
            kept_.replace(id, to_json(kept));
        }
    }
}

bool Places::expire() {
    bool gone = false;
    for (const auto& [id, stored] : kept_.all()) {
        if (place_watch_of(stored).over(Clock::now())) {
            gone = kept_.remove(id) || gone;
        }
    }
    return gone;
}

} // namespace ees
