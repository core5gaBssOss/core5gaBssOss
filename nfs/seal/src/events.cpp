#include "events.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <utility>

namespace seal {

using nlohmann::json;
using ue_tracking::Clock;
using ue_tracking::Rules;

namespace {

constexpr const char* kGroupCreated = "GM_GROUP_CREATE";
constexpr const char* kGroupChanged = "GM_GROUP_INFO_CHANGE";
constexpr const char* kGroupEnded = "GM_GROUP_DELETION";
constexpr const char* kProfileChanged = "CM_USER_PROFILE_CHANGE";

// Table 7.5.1.6-1: GM_GroupInfoChange (4), CM_UserProfileChange (5), GM_GroupCreate (6),
// SubscUpdate (12), PartialFailureSupport (15) and GM_GroupDeletion (18), the first being the
// lowest bit.
constexpr std::uint64_t kFeatures = 0x24838;
constexpr std::uint64_t kPartialFailure = 0x4000;

std::uint64_t common_features(const json& content) {
    // SupportedFeatures is hexadecimal; ours are in its last 16 digits.
    const auto wanted = content.value("suppFeat", std::string{});
    const auto last = wanted.substr(wanted.size() > 16 ? wanted.size() - 16 : 0);
    return last.empty() ? 0 : std::stoull(last, nullptr, 16) & kFeatures;
}
std::string hexadecimal(std::uint64_t number) {
    std::string out;
    do {
        out.insert(out.begin(), "0123456789ABCDEF"[number % 16]);
        number /= 16;
    } while (number != 0);
    return out;
}

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}

bool acts_for_one_of(const std::set<std::string>& mine, const json& document) {
    return std::ranges::any_of(document.at("valServiceIds"), [&](const json& id) {
        return mine.contains(id.get<std::string>());
    });
}
// VALGroupFilter.
bool selects(const json& filter, const json& document) {
    const auto& ids = filter.at("valGrpIds");
    const auto& services = document.at("valServiceIds");
    return std::ranges::find(ids, document.at("valGroupId")) != ids.end() &&
           (!filter.contains("valSvcId") ||
            std::ranges::find(services, filter.at("valSvcId")) != services.end());
}
// The services of `mine` that an IdentityFilter is about.
std::set<std::string> services_of_filter(const json& filter, const std::set<std::string>& mine) {
    if (!filter.contains("valSvcId")) {
        return mine;
    }
    const auto id = filter.at("valSvcId").get<std::string>();
    return mine.contains(id) ? std::set{id} : std::set<std::string>{};
}

std::int64_t seconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
}

} // namespace

Events::Events(nf_config::StateMap& state, Settings settings, const Groups& groups, Deliver deliver)
    : settings_(settings), groups_(groups), deliver_(std::move(deliver)),
      subscriptions_(state, settings.most),
      sender_([this](const std::stop_token& stop) { send(stop); }) {}

tl::expected<Events::Checked, Refusal>
Events::checked(const ValServices& services, const std::string& caller, json content) const {
    const auto mine = services_of(services, caller);
    if (mine.empty()) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller acts for no service", .where = ""});
    }
    const auto rules = ue_tracking::parse_rules(content.at("eventReq"));
    if (!rules.has_value()) {
        return tl::make_unexpected(bad(rules.error(), "/eventReq"));
    }
    if (rules->when == Rules::When::Period) {
        return tl::make_unexpected(bad("these events are told when they happen", "/eventReq"));
    }
    const auto features = common_features(content);
    Checked out{.content = {}, .reports = json::array(), .rules = *rules};
    auto& events = content.at("eventSubs");
    for (std::size_t i = 0; i < events.size(); ++i) {
        auto& event = events.at(i);
        const auto where = "/eventSubs/" + std::to_string(i);
        event.erase("partialFailRep"); // the server's own
        const auto kind = event.at("eventId").get<std::string>();
        json missing = json::array();
        json report{{"eventId", kind}};
        bool any = true;
        const char* unknown = nullptr; // the attribute of PartialEventSubscFailRep
        if (kind == kGroupChanged) {
            if (!event.contains("valGroups")) {
                return tl::make_unexpected(bad("which groups is missing", where + "/valGroups"));
            }
            any = false;
            unknown = "valGrpIds";
            const auto known = groups_.list(services, caller, "", "");
            for (auto& filter : event.at("valGroups")) {
                json found = json::array();
                for (const auto& id : filter.at("valGrpIds")) {
                    auto one = filter;
                    one["valGrpIds"] = json::array({id});
                    bool is_there = false;
                    for (const auto& [_, document] : known) {
                        if (selects(one, document)) {
                            report["valGroupDocuments"].push_back(document);
                            is_there = true;
                        }
                    }
                    (is_there ? found : missing).push_back(id);
                }
                any = any || !found.empty();
                filter["valGrpIds"] = std::move(found);
            }
            std::erase_if(event.at("valGroups").get_ref<json::array_t&>(),
                          [](const json& filter) { return filter.at("valGrpIds").empty(); });
        } else if (kind == kProfileChanged) {
            if (!event.contains("identities")) {
                return tl::make_unexpected(bad("whose profile is missing", where + "/identities"));
            }
            any = false;
            unknown = "valTgtUes";
            for (auto& filter : event.at("identities")) {
                const auto of = services_of_filter(filter, mine);
                json found = json::array();
                for (const auto& target : filter.value("valTgtUes", json::array())) {
                    const bool is_there = std::ranges::any_of(of, [&](const std::string& id) {
                        return find_service(services, id)->find(target) != nullptr;
                    });
                    (is_there ? found : missing).push_back(target);
                    for (auto& profile : seal::profiles(services, of, target)) {
                        report["profileDocs"].push_back(std::move(profile));
                    }
                }
                any = any || !found.empty();
                filter["valTgtUes"] = std::move(found);
            }
            std::erase_if(event.at("identities").get_ref<json::array_t&>(),
                          [](const json& filter) { return filter.at("valTgtUes").empty(); });
        } else if (kind != kGroupCreated && kind != kGroupEnded) {
            return tl::make_unexpected(bad(kind + " is not offered", where + "/eventId"));
        }
        if (!any || (!missing.empty() && (features & kPartialFailure) == 0)) {
            return tl::make_unexpected(Refusal{
                .status = 404,
                .why = missing.empty() ? kind + " names nobody"
                                       : "not known to a service of the caller: " + missing.dump(),
                .where = ""});
        }
        if (!missing.empty()) {
            event["partialFailRep"] = {{unknown, std::move(missing)}};
        }
        if (report.size() > 1) {
            out.reports.push_back(std::move(report));
        }
    }
    content.erase("eventDetails");
    content.erase("requestTestNotification"); // its feature is not offered
    content.erase("websockNotifConfig");
    if (content.contains("suppFeat")) {
        content["suppFeat"] = hexadecimal(features);
    }
    const auto latest = Clock::now() + settings_.longest;
    out.rules.until = std::min(out.rules.until.value_or(latest), latest);
    content["eventReq"]["monDur"] = sbi_core::format_rfc3339(*out.rules.until);
    out.content = std::move(content);
    return out;
}

