#include "sessions.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <utility>

#include "TS29532_Nmbsmf_MBSSession.hpp"

namespace mbsmf {
namespace {

using nlohmann::json;

constexpr const char* kExpiry = "MBS_REL_TMGI_EXPIRY"; // MbsSessionEventType of TS 29.571
constexpr const char* kDelivery = "BROADCAST_DELIVERY_STATUS";
constexpr const char* kIngress = "INGRESS_TUNNEL_ADD_CHANGE";

// What the mailbox sends about `event` to one subscriber; nothing: it did not ask for it.
json news_for(const json& subscription, const std::string& event, Time now, json more = {}) {
    auto out = json::array();
    if (std::ranges::any_of(subscription.at("eventList"),
                            [&](const json& one) { return one.at("eventType") == event; })) {
        json report{{"eventType", event}, {"timeStamp", sbi_core::format_rfc3339(now)}};
        if (!more.is_null()) {
            report.update(more);
        }
        out.push_back({{"report", std::move(report)},
                       {"correlation", subscription.value("notifyCorrelationId", "")}});
    }
    return out;
}
json delivery_status(bool started) {
    return {{"broadcastDelStatus", started ? "STARTED" : "TERMINATED"}};
}

tl::unexpected<Refusal> refused(int status, const std::string& cause, const std::string& why) {
    return tl::unexpected(Refusal{.status = status, .cause = cause, .why = why});
}

std::string upper(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}
bool same_tmgi(const json& one, const json& other) {
    return one.at("plmnId") == other.at("plmnId") &&
           upper(one.at("mbsServiceId")) == upper(other.at("mbsServiceId"));
}
std::string key_of_tai(const json& tai) {
    return tai.at("plmnId").at("mcc").get<std::string>() + "-" +
           tai.at("plmnId").at("mnc").get<std::string>() + "-" + upper(tai.at("tac"));
}

// An MbsServiceArea as whole tracking areas, and cells with the tracking area of each.
struct Places {
    std::set<std::string> whole;
    std::set<std::pair<std::string, std::string>> cells;
    bool operator==(const Places&) const = default;
};
Places places_of(const json& area) {
    Places out;
    for (const auto& tai : area.value("taiList", json::array())) {
        out.whole.insert(key_of_tai(tai));
    }
    for (const auto& one : area.value("ncgiList", json::array())) { // NcgiTai
        for (const auto& cell : one.at("cellList")) {
            out.cells.emplace(key_of_tai(one.at("tai")),
                              cell.at("plmnId").dump() + upper(cell.at("nrCellId")));
        }
    }
    return out;
}
bool overlap(const Places& one, const Places& other) {
    const auto inside = [](const Places& cells, const Places& whole) {
        return std::ranges::any_of(
            cells.cells, [&](const auto& cell) { return whole.whole.contains(cell.first); });
    };
    return std::ranges::any_of(one.whole,
                               [&](const auto& tai) { return other.whole.contains(tai); }) ||
           std::ranges::any_of(one.cells,
                               [&](const auto& cell) { return other.cells.contains(cell); }) ||
           inside(one, other) || inside(other, one);
}

std::optional<Time> time_of(const json& from, const char* name) {
    if (!from.contains(name)) {
        return std::nullopt;
    }
    const auto time = sbi_core::parse_rfc3339_to_time_t(from.at(name).get<std::string>());
    return time.has_value() ? std::optional(Time(std::chrono::seconds(*time))) : std::nullopt;
}

bool is_location_dependent(const json& session) {
    return session.value("locationDependent", false);
}

// What its maker may see: the rest is writeOnly in MbsSession.
json shown(const json& kept) {
    static constexpr std::array kShown{"mbsSessionId",
                                       "serviceType",
                                       "locationDependent",
                                       "startTime",
                                       "terminationTime",
                                       "mbsServInfo",
                                       "activityStatus",
                                       "mbsFsaIdList",
                                       "associatedSessionId",
                                       "nrRedCapUeInfo"};
    const auto& session = kept.at("session");
    json out = json::object();
    for (const char* name : kShown) {
        if (session.contains(name)) {
            out[name] = session.at(name);
        }
    }
    if (kept.contains("areaSessionId")) {
        out["areaSessionId"] = kept.at("areaSessionId");
    }
    return out;
}

// The session as MbsPolicyCtxtData of TS 29.537.
json policy_context(const json& kept) {
    const auto& session = kept.at("session");
    json out{{"mbsSessionId", session.at("mbsSessionId")}};
    for (const char* name : {"dnn", "snssai", "mbsServInfo"}) {
        if (session.contains(name)) {
            out[name] = session.at(name);
        }
    }
    if (is_location_dependent(session)) { // TS 23.247 7.1.1.3, step 22
        out["areaSessPolId"] = session.contains("areaSessionPolicyId")
                                   ? session.at("areaSessionPolicyId")
                                   : kept.at("areaSessionId");
    }
    return out;
}

// "addition" of what is not there is a change too, and "remove" of what may be left out.
tl::expected<json, Refusal>
patched(const json& target, const json& changes, const std::set<std::string>& allowed) {
    for (const auto& change : changes) {
        const auto path = change.at("path").get<std::string>();
        const auto first = path.substr(0, path.find('/', 1));
        if (!first.starts_with('/') || !allowed.contains(first.substr(1))) {
            return refused(403, "MODIFICATION_NOT_ALLOWED", path + " cannot be changed");
        }
    }
    try {
        return target.patch(changes);
    } catch (const json::exception& e) {
        return refused(400, "INVALID_MSG_FORMAT", e.what());
    }
}

} // namespace

Sessions::Sessions(nf_config::StateMap& kept,
                   Settings settings,
                   Tmgis& tmgis,
                   Policies policies,
                   ue_tracking::Mailbox& news)
    : settings_(std::move(settings)), tmgis_(tmgis), policies_(std::move(policies)), news_(news),
      sessions_(kept, settings_.most) {}

std::size_t Sessions::count() const {
    return sessions_.all().size();
}

// "the MB-SMF shall reduce the MBS service area to be within the MB-SMF service area".
tl::expected<Sessions::Area, Refusal> Sessions::served_part(const json& area) const {
    if (settings_.areas.empty()) {
        return Area{.served = area};
    }
    std::set<std::string> own;
    for (const auto& tai : settings_.areas) {
        own.insert(key_of_tai(tai));
    }
    Area out{.served = area};
    const auto keep = [&](const char* name, const auto& tai_of) {
        if (!area.contains(name)) {
            return;
        }
        auto some = json::array();
        for (const auto& one : area.at(name)) {
            if (own.contains(key_of_tai(tai_of(one)))) {
                some.push_back(one);
            }
        }
        out.smaller = out.smaller || some.size() < area.at(name).size();
        if (some.empty()) {
            out.served.erase(name);
        } else {
            out.served[name] = std::move(some);
        }
    };
    keep("taiList", [](const json& tai) { return tai; });
    keep("ncgiList", [](const json& cells) { return cells.at("tai"); });
    if (!out.served.contains("taiList") && !out.served.contains("ncgiList")) {
        return refused(403, "MBS_POLICY_CONTEXT_DENIED", "this MB-SMF serves no part of the area");
    }
    return out;
}

std::optional<Refusal>
Sessions::in_the_way(const json& session, const json& tmgi, const std::string& except) const {
    const bool by_place = is_location_dependent(session);
    const auto& id = session.at("mbsSessionId");
    const auto places = by_place ? places_of(session.at("mbsServiceArea")) : Places{};
    for (const auto& [ref, kept] : sessions_.all()) {
        const auto& other = kept.at("session");
        const auto& other_id = other.at("mbsSessionId");
        const bool same =
            same_tmgi(kept.at("tmgi"), tmgi) ||
            (id.contains("ssm") && other_id.contains("ssm") && id.at("ssm") == other_id.at("ssm"));
        if (ref == except || !same) {
            continue;
        }
        if (!by_place || !is_location_dependent(other)) {
            return Refusal{.status = 403,
                           .cause = "MBS_SESSION_ALREADY_CREATED",
                           .why = "there is a session with this identity"};
        }
        const auto others = places_of(other.at("mbsServiceArea"));
        if (places == others) {
            return Refusal{.status = 403,
                           .cause = "MBS_SESSION_ALREADY_CREATED",
                           .why = "there is a session with this identity and area"};
        }
        if (overlap(places, others)) {
            return Refusal{.status = 403,
                           .cause = "OVERLAPPING_MBS_SERVICE_AREA",
                           .why = "a session with this identity is in a part of this area"};
        }
    }
    return std::nullopt;
}

json Sessions::frequency_ids(const json& area) const {
    std::set<std::string> tais;
    const auto places = places_of(area);
    tais.insert(places.whole.begin(), places.whole.end());
    for (const auto& [tai, cell] : places.cells) {
        tais.insert(tai);
    }
    std::set<std::string> ids;
    for (const auto& one : settings_.frequency_areas) {
        if (tais.empty() || tais.contains(key_of_tai(one.tai))) { // no area: everywhere
            ids.insert(one.id);
        }
    }
    return json(ids);
}

tl::expected<Sessions::Created, Refusal>
Sessions::create(const std::string& consumer, json wanted, Time now) {
    const bool asks_tmgi = wanted.value("tmgiAllocReq", false);
    const bool by_place = is_location_dependent(wanted);
    const bool is_broadcast = wanted.at("serviceType") == "BROADCAST";
    if (!wanted.contains("mbsSessionId") && !asks_tmgi) {
        return refused(400, "MANDATORY_IE_MISSING", "mbsSessionId or tmgiAllocReq is needed");
    }
    if (by_place && !wanted.contains("mbsServiceArea")) {
        return refused(400, "MANDATORY_IE_MISSING", "a location dependent session needs its area");
    }
    if (wanted.contains("extMbsServiceArea")) {
        return refused(403, "MBS_POLICY_CONTEXT_DENIED", "an area is tracking areas or cells");
    }
    if (wanted.contains("mbsSecurityContext")) {
        return refused(403, "MBS_POLICY_CONTEXT_DENIED", "keys of a session are not supported");
    }
    const auto ends = time_of(wanted, "terminationTime");
    if (ends.has_value() && *ends <= std::max(now, time_of(wanted, "startTime").value_or(now))) {
        return refused(400, "OPTIONAL_IE_INCORRECT", "terminationTime is before the session");
    }
    for (const char* name : {"tmgiAllocReq", "mbsSessionSubsc", "contactPcfInd"}) {
        wanted.erase(name);
    }
    Area area;
    if (wanted.contains("mbsServiceArea")) {
        auto part = served_part(wanted.at("mbsServiceArea"));
        if (!part.has_value()) {
            return tl::unexpected(part.error());
        }
        area = *std::move(part);
        wanted["mbsServiceArea"] = area.served;
    }

    const std::lock_guard lock(changing_);
    if (sessions_.all().size() >= settings_.most) {
        return refused(500, "INSUFFICIENT_RESOURCES", "there are too many sessions");
    }
    json kept{{"consumer", consumer}};
    std::optional<Time> until;
    const auto given = wanted.value("mbsSessionId", json::object());
    const bool own_tmgi = !given.contains("tmgi");
    if (own_tmgi) { // asked for, or needed inside the network for an SSM
        // A hidden one is not of the consumer: it would end when that gives back all it has.
        auto made = tmgis_.allocate(asks_tmgi ? consumer : "session of " + consumer, 1, now);
        if (!made.has_value()) {
            return tl::unexpected(made.error());
        }
        kept["tmgi"] = made->tmgis.at(0);
        kept["hidden"] = !asks_tmgi; // its maker does not know the TMGI, and cannot renew it
        until = made->until;
        if (!wanted.contains("mbsSessionId")) {
            wanted["mbsSessionId"] = {{"tmgi", kept.at("tmgi")}};
        }
    } else {
        kept["tmgi"] = given.at("tmgi");
        until = tmgis_.until(kept.at("tmgi"), now);
        if (!until.has_value()) {
            return refused(404, "UNKNOWN_TMGI", "this MB-SMF did not give out the TMGI");
        }
    }
    const auto undo = [&](const Refusal& why) -> tl::unexpected<Refusal> {
        if (own_tmgi) {
            tmgis_.deallocate(json::array({kept.at("tmgi")}), now);
        }
        return tl::unexpected(why);
    };
    if (const auto other = in_the_way(wanted, kept.at("tmgi"), ""); other.has_value()) {
        return undo(*other);
    }
    if (by_place) {
        std::set<int> taken;
        for (const auto& [ref, other] : sessions_.all()) {
            if (other.contains("areaSessionId") && same_tmgi(other.at("tmgi"), kept.at("tmgi"))) {
                taken.insert(other.at("areaSessionId").get<int>());
            }
        }
        int id = 1;
        while (taken.contains(id)) {
            ++id;
        }
        kept["areaSessionId"] = id;
    }
    if (is_broadcast && !wanted.contains("mbsFsaIdList")) {
        if (auto ids = frequency_ids(wanted.value("mbsServiceArea", json::object()));
            !ids.empty()) {
            wanted["mbsFsaIdList"] = std::move(ids);
        }
    }
    kept["session"] = std::move(wanted);
    const auto policy = policies_.create(policy_context(kept));
    if (!policy.has_value()) {
        return undo(policy.error());
    }
    kept["policy"] = {{"ref", policy->ref}, {"decision", policy->decision}};

    auto session = shown(kept);
    if (own_tmgi && asks_tmgi) {
        session["tmgi"] = kept.at("tmgi");
        session["expirationTime"] = sbi_core::format_rfc3339(*until);
    }
    if (area.smaller) {
        session["redMbsServArea"] = area.served;
    }
    const auto ref = sessions_.add(kept);
    if (!ref.has_value()) {
        policies_.remove(policy->ref);
        return undo({.status = 500,
                     .cause = "INSUFFICIENT_RESOURCES",
                     .why = "there are too many sessions"});
    }
    return Created{.ref = *ref, .session = std::move(session)};
}

tl::expected<std::optional<json>, Refusal>
Sessions::update(const std::string& ref, const json& changes, Time /*now*/) {
    const std::lock_guard lock(changing_);
    auto kept = sessions_.get(ref);
    if (!kept.has_value()) {
        return refused(404, "UNKNOWN_MBS_SESSION", "there is no such session");
    }
    const auto before = kept->at("session");
    std::set<std::string> allowed{"mbsServiceArea", "mbsServInfo", "contactPcfInd"};
    if (before.at("serviceType") == "BROADCAST") {
        allowed.insert({"mbsFsaIdList", "nrRedCapUeInfo"});
    } else {
        allowed.insert("activityStatus");
    }
    auto after = patched(before, changes, allowed);
    if (!after.has_value()) {
        return tl::unexpected(after.error());
    }
    try {
        static_cast<void>(after->get<sbi_gen::ExtMbsSession>());
    } catch (const json::exception& e) {
        return refused(400, "MANDATORY_IE_INCORRECT", e.what());
    }
    const bool ask = after->value("contactPcfInd", false);
    after->erase("contactPcfInd");

    Area area;
    const auto area_before = before.value("mbsServiceArea", json());
    if (after->value("mbsServiceArea", json()) != area_before) {
        if (after->contains("mbsServiceArea")) {
            auto part = served_part(after->at("mbsServiceArea"));
            if (!part.has_value()) {
                return tl::unexpected(part.error());
            }
            area = *std::move(part);
            (*after)["mbsServiceArea"] = area.served;
        } else if (is_location_dependent(before)) {
            return refused(403, "MODIFICATION_NOT_ALLOWED", "the session needs its area");
        }
        if (const auto other = in_the_way(*after, kept->at("tmgi"), ref); other.has_value()) {
            return tl::unexpected(*other);
        }
        if (before.at("serviceType") == "BROADCAST" &&
            after->value("mbsFsaIdList", json()) == before.value("mbsFsaIdList", json())) {
            auto ids = frequency_ids(after->value("mbsServiceArea", json::object()));
            if (ids.empty()) {
                after->erase("mbsFsaIdList");
            } else {
                (*after)["mbsFsaIdList"] = std::move(ids);
            }
        }
    }
    const bool other_service =
        after->value("mbsServInfo", json()) != before.value("mbsServInfo", json());
    if (other_service && !after->contains("mbsServInfo")) {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "mbsServInfo can only be replaced");
    }
    if (ask || other_service) {
        json change = json::object();
        if (other_service) {
            change["mbsServInfo"] = after->at("mbsServInfo");
        }
        auto decision = policies_.update(kept->at("policy").at("ref").get<std::string>(), change);
        if (!decision.has_value()) {
            return tl::unexpected(decision.error());
        }
        if (!decision->is_null()) {
            (*kept)["policy"]["decision"] = *std::move(decision);
        }
    }
    (*kept)["session"] = *std::move(after);
    sessions_.replace(ref, *kept);
    if (!area.smaller) {
        return std::nullopt;
    }
    auto session = shown(*kept);
    session["redMbsServArea"] = area.served;
    return session;
}

