#include "events.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>

namespace seal {

using nlohmann::json;
using ue_tracking::Rules;

namespace {

constexpr const char* kGroupCreated = "GM_GROUP_CREATE";
constexpr const char* kGroupChanged = "GM_GROUP_INFO_CHANGE";
constexpr const char* kGroupEnded = "GM_GROUP_DELETION";
constexpr const char* kProfileChanged = "CM_USER_PROFILE_CHANGE";
constexpr const char* kMoved = "LM_LOCATION_INFO_CHANGE";
constexpr const char* kDeviation = "LM_LOCATION_DEVIATION_MONITOR";
constexpr const char* kArea = "LM_LOCATION_AREA_MONITOR";

// Table 7.5.1.6-1, the first being the lowest bit: LM_LocationInfoChange (3), GM_GroupInfoChange
// (4), CM_UserProfileChange (5), GM_GroupCreate (6), LM_LocationDeviation (9),
// LM_LocationAreaMonitor (11), SubscUpdate (12), PartialFailureSupport (15), ValSrvArea (16) and
// GM_GroupDeletion (18).
constexpr std::uint64_t kFeatures = 0x2CD3C;
constexpr std::uint64_t kPlaceFeatures = 0x8504;
constexpr std::uint64_t kPartialFailure = 0x4000;

std::uint64_t common_features(const json& content, bool places) {
    // SupportedFeatures is hexadecimal; ours are in its last 16 digits.
    const auto wanted = content.value("suppFeat", std::string{});
    const auto last = wanted.substr(wanted.size() > 16 ? wanted.size() - 16 : 0);
    return last.empty() ? 0
                        : std::stoull(last, nullptr, 16) &
                              (places ? kFeatures : kFeatures & ~kPlaceFeatures);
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

json circle(const ue_tracking::Coordinates& at, double metres) {
    return area_of({{"shape", "POINT_UNCERTAINTY_CIRCLE"},
                    {"point", {{"lat", at.latitude}, {"lon", at.longitude}}},
                    {"uncertainty", metres}});
}

} // namespace

Events::Events(nf_config::StateMap& state,
               Mailbox::Settings settings,
               const Groups& groups,
               std::optional<Places> places,
               Mailbox::Deliver deliver)
    : groups_(groups), places_(places),
      mailbox_(state, settings, std::move(deliver), [](const std::string& id, const json& news) {
          return json{{"subscriptionId", id}, {"eventDetails", news}};
      }) {}

std::optional<Refusal> Events::check_groups(Asked& asked) const {
    if (!asked.event.contains("valGroups")) {
        return bad("which groups is missing", "/valGroups");
    }
    asked.any = false;
    asked.missing_kind = "valGrpIds";
    const auto known = groups_.list(asked.services, asked.caller, "", "");
    for (auto& filter : asked.event.at("valGroups")) {
        json found = json::array();
        for (const auto& id : filter.at("valGrpIds")) {
            auto one = filter;
            one["valGrpIds"] = json::array({id});
            bool is_there = false;
            for (const auto& [_, document] : known) {
                if (selects(one, document)) {
                    asked.report["valGroupDocuments"].push_back(document);
                    is_there = true;
                }
            }
            (is_there ? found : asked.missing).push_back(id);
        }
        asked.any = asked.any || !found.empty();
        filter["valGrpIds"] = std::move(found);
    }
    std::erase_if(asked.event.at("valGroups").get_ref<json::array_t&>(),
                  [](const json& filter) { return filter.at("valGrpIds").empty(); });
    return std::nullopt;
}

// `places`: their places are asked for, not their profiles.
std::optional<Refusal> Events::check_users(Asked& asked, bool places) const {
    if (!asked.event.contains("identities")) {
        return bad("the users are missing", "/identities");
    }
    asked.any = false;
    asked.missing_kind = "valTgtUes";
    for (auto& filter : asked.event.at("identities")) {
        // Only for features that are not offered.
        for (const char* extra :
             {"suppLoc", "locQoS", "velocityReq", "locDataStatsReq", "dataStatisticsReq"}) {
            filter.erase(extra);
        }
        const auto of = services_of_filter(filter, asked.mine);
        json found = json::array();
        for (const auto& target : filter.value("valTgtUes", json::array())) {
            const auto gpsi = gpsi_of(asked.services, of, target);
            const bool is_there =
                places ? gpsi.has_value() : std::ranges::any_of(of, [&](const std::string& id) {
                    return find_service(asked.services, id)->find(target) != nullptr;
                });
            (is_there ? found : asked.missing).push_back(target);
            if (!places) {
                for (auto& profile : seal::profiles(asked.services, of, target)) {
                    asked.report["profileDocs"].push_back(std::move(profile));
                }
            } else if (const auto place = gpsi ? places_->book.of(*gpsi) : std::nullopt) {
                asked.report["lmInfos"].push_back(
                    {{"valTgtUe", target}, {"locInfo", place->location}});
            }
        }
        asked.any = asked.any || !found.empty();
        filter["valTgtUes"] = std::move(found);
    }
    std::erase_if(asked.event.at("identities").get_ref<json::array_t&>(),
                  [](const json& filter) { return filter.at("valTgtUes").empty(); });
    return std::nullopt;
}

std::optional<Refusal> Events::check_deviation(Asked& asked) const {
    if (!asked.event.contains("areaInt")) {
        return bad("the users and the area are missing", "/areaInt");
    }
    asked.any = false;
    asked.missing_kind = "valTgtUes";
    for (auto& filter : asked.event.at("areaInt")) {
        filter.erase("geofCond"); // its feature is not offered
        if (filter.contains("locInt")) {
            const auto shape = filter.at("locInt").value("geographicArea", json::object());
            if (const auto why = unusable_shape(shape)) {
                return bad(*why, "/areaInt");
            }
        } else if (filter.contains("valSvcId")) { // a ValSvcAreaId, in spite of its name
            if (!places_->areas.find(asked.caller, filter.at("valSvcId").get<std::string>())) {
                return Refusal{.status = 404, .why = "no such service area", .where = ""};
            }
        } else if (!filter.contains("dynamicLoc") ||
                   !gpsi_of(asked.services, asked.mine, filter.at("dynamicLoc").at("valTgtUe"))) {
            return bad("there is no area", "/areaInt");
        }
        json found = json::array();
        for (const auto& target : filter.at("tgtUes")) {
            (gpsi_of(asked.services, asked.mine, target) ? found : asked.missing).push_back(target);
        }
        asked.any = asked.any || !found.empty();
        filter["tgtUes"] = std::move(found);
    }
    std::erase_if(asked.event.at("areaInt").get_ref<json::array_t&>(),
                  [](const json& filter) { return filter.at("tgtUes").empty(); });
    return std::nullopt;
}

std::optional<Refusal> Events::check_area(Asked& asked) const {
    if (!asked.event.contains("locAreaMon")) {
        return bad("the area is missing", "/locAreaMon");
    }
    for (const auto& filter : asked.event.at("locAreaMon")) {
        const auto& area = filter.at("locInfoCri");
        if (filter.contains("trigEvnts")) {
            return bad("a distance as the reason is not offered", "/locAreaMon");
        }
        if (filter.contains("valServiceId") &&
            !asked.mine.contains(filter.at("valServiceId").get<std::string>())) {
            return Refusal{.status = 403, .why = "the caller does not act for it", .where = ""};
        }
        if (area.contains("geoArea")) {
            if (const auto why = unusable_shape(area.at("geoArea"))) {
                return bad(*why, "/locAreaMon");
            }
        } else if (area.contains("refUe")) {
            if (!gpsi_of(asked.services, asked.mine, area.at("refUe").at("valTgtUe"))) {
                return Refusal{.status = 404, .why = "no such user", .where = ""};
            }
        } else if (!area.contains("valSvcAreaId") ||
                   !places_->areas.find(asked.caller, area.at("valSvcAreaId").get<std::string>())) {
            return Refusal{.status = 404, .why = "no such service area", .where = ""};
        }
    }
    return std::nullopt;
}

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
    const auto features = common_features(content, places_.has_value());
    json reports = json::array();
    auto& events = content.at("eventSubs");
    for (std::size_t i = 0; i < events.size(); ++i) {
        auto& event = events.at(i);
        event.erase("partialFailRep"); // the server's own
        const auto kind = event.at("eventId").get<std::string>();
        json report{{"eventId", kind}};
        Asked asked{
            .services = services, .caller = caller, .mine = mine, .event = event, .report = report};
        std::optional<Refusal> wrong;
        if (kind == kGroupChanged) {
            wrong = check_groups(asked);
        } else if (kind == kProfileChanged) {
            wrong = check_users(asked, false);
        } else if (kind == kMoved && places_) {
            wrong = check_users(asked, true);
        } else if (kind == kDeviation && places_) {
            wrong = check_deviation(asked);
        } else if (kind == kArea && places_) {
            wrong = check_area(asked);
        } else if (kind != kGroupCreated && kind != kGroupEnded) {
            wrong = bad(kind + " is not offered", "/eventId");
        }
        if (wrong.has_value()) {
            if (!wrong->where.empty()) {
                wrong->where.insert(0, "/eventSubs/" + std::to_string(i));
            }
            return tl::make_unexpected(*std::move(wrong));
        }
        auto& missing = asked.missing;
        if (!asked.any || (!missing.empty() && (features & kPartialFailure) == 0)) {
            return tl::make_unexpected(Refusal{
                .status = 404,
                .why = missing.empty() ? kind + " names nobody"
                                       : "not known to a service of the caller: " + missing.dump(),
                .where = ""});
        }
        if (!missing.empty()) {
            event["partialFailRep"] = {{asked.missing_kind, std::move(missing)}};
        }
        if (report.size() > 1) {
            reports.push_back(std::move(report));
        }
    }
    content.erase("eventDetails");
    content.erase("requestTestNotification"); // its feature is not offered
    content.erase("websockNotifConfig");
    if (content.contains("suppFeat")) {
        content["suppFeat"] = hexadecimal(features);
    }
    const auto until = mailbox_.end_of(rules->until);
    content["eventReq"]["monDur"] = sbi_core::format_rfc3339(until);
    const auto uri = content.at("notificationDestination").get<std::string>();
    return Checked{.subscription = {.owner = caller,
                                    .uri = uri,
                                    .content = std::move(content),
                                    .until = until,
                                    .most = static_cast<int>(rules->most)},
                   .reports = std::move(reports),
                   .at_once = rules->at_once};
}

tl::expected<Events::Subscription, Refusal>
Events::subscribe(const ValServices& services, const std::string& caller, json content) {
    auto wanted = checked(services, caller, std::move(content));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    auto& subscription = wanted->subscription;
    auto shown = subscription.content;
    if (wanted->at_once && !wanted->reports.empty()) {
        shown["eventDetails"] = std::move(wanted->reports);
        if (subscription.most == 1) { // it has heard all that it asked for
            return Subscription{.id = sbi_core::generate_uuid_v4(), .content = std::move(shown)};
        }
        subscription.most = std::max(subscription.most - 1, 0);
    }
    return mailbox_.add(subscription).map([&](const std::string& id) {
        return Subscription{.id = id, .content = std::move(shown)};
    });
}

tl::expected<json, Refusal> Events::put(const ValServices& services,
                                        const std::string& caller,
                                        const std::string& id,
                                        json content) {
    const auto wanted = checked(services, caller, std::move(content));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    return mailbox_.replace(id, wanted->subscription).map([&] {
        return wanted->subscription.content;
    });
}

tl::expected<json, Refusal> Events::replace(const ValServices& services,
                                            const std::string& caller,
                                            const std::string& id,
                                            json content) {
    const auto before = mailbox_.content(caller, id);
    return before.has_value() ? put(services, caller, id, std::move(content)) : before;
}

tl::expected<json, Refusal> Events::change(const ValServices& services,
                                           const std::string& caller,
                                           const std::string& id,
                                           const json& patch) {
    auto content = mailbox_.content(caller, id);
    if (!content.has_value()) {
        return content;
    }
    content->update(patch); // each attribute is replaced as a whole
    return put(services, caller, id, *std::move(content));
}

tl::expected<void, Refusal> Events::end(const std::string& caller, const std::string& id) {
    return mailbox_.end(caller, id);
}

void Events::tell(
    const std::function<json(const Mailbox::Reader& reader, const json& event)>& detail) {
    mailbox_.tell([&](const Mailbox::Reader& reader) {
        json news = json::array();
        for (const auto& event : reader.content.at("eventSubs")) {
            if (auto one = detail(reader, event); !one.is_null()) {
                news.push_back(std::move(one));
            }
        }
        return news;
    });
}

void Events::group(const ValServices& services, const json& before, const json& after) {
    if (before == after) {
        return;
    }
    const auto& document = after.is_null() ? before : after;
    const std::string kind = before.is_null()  ? kGroupCreated
                             : after.is_null() ? kGroupEnded
                                               : kGroupChanged;
    tell([&](const Mailbox::Reader& reader, const json& event) -> json {
        if (event.at("eventId") != kind ||
            !acts_for_one_of(services_of(services, reader.owner), document) ||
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
    tell([&](const Mailbox::Reader& reader, const json& event) -> json {
        if (event.at("eventId") != kProfileChanged) {
            return {};
        }
        json documents = json::array();
        const auto mine = services_of(after, reader.owner);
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

void Events::moved(const ValServices& services, const std::string& gpsi, const Place& place) {
    tell([&](const Mailbox::Reader& reader, const json& event) -> json {
        if (event.at("eventId") != kMoved) {
            return {};
        }
        json infos = json::array();
        const auto mine = services_of(services, reader.owner);
        for (const auto& filter : event.at("identities")) {
            const auto of = services_of_filter(filter, mine);
            for (const auto& target : filter.at("valTgtUes")) {
                if (gpsi_of(services, of, target) != gpsi) {
                    continue;
                }
                json info{{"valTgtUe", target}, {"locInfo", place.location}};
                if (place.since.has_value()) {
                    info["timeStamp"] = sbi_core::format_rfc3339(*place.since);
                }
                if (filter.contains("valSvcId")) {
                    info["valSvcId"] = filter.at("valSvcId");
                }
                infos.push_back(std::move(info));
            }
        }
        return infos.empty() ? json() : json{{"eventId", kMoved}, {"lmInfos", std::move(infos)}};
    });
}

json Events::around(const ValServices& services,
                    const std::set<std::string>& of,
                    const json& reference) const {
    const auto gpsi = gpsi_of(services, of, reference.at("valTgtUe"));
    const auto place = gpsi ? places_->book.of(*gpsi) : std::nullopt;
    const auto at =
        place ? ue_tracking::coordinates_of(place->location, places_->cells) : std::nullopt;
    return at ? circle(*at,
                       reference.at("proxRange").get<double>() +
                           reference.value("proxRangeFrac", 0.0))
              : json();
}

// array(LocationDevMonReport).
json Events::deviations(const ValServices& services,
                        const Mailbox::Reader& reader,
                        const json& event,
                        Clock::time_point now) {
    json out = json::array();
    const auto mine = services_of(services, reader.owner);
    for (const auto& filter : event.at("areaInt")) {
        json areas;
        if (filter.contains("locInt")) {
            areas = area_of(filter.at("locInt").at("geographicArea"));
        } else if (filter.contains("valSvcId")) {
            areas = places_->areas.find(reader.owner, filter.at("valSvcId").get<std::string>())
                        .value_or(json());
        } else {
            areas = around(services, mine, filter.at("dynamicLoc"));
        }
        const std::chrono::seconds again(std::max(1, filter.at("notInt").get<int>()));
        for (const auto& target : filter.at("tgtUes")) {
            const auto gpsi = gpsi_of(services, mine, target);
            const auto place = gpsi ? places_->book.of(*gpsi) : std::nullopt;
            const auto is = place && !areas.is_null()
                                ? inside(areas, place->location, places_->cells)
                                : std::nullopt;
            const auto key = reader.id + filter.dump() + target.dump();
            const auto before = deviations_.find(key);
            if (!is.has_value()) {
                continue; // nothing is known, so nothing was told either
            }
            const std::string what = *is ? "NOTIFY_PRESENCE" : "NOTIFY_ABSENCE";
            const bool other = before == deviations_.end() || before->second.what != what;
            // While a subscriber is away, it does not get the same again and again.
            const bool repeat = !other && reader.nothing_waits && now - before->second.at >= again;
            next_deviations_[key] =
                other || repeat ? Told{.what = what, .at = now} : before->second;
            const auto asked = filter.value("events", json::array());
            if ((other || repeat) &&
                (asked.empty() || std::ranges::find(asked, json(what)) != asked.end())) {
                out.push_back(
                    {{"tgtUes", {target}}, {"locInfo", place->location}, {"notifType", what}});
            }
        }
    }
    return out;
}

// array(LocationAreaMonReport).
json Events::in_and_out(const ValServices& services,
                        const Mailbox::Reader& reader,
                        const json& event) {
    json out = json::array();
    for (const auto& filter : event.at("locAreaMon")) {
        auto of = services_of(services, reader.owner);
        const auto& area = filter.at("locInfoCri");
        json areas;
        json host;
        if (area.contains("geoArea")) {
            areas = area_of(area.at("geoArea"));
        } else if (area.contains("refUe")) {
            areas = around(services, of, area.at("refUe"));
            host = area.at("refUe").at("valTgtUe");
        } else {
            areas = places_->areas.find(reader.owner, area.at("valSvcAreaId").get<std::string>())
                        .value_or(json());
        }
        if (filter.contains("valServiceId")) {
            const auto id = filter.at("valServiceId").get<std::string>();
            of = of.contains(id) ? std::set{id} : std::set<std::string>{};
        }
        const auto key = reader.id + filter.dump();
        const auto before = present_.find(key);
        if (areas.is_null()) { // the phone in the middle is not known now
            if (before != present_.end()) {
                next_present_[key] = before->second;
            }
            continue;
        }
        std::set<json> now;
        for (const auto& id : of) {
            for (const auto& user : find_service(services, id)->users) {
                const auto place = user.gpsi.empty() ? std::nullopt : places_->book.of(user.gpsi);
                if (place && user.target() != host &&
                    inside(areas, place->location, places_->cells).value_or(false)) {
                    now.insert(user.target());
                }
            }
        }
        json in = json::array();
        json left = json::array();
        if (before != present_.end()) {
            std::ranges::set_difference(now, before->second, std::back_inserter(in));
            std::ranges::set_difference(before->second, now, std::back_inserter(left));
        }
        const bool first = before == present_.end();
        next_present_[key] = now;
        if (first ? now.empty() : in.empty() && left.empty()) {
            continue;
        }
        json report = json::object();
        if (!now.empty()) {
            report["curPreUEs"] = now;
        }
        if (!first) {
            auto& moves = report["moveInOutUEs"];
            moves = json::object();
            if (!in.empty()) {
                moves["numUEsMovedIn"] = in.size();
                moves["moveInUEs"] = std::move(in);
            }
            if (!left.empty()) {
                moves["numUEsMovedOut"] = left.size();
                moves["moveOutUEs"] = std::move(left);
            }
        }
        out.push_back(std::move(report));
    }
    return out;
}

void Events::watch(const ValServices& services, Clock::time_point now) {
    next_deviations_.clear();
    next_present_.clear();
    tell([&](const Mailbox::Reader& reader, const json& event) -> json {
        if (event.at("eventId") == kDeviation) {
            auto reports = deviations(services, reader, event, now);
            return reports.empty() ? json()
                                   : json{{"eventId", kDeviation}, {"locAdhr", std::move(reports)}};
        }
        if (event.at("eventId") == kArea) {
            auto reports = in_and_out(services, reader, event);
            return reports.empty()
                       ? json()
                       : json{{"eventId", kArea}, {"locAreaMonRep", std::move(reports)}};
        }
        return {};
    });
    deviations_.swap(next_deviations_); // only of subscriptions that are still there
    present_.swap(next_present_);
}

std::set<std::string> Events::wanted(const ValServices& services) {
    std::set<std::string> out;
    tell([&](const Mailbox::Reader& reader, const json& event) -> json {
        const auto mine = services_of(services, reader.owner);
        const auto want = [&](const std::set<std::string>& of, const json& target) {
            if (auto gpsi = gpsi_of(services, of, target)) {
                out.insert(*std::move(gpsi));
            }
        };
        const auto& kind = event.at("eventId");
        for (const auto& filter :
             event.value(kind == kMoved ? "identities" : "none", json::array())) {
            for (const auto& target : filter.at("valTgtUes")) {
                want(services_of_filter(filter, mine), target);
            }
        }
        for (const auto& filter :
             event.value(kind == kDeviation ? "areaInt" : "none", json::array())) {
            for (const auto& target : filter.at("tgtUes")) {
                want(mine, target);
            }
            if (filter.contains("dynamicLoc")) {
                want(mine, filter.at("dynamicLoc").at("valTgtUe"));
            }
        }
        for (const auto& filter :
             event.value(kind == kArea ? "locAreaMon" : "none", json::array())) {
            if (filter.at("locInfoCri").contains("refUe")) {
                want(mine, filter.at("locInfoCri").at("refUe").at("valTgtUe"));
            }
            for (const auto& id : services_of_filter(
                     filter.contains("valServiceId") ? json{{"valSvcId", filter.at("valServiceId")}}
                                                     : json::object(),
                     mine)) {
                for (const auto& user : find_service(services, id)->users) {
                    if (!user.gpsi.empty()) {
                        out.insert(user.gpsi);
                    }
                }
            }
        }
        return {};
    });
    return out;
}

} // namespace seal