// What is kept of a subscription: `waiting` has what it still has to hear, `taken` counts what
// left.
json Events::stored(const std::string& caller, const Checked& wanted) const {
    return {{"owner", caller},
            {"content", wanted.content},
            {"ends", seconds(*wanted.rules.until)},
            {"left", wanted.rules.most == 0 ? -1 : wanted.rules.most}, // notifications
            {"waiting", json::array()},
            {"taken", 0}};
}

tl::expected<Events::Subscription, Refusal>
Events::subscribe(const ValServices& services, const std::string& caller, json content) {
    auto wanted = checked(services, caller, std::move(content));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    auto kept = stored(caller, *wanted);
    auto shown = wanted->content;
    if (wanted->rules.at_once && !wanted->reports.empty()) {
        shown["eventDetails"] = wanted->reports;
        if (wanted->rules.most > 0) {
            kept["left"] = wanted->rules.most - 1;
        }
    }
    const std::lock_guard lock(changing_);
    const auto id = subscriptions_.add(std::move(kept));
    if (!id.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many subscriptions", .where = ""});
    }
    return Subscription{.id = *id, .content = std::move(shown)};
}

tl::expected<json, Refusal> Events::mine(const std::string& caller, const std::string& id) const {
    auto kept = subscriptions_.get(id);
    if (!kept.has_value() || kept->at("ends") <= seconds(Clock::now()) || kept->at("left") == 0) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such subscription", .where = ""});
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return *std::move(kept);
}

tl::expected<json, Refusal> Events::put(const ValServices& services,
                                        const std::string& caller,
                                        const std::string& id,
                                        json content) {
    const auto wanted = checked(services, caller, std::move(content));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    const std::lock_guard lock(changing_);
    const auto before = mine(caller, id);
    if (!before.has_value()) {
        return before;
    }
    auto kept = stored(caller, *wanted);
    kept["waiting"] = before->at("waiting"); // it happened while the old one was in force
    kept["taken"] = before->at("taken");
    if (!subscriptions_.replace(id, std::move(kept))) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such subscription", .where = ""});
    }
    return wanted->content;
}

tl::expected<json, Refusal> Events::replace(const ValServices& services,
                                            const std::string& caller,
                                            const std::string& id,
                                            json content) {
    const auto before = mine(caller, id);
    return before.has_value() ? put(services, caller, id, std::move(content)) : before;
}

tl::expected<json, Refusal> Events::change(const ValServices& services,
                                           const std::string& caller,
                                           const std::string& id,
                                           const json& patch) {
    const auto before = mine(caller, id);
    if (!before.has_value()) {
        return before;
    }
    auto content = before->at("content");
    for (const auto& [name, value] : patch.items()) { // each is replaced as a whole
        content[name] = value;
    }
    return put(services, caller, id, std::move(content));
}