void Sessions::end(const std::string& ref, const json& kept, Time now) {
    policies_.remove(kept.at("policy").at("ref").get<std::string>());
    if (kept.value("hidden", false)) {
        tmgis_.deallocate(json::array({kept.at("tmgi")}), now);
    }
    sessions_.remove(ref);
}

std::optional<Refusal> Sessions::release(const std::string& ref, Time now) {
    {
        const std::lock_guard lock(changing_);
        const auto kept = sessions_.get(ref);
        if (!kept.has_value()) {
            return Refusal{
                .status = 404, .cause = "UNKNOWN_MBS_SESSION", .why = "there is no such session"};
        }
        end(ref, *kept, now);
    }
    std::set<std::pair<std::string, std::string>> over; // its subscriptions
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        if (reader.content.at("session") == ref) {
            over.emplace(reader.owner, reader.id);
        }
        return json::array();
    });
    for (const auto& [owner, id] : over) {
        static_cast<void>(news_.end(owner, id));
    }
    return std::nullopt;
}

tl::expected<Sessions::Subscribed, Refusal>
Sessions::subscribe(const std::string& consumer, const json& wanted, Time now) {
    if (!wanted.contains("mbsSessionId")) {
        return refused(400, "MANDATORY_IE_MISSING", "mbsSessionId is needed");
    }
    const auto& id = wanted.at("mbsSessionId");
    const std::lock_guard lock(changing_); // a broadcast may start now
    std::string found;
    bool started = false;
    bool other_area = false;
    for (const auto& [ref, kept] : sessions_.all()) {
        const auto& own = kept.at("session").at("mbsSessionId");
        if (!(id.contains("tmgi") && same_tmgi(id.at("tmgi"), kept.at("tmgi"))) &&
            !(id.contains("ssm") && own.contains("ssm") && id.at("ssm") == own.at("ssm"))) {
            continue;
        }
        if (kept.value("areaSessionId", json()) == wanted.value("areaSessionId", json())) {
            found = ref;
            started = kept.value("started", false);
            break;
        }
        other_area = true;
    }
    if (found.empty()) {
        return refused(404,
                       other_area ? "UNKNOWN_MBS_SERVICE_AREA" : "UNKNOWN_MBS_SESSION",
                       "there is no such session");
    }
    const auto asked = time_of(wanted, "expiryTime");
    if (asked.has_value() && *asked <= now) {
        return refused(400, "OPTIONAL_IE_INCORRECT", "expiryTime is over");
    }
    const auto until = std::chrono::floor<std::chrono::seconds>(news_.end_of(asked));
    auto subscription = wanted;
    subscription["expiryTime"] = sbi_core::format_rfc3339(until);
    auto added = news_.add({.owner = consumer,
                            .uri = wanted.at("notifyUri").get<std::string>(),
                            .content = {{"session", found}, {"subscription", subscription}},
                            .until = until});
    if (!added.has_value()) {
        return refused(added.error().status, "INSUFFICIENT_RESOURCES", added.error().why);
    }
    if (started) { // it has missed the start
        news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
            return reader.id == *added
                       ? news_for(subscription, kDelivery, now, delivery_status(true))
                       : json::array();
        });
    }
    return Subscribed{.id = *std::move(added), .subscription = std::move(subscription)};
}

