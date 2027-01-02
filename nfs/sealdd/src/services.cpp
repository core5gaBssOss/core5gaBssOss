#include "services.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cstdio>

namespace sealdd {

using nlohmann::json;

json User::target() const {
    return user_id.empty() ? json{{"valUeId", ue_id}} : json{{"valUserId", user_id}};
}

json User::names() const {
    json out = json::object();
    if (!user_id.empty()) {
        out["valUserId"] = user_id;
    }
    if (!ue_id.empty()) {
        out["valUeId"] = ue_id;
    }
    return out;
}

bool User::is(const json& target) const {
    return (!user_id.empty() && target.value("valUserId", "") == user_id) ||
           (!ue_id.empty() && target.value("valUeId", "") == ue_id);
}

const User* Service::find(const json& target) const {
    const auto it = std::ranges::find_if(users, [&](const User& user) { return user.is(target); });
    return it == users.end() ? nullptr : &*it;
}

const User* Service::by_gpsi(const std::string& gpsi) const {
    const auto it = std::ranges::find(users, gpsi, &User::gpsi);
    return it == users.end() ? nullptr : &*it;
}

tl::expected<Services, std::string> parse_services(const json& setting) {
    Services out;
    try {
        for (const auto& entry : setting) {
            Service one;
            entry.at("service_id").get_to(one.id);
            entry.at("servers").get_to(one.servers);
            entry.at("hosts").get_to(one.hosts);
            one.next_server = entry.value("next_server", "");
            for (const auto& user : entry.at("users")) {
                one.users.push_back({.user_id = user.value("user_id", ""),
                                     .ue_id = user.value("ue_id", ""),
                                     .gpsi = user.at("gpsi").get<std::string>()});
                const auto& last = one.users.back();
                if (last.gpsi.empty() || (last.user_id.empty() && last.ue_id.empty())) {
                    return tl::make_unexpected("a user needs a gpsi, and a user_id or a ue_id");
                }
                if (std::ranges::count(one.users, last.gpsi, &User::gpsi) > 1) {
                    return tl::make_unexpected(last.gpsi + " is there twice");
                }
            }
            if (one.id.empty() || out.contains(one.id)) {
                return tl::make_unexpected("each service needs a service_id of its own");
            }
            if (!one.next_server.empty() && !one.next_server.starts_with("https://")) {
                return tl::make_unexpected("next_server must be an https URL");
            }
            out.emplace(one.id, std::move(one));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

std::vector<const Service*>
mine(const Services& services, const std::string& caller, const std::vector<std::string>& ids) {
    std::vector<const Service*> out;
    for (const auto& id : ids) {
        const auto it = services.find(id);
        if (it != services.end() && it->second.servers.contains(caller)) {
            out.push_back(&it->second);
        }
    }
    return out;
}

tl::expected<Peers, std::string> parse_peers(const json& setting) {
    Peers out;
    try {
        for (const auto& entry : setting) {
            const auto url = entry.at("base_url").get<std::string>();
            if (!url.starts_with("https://") || url.ends_with("/") ||
                !out.emplace(entry.at("server_id").get<std::string>(), url).second) {
                return tl::make_unexpected(
                    "each server needs a server_id of its own and an https base_url");
            }
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

namespace {

// TimeOfDay: "hh:mm:ss" with "Z", an offset or nothing (UTC here). The seconds of the day in UTC,
// which may be under 0 or over a day.
std::optional<std::chrono::seconds> time_of_day(const std::string& text) {
    int hours = 0;
    int minutes = 0;
    int seconds = 0;
    int used = 0;
    if (std::sscanf(text.c_str(), "%2d:%2d:%2d%n", &hours, &minutes, &seconds, &used) != 3 ||
        hours < 0 || hours > 23 || minutes < 0 || minutes > 59 || seconds < 0 || seconds > 60) {
        return std::nullopt;
    }
    auto rest = text.substr(static_cast<std::size_t>(used));
    if (rest.starts_with(".")) {
        rest = rest.substr(std::min(rest.find_first_of("Z+-"), rest.size()));
    }
    const std::chrono::seconds at(hours * 3600 + minutes * 60 + seconds);
    if (rest.empty() || rest == "Z") {
        return at;
    }
    char sign = 0;
    if (std::sscanf(rest.c_str(), "%c%2d:%2d", &sign, &hours, &minutes) != 3 ||
        (sign != '+' && sign != '-')) {
        return std::nullopt;
    }
    const std::chrono::seconds offset(hours * 3600 + minutes * 60);
    return sign == '+' ? at - offset : at + offset;
}

} // namespace

std::optional<bool> is_time(const json& policy, Clock::time_point now) {
    if (policy.contains("timeWindow")) {
        const auto& window = policy.at("timeWindow");
        const auto start = sbi_core::parse_rfc3339(window.at("startTime").get<std::string>());
        const auto stop = sbi_core::parse_rfc3339(window.at("stopTime").get<std::string>());
        if (!start || !stop) {
            return std::nullopt;
        }
        if (now < *start || now >= *stop) {
            return false;
        }
    }
    if (!policy.contains("schedule")) {
        return true;
    }
    using std::chrono::days;
    const auto today = std::chrono::floor<days>(now);
    bool any = false;
    for (const auto& one : policy.at("schedule")) {
        const auto start = time_of_day(one.value("timeOfDayStart", "00:00:00"));
        const auto stop = time_of_day(one.value("timeOfDayEnd", "00:00:00"));
        if (!start || !stop) {
            return std::nullopt;
        }
        const auto length = *stop > *start ? *stop - *start : *stop - *start + days(1);
        const auto wanted = one.value("daysOfWeek", std::vector<unsigned>{});
        for (const int back : {2, 1, 0, -1}) { // it may have begun on another day
            const auto day = today - days(back);
            const auto weekday = std::chrono::weekday(day).iso_encoding(); // 1: Monday
            if ((wanted.empty() || std::ranges::find(wanted, weekday) != wanted.end()) &&
                now >= day + *start && now < day + *start + length) {
                any = true;
            }
        }
    }
    return any;
}

} // namespace sealdd