tl::expected<void, Refusal> Events::end(const std::string& caller, const std::string& id) {
    const std::lock_guard lock(changing_);
    if (const auto before = mine(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    subscriptions_.remove(id);
    return {};
}

void Events::tell(const std::function<json(const std::string& owner, const json& event)>& detail) {
    const std::lock_guard lock(changing_);
    bool some = false;
    for (auto& [id, kept] : subscriptions_.all()) {
        auto changed = kept;
        const auto owner = kept.at("owner").get<std::string>();
        for (const auto& event : kept.at("content").at("eventSubs")) {
            if (auto one = detail(owner, event); !one.is_null()) {
                changed["waiting"].push_back(std::move(one));
            }
        }
        if (changed == kept) {
            continue;
        }
        auto& waiting = changed["waiting"];
        while (waiting.size() > settings_.most_waiting) {
            waiting.erase(waiting.begin());
            changed["taken"] = changed.at("taken").get<std::int64_t>() + 1;
            spdlog::warn("seal: an event of subscription {} is lost, too many wait", id);
        }
        subscriptions_.replace(id, std::move(changed));
        some = true;
    }
    if (some) {
        {
            const std::lock_guard waking(waking_);
            news_ = true;
        }
        wake_.notify_one();
    }
}

void Events::group(const ValServices& services, const json& before, const json& after) {
    if (before == after) {
        return;
    }
    const auto& document = after.is_null() ? before : after;
    const std::string kind = before.is_null()  ? kGroupCreated
                             : after.is_null() ? kGroupEnded
                                               : kGroupChanged;
    tell([&](const std::string& owner, const json& event) -> json {
        if (event.at("eventId") != kind ||
            !acts_for_one_of(services_of(services, owner), document) ||
            (kind == kGroupChanged &&
             std::ranges::none_of(event.at("valGroups"),
                                  [&](const json& filter) { return selects(filter, document); }))) {
            return {};
        }
        return kind == kGroupEnded
                   ? json{{"eventId", kind}, {"valGroupIds", {document.at("valGroupId")}}}
                   : json{{"eventId", kind}, {"valGroupDocuments", {document}}};
    });
}

void Events::profiles(const ValServices& before, const ValServices& after) {
    tell([&](const std::string& owner, const json& event) -> json {
        if (event.at("eventId") != kProfileChanged) {
            return {};
        }
        json documents = json::array();
        const auto mine = services_of(after, owner);
        for (const auto& filter : event.at("identities")) {
            for (const auto& target : filter.at("valTgtUes")) {
                for (const auto& id : services_of_filter(filter, mine)) {
                    auto now = seal::profiles(after, {id}, target);
                    if (!now.empty() && now != seal::profiles(before, {id}, target)) {
                        documents.push_back(now.at(0));
                    }
                }
            }
        }
        return documents.empty()
                   ? json()
                   : json{{"eventId", kProfileChanged}, {"profileDocs", std::move(documents)}};
    });
}

// True: nothing is left to send to it.
bool Events::send_one(const std::string& id, json subscription) {
    const auto waiting = subscription.at("waiting");
    const bool over =
        subscription.at("ends") <= seconds(Clock::now()) || subscription.at("left") == 0;
    if (!over && waiting.empty()) {
        return true;
    }
    const bool taken =
        !over &&
        deliver_(subscription.at("owner").get<std::string>(),
                 subscription.at("content").at("notificationDestination").get<std::string>(),
                 {{"subscriptionId", id}, {"eventDetails", waiting}});
    if (!over && !taken) {
        return false;
    }
    const std::lock_guard lock(changing_);
    auto latest = subscriptions_.get(id); // it may have been changed or ended meanwhile
    if (!latest.has_value()) {
        return true;
    }
    if (over) {
        if (latest->at("ends") == subscription.at("ends")) { // not renewed
            subscriptions_.remove(id);
        }
        return true;
    }
    const auto sent =
        subscription.at("taken").get<std::int64_t>() + static_cast<std::int64_t>(waiting.size());
    auto& rest = (*latest)["waiting"];
    for (auto at = latest->at("taken").get<std::int64_t>(); at < sent && !rest.empty(); ++at) {
        rest.erase(rest.begin());
    }
    (*latest)["taken"] = std::max(sent, latest->at("taken").get<std::int64_t>());
    if (const auto left = latest->at("left").get<std::int64_t>(); left > 0) {
        (*latest)["left"] = left - 1;
    }
    const bool done = latest->at("left") == 0;
    const bool all = rest.empty();
    if (done) {
        subscriptions_.remove(id); // it has heard all that it asked for
    } else {
        subscriptions_.replace(id, *std::move(latest));
    }
    return done || all;
}

void Events::send(const std::stop_token& stop) {
    std::map<std::string, Clock::time_point> later; // who did not take a notification
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, settings_.again, [this] { return news_; });
            news_ = false;
        }
        const auto all = subscriptions_.all();
        std::erase_if(later, [&](const auto& one) { return !all.contains(one.first); });
        for (const auto& [id, subscription] : all) {
            if (stop.stop_requested()) {
                return;
            }
            if (const auto known = later.find(id);
                known != later.end() && known->second > Clock::now()) {
                continue;
            }
            if (send_one(id, subscription)) {
                later.erase(id);
            } else {
                later[id] = Clock::now() + settings_.again;
            }
        }
    }
}

} // namespace seal
