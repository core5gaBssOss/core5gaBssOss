#include "place_history.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

std::int64_t seconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
}
Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}
std::set<std::string>
chosen(const ValServices& services, const std::string& caller, const std::string& service) {
    auto mine = services_of(services, caller);
    if (!service.empty()) {
        mine = mine.contains(service) ? std::set{service} : std::set<std::string>{};
    }
    return mine;
}
tl::expected<Trigger, Refusal> trigger_of(const json& content) {
    return Trigger::parse(content.value("triggerConds", json()),
                          content.contains("locArea"),
                          std::chrono::seconds(0));
}

} // namespace

PlaceHistory::PlaceHistory(nf_config::StateMap& state,
                           Settings settings,
                           const PlaceBook& book,
                           const Cells& cells)
    : state_(state), settings_(settings), book_(book), cells_(cells) {
    for (const auto& [id, text] : state_.load()) {
        const auto kept = json::parse(text);
        tracings_[id] = {
            .owner = kept.at("owner").get<std::string>(),
            .content = kept.at("content"),
            .until = Clock::time_point(std::chrono::seconds(kept.at("until").get<std::int64_t>())),
            .places = kept.at("places"),
            .past = {}};
    }
}

void PlaceHistory::store(const std::string& id, const Tracing& tracing) {
    state_.put(id,
               json{{"owner", tracing.owner},
                    {"content", tracing.content},
                    {"until", seconds(tracing.until)},
                    {"places", tracing.places}}
                   .dump());
}

std::optional<Refusal> PlaceHistory::check(const ValServices& services,
                                           const std::string& caller,
                                           json& content,
                                           Clock::time_point& until) const {
    const auto of = chosen(services, caller, content.value("valServiceId", std::string{}));
    if (of.empty()) {
        return Refusal{.status = 403, .why = "the caller acts for no such service", .where = ""};
    }
    if (!gpsi_of(services, of, content.at("target")).has_value()) {
        return Refusal{.status = 404, .why = "no such user of its services", .where = ""};
    }
    for (const char* other : {"locQoS", "posMethod"}) { // the NEF of this core says the cell
        if (content.contains(other)) {
            return bad("places are known by cell, it cannot be chosen", std::string("/") + other);
        }
    }
    if (const auto why =
            content.contains("locArea") ? unusable_area(content.at("locArea")) : std::nullopt) {
        return bad(*why, "/locArea");
    }
    if (const auto trigger = trigger_of(content); !trigger.has_value()) {
        return bad(trigger.error().why, "/triggerConds" + trigger.error().where);
    }
    const auto length =
        std::min(settings_.longest,
                 std::chrono::seconds(content.value("duration", settings_.longest.count())));
    until = Clock::now() + length;
    content["duration"] = length.count();
    if (content.contains("suppFeat")) {
        content["suppFeat"] = "0"; // 7.1.4.8 has none
    }
    return std::nullopt;
}

tl::expected<std::string, Refusal>
PlaceHistory::create(const ValServices& services, const std::string& caller, json& content) {
    Tracing tracing{
        .owner = caller, .content = {}, .until = {}, .places = json::array(), .past = {}};
    if (auto wrong = check(services, caller, content, tracing.until)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    tracing.content = content;
    tracing.past.due = true; // where the user is now is the first place
    const std::lock_guard lock(mutex_);
    if (tracings_.size() >= settings_.most) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many configurations", .where = ""});
    }
    auto id = sbi_core::generate_uuid_v4();
    store(id, tracing);
    tracings_[id] = std::move(tracing);
    return id;
}

tl::expected<const PlaceHistory::Tracing*, Refusal>
PlaceHistory::mine(const std::string& caller, const std::string& id) const {
    const auto known = tracings_.find(id);
    if (known == tracings_.end()) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such configuration", .where = ""});
    }
    if (known->second.owner != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return &known->second;
}

tl::expected<json, Refusal> PlaceHistory::read(const std::string& caller,
                                               const std::string& id) const {
    const std::lock_guard lock(mutex_);
    return mine(caller, id).map([](const Tracing* tracing) { return tracing->content; });
}

