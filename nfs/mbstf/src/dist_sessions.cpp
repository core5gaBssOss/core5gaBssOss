#include "dist_sessions.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp" // TS 29.581 is in this group

// A kept session: "session" (DistSession as it was asked for), "owner", "port" (0: none), "key"
// (secret part of the push address, or empty).

namespace mbstf {

using nlohmann::json;

namespace {
tl::unexpected<Refusal> refused(int status, const std::string& cause, const std::string& why) {
    return tl::unexpected(Refusal{.status = status, .cause = cause, .why = why});
}
tl::unexpected<Refusal> unknown_session() {
    return refused(404, "RESOURCE_URI_STRUCTURE_NOT_FOUND", "there is no such session");
}
std::string address_text(Ipv4 ip) {
    return std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." + std::to_string(ip[2]) + "." +
           std::to_string(ip[3]);
}
std::optional<ue_tracking::Clock::time_point> end_in(const json& subscription) {
    if (!subscription.contains("expiryTime")) {
        return std::nullopt;
    }
    const auto at =
        sbi_core::parse_rfc3339_to_time_t(subscription.at("expiryTime").get<std::string>());
    return at.has_value() ? std::optional(ue_tracking::Clock::from_time_t(*at)) : std::nullopt;
}
// As its subscriber sees it: notifyUri, notifyCorrelationId and nfcInstanceId are writeOnly.
json shown_subscription(const json& subscription, ue_tracking::Clock::time_point until) {
    return {{"eventList", subscription.at("eventList")},
            {"expiryTime", sbi_core::format_rfc3339(until)}};
}
} // namespace

DistSessions::DistSessions(nf_config::StateMap& kept,
                           Settings settings,
                           ue_tracking::Mailbox& news,
                           Distribution::Fetch fetch)
    : settings_(std::move(settings)), news_(news), fetch_(std::move(fetch)),
      sessions_(kept, settings_.most) {
    for (const auto& [ref, one] : sessions_.all()) {
        try {
            auto work = start(ref, one.at("session"), one.at("port").get<std::uint16_t>());
            if (work->port() != one.at("port")) { // the provider sends to the old one
                spdlog::error("mbstf: session {} has another port after the restart", ref);
                tell(ref, "DATA_INGEST_FAILURE");
            }
            const std::lock_guard lock(mutex_);
            work_[ref] = std::move(work);
        } catch (const std::exception& e) {
            spdlog::error("mbstf: session {} does not go on: {}", ref, e.what());
            tell(ref, "SERVICE_MANAGEMENT_FAILURE");
        }
    }
}

DistSessions::~DistSessions() {
    std::map<std::string, std::shared_ptr<Distribution>> work;
    {
        const std::lock_guard lock(mutex_);
        work.swap(work_);
    }
}

std::shared_ptr<Distribution>
DistSessions::start(const std::string& ref, const json& session, std::uint16_t port) {
    return std::make_shared<Distribution>(
        session, settings_.work, port, fetch_, [this, ref](const std::string& event) {
            tell(ref, event);
        });
}

void DistSessions::tell(const std::string& ref, const std::string& event) {
    spdlog::info("mbstf: session {}: {}", ref, event);
    const auto at = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    news_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        auto out = json::array();
        const auto& subscription = reader.content.at("subscription");
        if (reader.content.at("session") == ref &&
            std::ranges::any_of(subscription.at("eventList"),
                                [&](const json& one) { return one == event; })) {
            out.push_back({{"report", {{"eventType", event}, {"timeStamp", at}}},
                           {"correlation", subscription.value("notifyCorrelationId", "")}});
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
    return {{"reportList", std::move(list)}};
}

// Without what is writeOnly in DistSession and the types in it.
json DistSessions::shown(const json& kept) const {
    const auto& session = kept.at("session");
    json out{{"distSessionId", session.at("distSessionId")},
             {"distSessionState", session.at("distSessionState")}};
    if (session.contains("objDistributionData")) {
        out["objDistributionData"] = session.at("objDistributionData");
    } else {
        auto data = session.at("pktDistributionData");
        json ingest = json::object();
        if (const auto port = kept.at("port").get<std::uint16_t>(); port != 0) {
            ingest[data.at("pktDistributionOperatingMode") == "PACKET_PROXY"
                       ? "mbStfListenAddr"
                       : "mbStfIngressTunAddr"] = {{"ipv4Addr", address_text(settings_.work.own)},
                                                   {"portNumber", port}};
        }
        data["mbStfIngestAddr"] = std::move(ingest);
        out["pktDistributionData"] = std::move(data);
    }
    return out;
}

tl::expected<json, Refusal> DistSessions::of(const std::string& consumer,
                                             const std::string& ref) const {
    auto kept = sessions_.get(ref);
    if (!kept.has_value()) {
        return unknown_session();
    }
    if (kept->at("owner") != consumer) {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "the session is that of another consumer");
    }
    return *std::move(kept);
}

tl::expected<DistSessions::Made, Refusal> DistSessions::create(const std::string& consumer,
                                                               const json& wanted) {
    if (const auto why = Distribution::check(wanted); why.has_value()) {
        return refused(400, "OPTIONAL_IE_INCORRECT", *why);
    }
    auto session = wanted;
    const auto asked = session.value("distSessionSubscription", json());
    session.erase("distSessionSubscription");
    std::string key;
    if (session.contains("objDistributionData") &&
        session.at("objDistributionData").at("objAcquisitionMethod") == "PUSH") {
        // TS 29.581 table 6.1.6.2.5-1 note 3: the MBSTF says where to.
        key = sbi_core::generate_uuid_v4();
        session["objDistributionData"]["objIngestBaseUrl"] = settings_.push_base + key + "/";
    }
    const std::lock_guard changing(changing_);
    const auto ref =
        sessions_.add({{"session", session}, {"owner", consumer}, {"port", 0}, {"key", key}});
    if (!ref.has_value()) {
        return refused(500, "INSUFFICIENT_RESOURCES", "there are too many sessions");
    }
    json kept = *sessions_.get(*ref);
    std::optional<json> subscription;
    if (asked.is_object()) { // before the work starts, so it hears all of it
        auto made = subscribe(consumer, *ref, asked);
        if (!made.has_value()) {
            sessions_.remove(*ref);
            return tl::unexpected(made.error());
        }
        subscription = std::move(made->session);
        (*subscription)["distSessionSubscUri"] = made->ref; // completed by the caller
    }
    try {
        auto work = start(*ref, session, 0);
        kept["port"] = work->port();
        static_cast<void>(sessions_.replace(*ref, kept));
        const std::lock_guard lock(mutex_);
        work_[*ref] = std::move(work);
    } catch (const std::runtime_error& e) {
        sessions_.remove(*ref);
        return refused(500, "INSUFFICIENT_RESOURCES", e.what());
    }
    if (session.at("distSessionState") == "ACTIVE") {
        tell(*ref, "SESSION_ACTIVATED");
    }
    auto out = shown(kept);
    if (subscription.has_value()) {
        out["distSessionSubscription"] = *std::move(subscription);
    }
    return Made{.ref = *ref, .session = std::move(out)};
}

tl::expected<json, Refusal> DistSessions::get(const std::string& consumer,
                                              const std::string& ref) const {
    const auto kept = of(consumer, ref);
    if (!kept.has_value()) {
        return tl::unexpected(kept.error());
    }
    return shown(*kept);
}

tl::expected<json, Refusal>
DistSessions::update(const std::string& consumer, const std::string& ref, const json& changes) {
    const std::lock_guard changing(changing_);
    auto kept = of(consumer, ref);
    if (!kept.has_value()) {
        return tl::unexpected(kept.error());
    }
    const auto before = kept->at("session");
    json after;
    try {
        after = json(before.patch(changes).get<sbi_gen::DistSession>());
    } catch (const json::exception& e) {
        return refused(400, "INVALID_MSG_FORMAT", e.what());
    }
    if (const auto why = Distribution::check(after); why.has_value()) {
        return refused(400, "OPTIONAL_IE_INCORRECT", *why);
    }
    // How its data comes in was agreed with the provider.
    const auto fixed = [&](const char* group, const char* name) {
        const auto read = [&](const json& in) {
            return in.contains(group) ? in.at(group).value(name, json()) : json();
        };
        return read(before) == read(after);
    };
    if (after.at("distSessionId") != before.at("distSessionId") ||
        after.contains("distSessionSubscription") ||
        !fixed("pktDistributionData", "pktDistributionOperatingMode") ||
        !fixed("pktDistributionData", "pktIngestMethod") ||
        !fixed("pktDistributionData", "mbStfIngestAddr") ||
        !fixed("objDistributionData", "objAcquisitionMethod") ||
        (!kept->at("key").get<std::string>().empty() &&
         !fixed("objDistributionData", "objIngestBaseUrl"))) {
        return refused(403, "MODIFICATION_NOT_ALLOWED", "that part of a session cannot be changed");
    }
    (*kept)["session"] = after;
    static_cast<void>(sessions_.replace(ref, *kept));
    std::shared_ptr<Distribution> work;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = work_.find(ref); it != work_.end()) {
            work = it->second;
        }
    }
    if (work == nullptr) { // it did not go on after a restart
        try {
            work = start(ref, after, kept->at("port").get<std::uint16_t>());
        } catch (const std::runtime_error& e) {
            return refused(500, "INSUFFICIENT_RESOURCES", e.what());
        }
        const std::lock_guard lock(mutex_);
        work_[ref] = work;
    } else {
        work->change(after);
    }
    const bool was = before.at("distSessionState") == "ACTIVE";
    const bool is = after.at("distSessionState") == "ACTIVE";
    if (was != is) {
        tell(ref, is ? "SESSION_ACTIVATED" : "SESSION_DEACTIVATED");
    }
    return shown(*kept);
}