tl::expected<json, Refusal> Sessions::change_subscription(const std::string& consumer,
                                                          const std::string& id,
                                                          const json& changes,
                                                          Time now) {
    auto content = news_.content(consumer, id);
    if (!content.has_value()) {
        return refused(content.error().status,
                       content.error().status == 404 ? "SUBSCRIPTION_NOT_FOUND"
                                                     : "MODIFICATION_NOT_ALLOWED",
                       content.error().why);
    }
    auto after = patched(content->at("subscription"),
                         changes,
                         {"notifyUri", "notifyCorrelationId", "expiryTime", "eventList"});
    if (!after.has_value()) {
        return after;
    }
    try {
        static_cast<void>(after->get<sbi_gen::MbsSessionSubscription>());
    } catch (const json::exception& e) {
        return refused(400, "MANDATORY_IE_INCORRECT", e.what());
    }
    const auto asked = time_of(*after, "expiryTime");
    if (asked.has_value() && *asked <= now) {
        return refused(400, "OPTIONAL_IE_INCORRECT", "expiryTime is over");
    }
    const auto until = std::chrono::floor<std::chrono::seconds>(news_.end_of(asked));
    (*after)["expiryTime"] = sbi_core::format_rfc3339(until);
    (*content)["subscription"] = *after;
    const auto done = news_.replace(id,
                                    {.owner = consumer,
                                     .uri = after->at("notifyUri").get<std::string>(),
                                     .content = *content,
                                     .until = until});
    if (!done.has_value()) {
        return refused(404, "SUBSCRIPTION_NOT_FOUND", done.error().why);
    }
    return after;
}