tl::expected<json, Refusal> PlaceHistory::put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              json content) {
    Clock::time_point until;
    if (auto wrong = check(services, caller, content, until)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const std::lock_guard lock(mutex_);
    if (const auto before = mine(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    auto& tracing = tracings_.at(id);
    tracing.content = content;
    tracing.until = until;
    tracing.past = {};
    store(id, tracing);
    return content;
}

tl::expected<json, Refusal> PlaceHistory::replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  json content) {
    const auto before = read(caller, id);
    if (!before.has_value()) {
        return before;
    }
    if (before->at("target") != content.at("target")) { // the places are those of one user
        return tl::make_unexpected(bad("the user does not change", "/target"));
    }
    return put(services, caller, id, std::move(content));
}

tl::expected<json, Refusal> PlaceHistory::change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const json& patch) {
    auto content = read(caller, id);
    if (!content.has_value()) {
        return content;
    }
    content->update(patch);
    return put(services, caller, id, *std::move(content));
}

tl::expected<void, Refusal> PlaceHistory::end(const std::string& caller, const std::string& id) {
    const std::lock_guard lock(mutex_);
    if (const auto before = mine(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    tracings_.erase(id);
    state_.remove(id);
    return {};
}

tl::expected<json, Refusal> PlaceHistory::reports(const ValServices& services,
                                                  const std::string& caller,
                                                  const json& target,
                                                  const std::string& service,
                                                  const json& filter) const {
    const auto of = chosen(services, caller, service);
    if (of.empty()) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller acts for no such service", .where = ""});
    }
    const auto gpsi = gpsi_of(services, of, target);
    if (!gpsi.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such user of its services", .where = ""});
    }
    // ReqLocHistory: a time and a duration are from then on, a duration alone is until now, and a
    // time alone asks for the place of that moment.
    auto from = Clock::time_point::min();
    auto to = Clock::time_point::max();
    bool moment = false;
    json areas = json::array();
    if (!filter.is_null()) {
        const auto length = std::chrono::seconds(filter.value("duration", 0));
        if (filter.contains("time")) {
            const auto time = sbi_core::parse_rfc3339(filter.at("time").get<std::string>());
            if (!time.has_value()) {
                return tl::make_unexpected(bad("it is no time", "/time"));
            }
            moment = !filter.contains("duration");
            from = moment ? from : *time;
            to = *time + length;
        } else if (filter.contains("duration")) {
            from = Clock::now() - length;
        }
        if (filter.contains("locArea")) {
            if (const auto why = unusable_area(filter.at("locArea"))) {
                return tl::make_unexpected(bad(*why, "/locArea"));
            }
            areas.push_back(filter.at("locArea"));
        }
    }
    std::map<std::pair<std::int64_t, std::string>, json> found; // once, if two kept it
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [id, tracing] : tracings_) {
            if (tracing.owner != caller) {
                continue;
            }
            for (const auto& place : tracing.places) {
                const Clock::time_point at{
                    std::chrono::seconds(place.at("at").get<std::int64_t>())};
                if (place.at("gpsi") == *gpsi && at >= from && at <= to) {
                    found[{seconds(at), place.at("location").dump()}] = place.at("location");
                }
            }
        }
    }
    if (moment && !found.empty()) {
        found.erase(found.begin(), std::prev(found.end()));
    }
    const auto name = target.contains("valUserId") ? target.at("valUserId").get<std::string>()
                                                   : target.at("valUeId").get<std::string>();
    json out = json::array();
    for (const auto& [when, location] : found) {
        if (!areas.empty() && !inside(areas, location, cells_).value_or(false)) {
            continue;
        }
        out.push_back(
            {{"targets", {target}},
             {"locData", {{name, location}}},
             {"timestamp",
              sbi_core::format_rfc3339(Clock::time_point(std::chrono::seconds(when.first)))}});
    }
    return out;
}

std::set<std::string> PlaceHistory::wanted(const ValServices& services) const {
    std::set<std::string> out;
    const auto now = Clock::now();
    const std::lock_guard lock(mutex_);
    for (const auto& [id, tracing] : tracings_) {
        const auto of =
            chosen(services, tracing.owner, tracing.content.value("valServiceId", std::string{}));
        if (auto gpsi = gpsi_of(services, of, tracing.content.at("target"));
            gpsi.has_value() && tracing.until > now) {
            out.insert(*std::move(gpsi));
        }
    }
    return out;
}

void PlaceHistory::record(const ValServices& services, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    for (auto it = tracings_.begin(); it != tracings_.end();) {
        auto& [id, tracing] = *it;
        auto& places = tracing.places;
        bool changed = false;
        while (!places.empty() &&
               places.front().at("at").get<std::int64_t>() < seconds(now - settings_.kept)) {
            places.erase(places.begin());
            changed = true;
        }
        if (tracing.until <= now) {
            if (places.empty()) {
                state_.remove(id);
                it = tracings_.erase(it);
                continue;
            }
        } else {
            const auto& content = tracing.content;
            const auto gpsi =
                gpsi_of(services,
                        chosen(services, tracing.owner, content.value("valServiceId", "")),
                        content.at("target"));
            const auto place = gpsi ? book_.of(*gpsi) : std::nullopt;
            const auto trigger = trigger_of(content);
            const auto areas =
                content.contains("locArea") ? json::array({content.at("locArea")}) : json::array();
            if (place && !tracing.past.last.has_value() && !places.empty() &&
                places.back().at("location") != place->location) {
                tracing.past.due = true; // it moved while the server was away
            }
            if (place && trigger &&
                trigger->due(tracing.past,
                             place->location,
                             inside(areas, place->location, cells_),
                             cells_,
                             now)) {
                places.push_back(
                    {{"gpsi", *gpsi}, {"at", seconds(now)}, {"location", place->location}});
                Trigger::done(tracing.past, now);
                changed = true;
            }
            while (places.size() > settings_.most_places) {
                places.erase(places.begin());
            }
        }
        if (changed) {
            store(id, tracing);
        }
        ++it;
    }
}

void PlaceHistory::forget(const std::string& gpsi) {
    const std::lock_guard lock(mutex_);
    for (auto& [id, tracing] : tracings_) {
        if (std::erase_if(tracing.places.get_ref<json::array_t&>(),
                          [&](const json& place) { return place.at("gpsi") == gpsi; }) > 0) {
            store(id, tracing);
        }
    }
}

} // namespace seal