std::optional<Refusal> DistSessions::destroy(const std::string& consumer, const std::string& ref) {
    std::shared_ptr<Distribution> work;
    {
        const std::lock_guard changing(changing_);
        const auto kept = of(consumer, ref);
        if (!kept.has_value()) {
            return kept.error();
        }
        sessions_.remove(ref);
        const std::lock_guard lock(mutex_);
        if (const auto it = work_.find(ref); it != work_.end()) {
            work = std::move(it->second);
            work_.erase(it);
        }
    }
    if (work != nullptr) {
        const std::lock_guard lock(mutex_);
        ended_.octets += work->octets_sent();
        ended_.dropped += work->packets_dropped();
    }
    work.reset();                                       // waits for its thread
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

tl::expected<DistSessions::Made, Refusal>
DistSessions::subscribe(const std::string& consumer, const std::string& ref, const json& wanted) {
    if (const auto kept = of(consumer, ref); !kept.has_value()) {
        return tl::unexpected(kept.error());
    }
    const auto until = news_.end_of(end_in(wanted));
    const auto id = news_.add({.owner = consumer,
                               .uri = wanted.at("notifyUri").get<std::string>(),
                               .content = {{"session", ref}, {"subscription", wanted}},
                               .until = until,
                               .most = 0});
    if (!id.has_value()) {
        return refused(500, "INSUFFICIENT_RESOURCES", id.error().why);
    }
    return Made{.ref = *id, .session = shown_subscription(wanted, until)};
}

tl::expected<json, Refusal> DistSessions::change_subscription(const std::string& consumer,
                                                              const std::string& ref,
                                                              const std::string& id,
                                                              const json& changes) {
    const auto content = news_.content(consumer, id);
    if (!content.has_value() || content->at("session") != ref) {
        return refused(404, "SUBSCRIPTION_NOT_FOUND", "there is no such subscription");
    }
    json after;
    try {
        after = json(
            content->at("subscription").patch(changes).get<sbi_gen::DistSessionSubscription>());
    } catch (const json::exception& e) {
        return refused(400, "INVALID_MSG_FORMAT", e.what());
    }
    const auto until = news_.end_of(end_in(after));
    const auto done = news_.replace(id,
                                    {.owner = consumer,
                                     .uri = after.at("notifyUri").get<std::string>(),
                                     .content = {{"session", ref}, {"subscription", after}},
                                     .until = until,
                                     .most = 0});
    if (!done.has_value()) {
        return refused(404, "SUBSCRIPTION_NOT_FOUND", "there is no such subscription");
    }
    return shown_subscription(after, until);
}

std::optional<Refusal> DistSessions::unsubscribe(const std::string& consumer,
                                                 const std::string& ref,
                                                 const std::string& id) {
    const auto content = news_.content(consumer, id);
    if (!content.has_value() || content->at("session") != ref ||
        !news_.end(consumer, id).has_value()) {
        return Refusal{.status = 404,
                       .cause = "SUBSCRIPTION_NOT_FOUND",
                       .why = "there is no such subscription"};
    }
    return std::nullopt;
}

bool DistSessions::push(const std::string& key, const std::string& name, Fetched object) {
    if (key.empty()) {
        return false;
    }
    for (const auto& [ref, kept] : sessions_.all()) {
        if (kept.at("key") != key) {
            continue;
        }
        std::shared_ptr<Distribution> work;
        {
            const std::lock_guard lock(mutex_);
            if (const auto it = work_.find(ref); it != work_.end()) {
                work = it->second;
            }
        }
        return work != nullptr && work->push(name, std::move(object));
    }
    return false;
}

DistSessions::Counts DistSessions::counts() const {
    const std::lock_guard lock(mutex_);
    auto out = ended_;
    out.sessions = work_.size();
    for (const auto& [ref, work] : work_) {
        out.octets += work->octets_sent();
        out.dropped += work->packets_dropped();
    }
    return out;
}

} // namespace mbstf