void Sessions::delivery(const std::string& ref, bool started, Time now) {
    {
        const std::lock_guard lock(changing_);
        auto kept = sessions_.get(ref);
        if (!kept.has_value() || kept->value("started", false) == started) {
            return;
        }
        (*kept)["started"] = started;
        sessions_.replace(ref, *kept);
    }
    spdlog::info(
        "mbsmf: session {} is {}", ref, started ? "broadcast" : "not broadcast any longer");
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        return reader.content.at("session") == ref ? news_for(reader.content.at("subscription"),
                                                              kDelivery,
                                                              now,
                                                              delivery_status(started))
                                                   : json::array();
    });
}

void Sessions::ingress(const std::string& ref, const json& tunnel, Time now) {
    const json more{{"ingressTunAddrInfo",
                     {{"ingressTunAddr",
                       json::array({{{"ipv4Addr", tunnel.at("address")},
                                     {"portNumber", tunnel.at("port")}}})}}}};
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        return reader.content.at("session") == ref
                   ? news_for(reader.content.at("subscription"), kIngress, now, more)
                   : json::array();
    });
}

void Sessions::stop(const std::string& ref, Time now) {
    {
        const std::lock_guard lock(changing_);
        auto kept = sessions_.get(ref);
        if (!kept.has_value()) {
            return;
        }
        (*kept)["stopped"] = true;
        static_cast<void>(sessions_.replace(ref, *kept));
    }
    sweep(now);
}

