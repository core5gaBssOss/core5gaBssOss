#include "storage.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>

namespace sealdd {

using nlohmann::json;

namespace {

Refusal none() {
    return {.status = 404, .why = "there is no such data", .where = ""};
}
Refusal rejected(std::string why) {
    return {.status = 403, .why = std::move(why), .where = "STORAGE_REQ_REJECTED"};
}
Refusal too_long() {
    return {.status = 403, .why = "the data is too long", .where = "DATA_LENGTH_FAILURE"};
}

// Bytes of TS 29.122 is base64.
std::size_t octets_of(const json& content) {
    const auto& data = content.at("data").get_ref<const std::string&>();
    const auto ends = static_cast<std::size_t>(
        std::ranges::count(data.substr(data.size() < 2 ? 0 : data.size() - 2), '='));
    return data.size() / 4 * 3 - std::min(ends, data.size() / 4 * 3);
}

bool is_base64(const std::string& text) {
    const auto end = text.find_last_not_of('=');
    return text.size() % 4 == 0 &&
           (text.empty() || (end != std::string::npos && text.size() - end <= 3)) &&
           std::all_of(
               text.begin(),
               text.begin() + static_cast<std::ptrdiff_t>(end == std::string::npos ? 0 : end + 1),
               [](unsigned char c) { return std::isalnum(c) != 0 || c == '+' || c == '/'; });
}

std::int64_t seconds(Clock::time_point at) {
    return std::chrono::duration_cast<std::chrono::seconds>(at.time_since_epoch()).count();
}

// EntityName
const char* entity(const Storage::Caller& caller) {
    return caller.is_server ? "SEALDD_SERVER" : "VAL_SERVER";
}

const char* name_of(Storage::Right right) {
    return right == Storage::Right::Retrieve ? "RETRIEVE"
           : right == Storage::Right::Update ? "UPDATE"
                                             : "DELETE";
}

} // namespace

Storage::Storage(nf_config::StateMap& state, Settings settings, Notify notify)
    : settings_(settings), notify_(std::move(notify)), kept_(state, settings.most) {}

std::optional<Refusal> Storage::check(const json& content) const {
    if (!is_base64(content.at("data").get_ref<const std::string&>())) {
        return bad("it is no base64", "/data");
    }
    if (octets_of(content) > settings_.most_octets) {
        return too_long();
    }
    if (content.contains("expTime")) {
        const auto until = sbi_core::parse_rfc3339(content.at("expTime").get<std::string>());
        if (!until || *until <= Clock::now()) {
            return bad("it is no time in the future", "/expTime");
        }
    }
    if (content.contains("mngtSubsc")) {
        const auto& wanted = content.at("mngtSubsc");
        if (!wanted.at("notifUri").get<std::string>().starts_with("https://")) {
            return bad("it must be an https URI", "/mngtSubsc/notifUri");
        }
        if (wanted.value("repPeriodicity", 1) < 1) {
            return bad("it must be at least 1", "/mngtSubsc/repPeriodicity");
        }
    }
    return std::nullopt;
}

std::optional<Refusal> Storage::room(const std::string& owner, std::size_t octets) const {
    std::size_t all = octets;
    for (const auto& [id, one] : kept_.all()) {
        if (one.at("owner") == owner) {
            all += one.at("octets").get<std::size_t>();
        }
    }
    return all > settings_.most_of_one
               ? std::optional(rejected("the owner has no room for more data"))
               : std::nullopt;
}

tl::expected<std::string, Refusal> Storage::add(const Caller& caller, json content) {
    if (auto wrong = check(content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const std::lock_guard lock(mutex_);
    const auto octets = octets_of(content);
    if (auto full = room(caller.id, octets)) {
        return tl::make_unexpected(*std::move(full));
    }
    const auto longest = Clock::now() + settings_.longest;
    content["expTime"] = sbi_core::format_rfc3339(
        content.contains("expTime")
            ? std::min(longest,
                       sbi_core::parse_rfc3339(content.at("expTime").get<std::string>())
                           .value_or(longest))
            : longest);
    auto id =
        kept_.add({{"owner", caller.id}, {"octets", octets}, {"content", std::move(content)}});
    if (!id) {
        return tl::make_unexpected(rejected("there is no room for more data"));
    }
    return *std::move(id);
}

tl::expected<std::string, Refusal>
Storage::reserve(const Caller& caller, std::size_t octets, const std::string& filler) {
    if (octets > settings_.most_octets) {
        return tl::make_unexpected(too_long());
    }
    const std::lock_guard lock(mutex_);
    if (auto full = room(caller.id, octets)) {
        return tl::make_unexpected(*std::move(full));
    }
    // A place that nobody fills goes after an hour.
    auto id = kept_.add({{"owner", caller.id},
                         {"octets", octets},
                         {"filler", filler.empty() ? caller.id : filler},
                         {"place_until", seconds(Clock::now() + std::chrono::hours(1))}});
    if (!id) {
        return tl::make_unexpected(rejected("there is no room for more data"));
    }
    return *std::move(id);
}

tl::expected<json, Refusal>
Storage::may(const Caller& caller, const std::string& id, Right right) const {
    auto kept = kept_.get(id);
    if (!kept) {
        return tl::make_unexpected(none());
    }
    if (!kept->contains("content")) { // a place: only to fill it, or to give it back
        const bool fills = right == Right::Update && kept->at("filler") == caller.id;
        return fills || (right == Right::Delete && kept->at("owner") == caller.id)
                   ? tl::expected<json, Refusal>(*std::move(kept))
                   : tl::make_unexpected(none());
    }
    const auto& content = kept->at("content");
    if (sbi_core::parse_rfc3339(content.at("expTime").get<std::string>()).value_or(Clock::now()) <=
        Clock::now()) {
        return tl::make_unexpected(none());
    }
    if (kept->at("owner") == caller.id) {
        return *std::move(kept);
    }
    bool sees = false; // who may do nothing with it does not hear that it is there
    for (const auto& policy : content.value("ctrlPolicies", json::array())) {
        if ((policy.contains("entityId") && policy.at("entityId") != caller.id) ||
            (policy.contains("entityName") && policy.at("entityName") != entity(caller))) {
            continue;
        }
        sees = true;
        const auto& rights = policy.at("rights");
        if (std::ranges::find(rights, json(name_of(right))) != rights.end()) {
            return *std::move(kept);
        }
    }
    return tl::make_unexpected(sees ? Refusal{.status = 403,
                                              .why = "its owner does not let the caller do this",
                                              .where = ""}
                                    : none());
}

void Storage::count(const std::string& id, json& kept, const char* kind, const std::string& who) {
    if (!kept.at("content").contains("mngtSubsc")) {
        return;
    }
    auto& one = kept[kind][who];
    one = one.is_null() ? 1 : one.get<int>() + 1;
    kept["news"] = true;
    kept_.replace(id, kept);
}

tl::expected<json, Refusal> Storage::get(const Caller& caller, const std::string& id, Right right) {
    const std::lock_guard lock(mutex_);
    auto kept = may(caller, id, right);
    if (!kept) {
        return tl::make_unexpected(kept.error());
    }
    if (!kept->contains("content")) {
        return tl::make_unexpected(none());
    }
    if (right == Right::Retrieve) {
        count(id, *kept, "accesses", entity(caller));
    }
    return kept->at("content");
}

json Storage::find(const Caller& caller,
                   const std::set<std::string>& ids,
                   const std::set<std::string>& app_ids) {
    const std::lock_guard lock(mutex_);
    json out = json::array();
    for (const auto& [id, one] : kept_.all()) {
        if ((!ids.empty() && !ids.contains(id)) || !one.contains("content") ||
            (!app_ids.empty() && !app_ids.contains(one.at("content").value("appDataId", "")))) {
            continue;
        }
        if (auto kept = may(caller, id, Right::Retrieve)) {
            count(id, *kept, "accesses", entity(caller));
            out.push_back(kept->at("content"));
        }
    }
    return out;
}

tl::expected<Storage::Replaced, Refusal> Storage::replace(
    const Caller& caller, const std::string& id, const std::function<json(json before)>& change) {
    const std::lock_guard lock(mutex_);
    auto kept = may(caller, id, Right::Update);
    if (!kept) {
        return tl::make_unexpected(kept.error());
    }
    const bool filled = !kept->contains("content");
    auto content = change(filled ? json::object() : kept->at("content"));
    if (auto wrong = check(content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto owner = kept->at("owner").get<std::string>();
    if (!filled && owner != caller.id &&
        content.value("ctrlPolicies", json()) !=
            kept->at("content").value("ctrlPolicies", json())) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "only the owner says who may use the data", .where = ""});
    }
    const auto octets = octets_of(content);
    const auto before = kept->at("octets").get<std::size_t>();
    if (octets > before) {
        if (filled && before > 0) {
            return tl::make_unexpected(too_long()); // longer than what was asked for
        }
        if (auto full = room(owner, octets - before)) {
            return tl::make_unexpected(*std::move(full));
        }
    }
    const auto longest = Clock::now() + settings_.longest;
    if (!content.contains("expTime") ||
        sbi_core::parse_rfc3339(content.at("expTime").get<std::string>()).value_or(longest) >
            longest) {
        content["expTime"] = sbi_core::format_rfc3339(longest);
    }
    (*kept)["content"] = std::move(content);
    (*kept)["octets"] = octets;
    kept->erase("place_until");
    kept_.replace(id, *kept);
    if (!filled) {
        count(id, *kept, "accesses", entity(caller));
        count(id, *kept, "changes", entity(caller));
    }
    return Replaced{.filled = filled, .owner = owner};
}

tl::expected<void, Refusal> Storage::remove(const Caller& caller, const std::string& id) {
    const std::lock_guard lock(mutex_);
    if (const auto kept = may(caller, id, Right::Delete); !kept) {
        return tl::make_unexpected(kept.error());
    }
    kept_.remove(id);
    return {};
}

void Storage::look(Clock::time_point now) {
    struct News {
        std::string owner, uri;
        json notification;
    };
    std::vector<News> news;
    {
        const std::lock_guard lock(mutex_);
        for (auto& [id, one] : kept_.all()) {
            auto kept = one;
            if (!kept.contains("content")) {
                if (kept.at("place_until").get<std::int64_t>() <= seconds(now)) {
                    kept_.remove(id);
                }
                continue;
            }
            const auto& content = kept.at("content");
            const bool over =
                sbi_core::parse_rfc3339(content.at("expTime").get<std::string>()).value_or(now) <=
                now;
            if (content.contains("mngtSubsc") && kept.value("news", false)) {
                const auto& wanted = content.at("mngtSubsc");
                const auto every = wanted.value("repPeriodicity", std::int64_t{0});
                if (over || kept.value("told", std::int64_t{0}) + every <= seconds(now)) {
                    json body{{"storageId", id}, {"events", json::array()}};
                    for (const auto& [event, kind, stats, all, each] :
                         {std::tuple{"DATA_ACCESS_STATISTICS",
                                     "accesses",
                                     "accessStats",
                                     "genAccessStats",
                                     "detAccessStats"},
                          std::tuple{"DATA_MNGT_STATISTICS",
                                     "changes",
                                     "mngtStats",
                                     "genMngtStats",
                                     "detMngtStats"}}) {
                        const auto& events = wanted.at("events");
                        if (std::ranges::find(events, json(event)) == events.end() ||
                            !kept.contains(kind)) {
                            continue;
                        }
                        int sum = 0;
                        for (const auto& times : kept.at(kind)) {
                            sum += times.get<int>();
                        }
                        body["events"].push_back(event);
                        body[stats] = {{all, sum}, {each, kept.at(kind)}};
                    }
                    if (!body.at("events").empty()) {
                        news.push_back({.owner = kept.at("owner"),
                                        .uri = wanted.at("notifUri"),
                                        .notification = std::move(body)});
                    }
                    kept["told"] = seconds(now);
                    kept["news"] = false;
                    kept_.replace(id, kept);
                }
            }
            if (over) {
                kept_.remove(id);
            }
        }
    }
    for (const auto& one : news) {
        notify_(one.owner, one.uri, one.notification);
    }
}

} // namespace sealdd