void Sessions::sweep(Time now) {
    std::set<std::string> without_identity;
    std::set<std::string> silent; // broadcasts that end now
    {
        const std::lock_guard lock(changing_);
        for (const auto& [ref, kept] : sessions_.all()) {
            if (kept.value("hidden", false)) {
                tmgis_.keep(kept.at("tmgi"), now);
            }
            const auto ends = time_of(kept.at("session"), "terminationTime");
            const bool expired = !tmgis_.until(kept.at("tmgi"), now).has_value();
            const bool stopped = kept.value("stopped", false);
            if (!expired && !stopped && (!ends.has_value() || *ends > now)) {
                continue;
            }
            spdlog::info("mbsmf: session {} is over: {}",
                         ref,
                         expired   ? "its group identity ended"
                         : stopped ? "nobody pays for it"
                                   : "its time has come");
            end(ref, kept, now);
            if (expired) {
                without_identity.insert(ref);
            }
            if (kept.value("started", false)) {
                silent.insert(ref);
            }
        }
    }
    if (without_identity.empty() && silent.empty()) {
        return;
    }
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        const auto ref = reader.content.at("session").get<std::string>();
        const auto& subscription = reader.content.at("subscription");
        auto out = json::array();
        if (without_identity.contains(ref)) {
            out = news_for(subscription, kExpiry, now);
        }
        if (silent.contains(ref)) {
            for (auto& one : news_for(subscription, kDelivery, now, delivery_status(false))) {
                out.push_back(std::move(one));
            }
        }
        return out;
    });
}

json status_notification(const json& news) {
    json list{{"eventReportList", json::array()}};
    for (const auto& one : news) {
        list["eventReportList"].push_back(one.at("report"));
        if (const auto correlation = one.at("correlation").get<std::string>();
            !correlation.empty()) {
            list["notifyCorrelationId"] = correlation;
        }
    }
    return {{"eventList", std::move(list)}};
}

} // namespace mbsmf
