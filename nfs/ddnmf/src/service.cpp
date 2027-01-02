#include "service.hpp"

#include "sbi_core/uri.hpp"

#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ProseSubscriptionData (TS29503_Nudm_SDM.yaml)
#include "aka_crypto/hex.hpp"

namespace ddnmf {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using Clock = Entries::Clock;

constexpr auto kAfterwards = std::chrono::minutes(4); // T5061 and T5065, 6.2.2.3 and 6.2.4.3
constexpr auto kRepeats = 60s;                        // a repeated request is known this long
constexpr std::size_t kMostKept = 100'000;            // permissions
constexpr std::size_t kMostRepeats = 2'000;           // of one lane
constexpr int kNormal = 1; // the ACE enabled indicator, table 11.4.2.31.1
constexpr int kExtended = 2;

std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch())
        .count();
}

template <std::size_t N> std::array<std::uint8_t, N> random_octets() {
    std::array<std::uint8_t, N> out{};
    if (RAND_bytes(out.data(), static_cast<int>(out.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
    return out;
}

const char* name_of(EventKind kind) {
    return kind == EventKind::Announcing   ? "announce"
           : kind == EventKind::Monitoring ? "monitor"
                                           : "match";
}

// "normal" to a phone that asked for the indicator (6.2.2.3 d, 6.2.4.3 c).
std::optional<int> extension_of(const DiscoveryRequest& request) {
    return request.extension ? std::optional(kNormal) : std::nullopt;
}

} // namespace

Permission permission_of(const json& subscription, const Plmn& home) {
    const auto data = subscription.get<sbi_gen::ProseSubscriptionData>();
    if (!data.proseServiceAuth || !data.proseServiceAuth->proseDirectDiscoveryAuth ||
        data.proseServiceAuth->proseDirectDiscoveryAuth->value != "AUTHORIZED") {
        return {};
    }
    if (!data.proseAllowedPlmn) {
        return {.announce = true, .monitor = true};
    }
    Permission out;
    for (const auto& one : *data.proseAllowedPlmn) {
        if (std::stoi(one.visitedPlmn.mcc) != home.mcc ||
            std::stoi(one.visitedPlmn.mnc) != home.mnc || !one.proseDirectAllowed) {
            continue;
        }
        for (const auto& allowed : *one.proseDirectAllowed) {
            out.announce = out.announce || allowed.value == "ANNOUNCE";
            out.monitor = out.monitor || allowed.value == "MONITOR";
        }
    }
    return out;
}

UdmSubscriptions::UdmSubscriptions(std::string udm_base,
                                   Plmn home,
                                   std::chrono::seconds keep,
                                   std::chrono::milliseconds timeout,
                                   sbi_core::http2::TlsConfig tls)
    : udm_base_(std::move(udm_base)), home_(home), keep_(keep), client_(std::move(tls)) {
    client_.set_timeouts(timeout, timeout);
}

tl::expected<Permission, std::string> UdmSubscriptions::of(const std::string& supi) {
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = kept_.find(supi); it != kept_.end() && it->second.second > now) {
            return it->second.first;
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = udm_base_ + "/nudm-sdm/v2/" + sbi_core::uri::encode_query_value(supi) + "/prose-data";
    const auto resp = client_.send(req);
    if (!resp) {
        return tl::unexpected("the UDM did not answer: " + resp.error());
    }
    Permission out;
    if (resp->status == 200) {
        try {
            out = permission_of(json::parse(resp->body), home_);
        } catch (const std::exception& e) {
            return tl::unexpected(std::string("ProseSubscriptionData: ") + e.what());
        }
    } else if (resp->status != 404) { // 404: no such data, so not authorized
        return tl::unexpected("the UDM answered " + std::to_string(resp->status));
    }
    const std::lock_guard lock(mutex_);
    if (kept_.size() >= kMostKept) {
        std::erase_if(kept_, [&](const auto& one) { return one.second.second <= now; });
    }
    if (kept_.size() < kMostKept) {
        kept_.insert_or_assign(supi, std::pair(out, now + keep_));
    }
    return out;
}

Service::Service(Rules rules,
                 Secret secret,
                 Entries& entries,
                 Subscriptions& subscriptions,
                 event_charging::Client& charging,
                 Counted counted)
    : rules_(std::move(rules)), secret_(secret),
      home_(plmn_json(rules_.now()->home, rules_.now()->mnc_digits)), entries_(entries),
      subscriptions_(subscriptions), charging_(charging), counted_(std::move(counted)) {}

Service::Reply Service::handle(const std::string& supi, const std::string& document) {
    const auto request = parse_request(document);
    if (!request) {
        return {.status = 400, .body = {}};
    }
    std::array<std::uint8_t, SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const std::uint8_t*>(document.data()), document.size(), digest.data());
    const auto name = supi + ":" + aka_crypto::to_hex(digest);
    auto& lane = lanes_.at(std::hash<std::string>()(supi) % lanes_.size());
    const std::lock_guard lock(lane.mutex);
    const auto now = std::chrono::steady_clock::now();
    if (const auto it = lane.given.find(name); it != lane.given.end()) {
        if (now - it->second.at < kRepeats) {
            return {.status = 200, .body = it->second.body};
        }
        lane.given.erase(it);
    }
    std::vector<Answer> answers;
    for (const auto& transaction : request->transactions) {
        Result result = Reject{};
        if (const auto* one = std::get_if<DiscoveryRequest>(&transaction)) {
            result = discover(supi, *one);
        } else if (const auto* report = std::get_if<MatchReport>(&transaction)) {
            result = match(supi, *report);
        } else {
            const auto& bad = std::get<Unreadable>(transaction);
            result =
                Reject{bad.transaction,
                       bad.restricted ? Cause::InvalidApplication : Cause::InvalidMessageFormat};
        }
        if (!result) {
            if (answers.empty()) {
                return {.status = 503, .body = {}};
            }
            break; // what is done is answered; the phone asks again for the rest
        }
        answers.push_back(std::move(*result));
    }
    auto body =
        write_response(request->match_report, answers, now_seconds(), rules_.now()->max_offset);
    if (lane.given.size() >= kMostRepeats) {
        std::erase_if(lane.given, [&](const auto& one) { return now - one.second.at >= kRepeats; });
    }
    if (lane.given.size() < kMostRepeats && answers.size() == request->transactions.size()) {
        lane.given.insert_or_assign(name, Given{body, now});
    }
    return {.status = 200, .body = std::move(body)};
}

std::optional<Cause> Service::not_allowed(const DiscoveryRequest& request, bool announces) const {
    const auto rules = rules_.now();
    const auto application = std::ranges::find_if(rules->applications, [&](const auto& one) {
        return one.os_id == request.os_id && one.os_app_id == request.os_app_id;
    });
    if (application == rules->applications.end() ||
        !(announces ? application->announce : application->monitor)) {
        return Cause::InvalidApplication;
    }
    if (request.extension == kExtended) {
        return Cause::NoExtension;
    }
    const auto id = parse_application_id(request.application_id);
    if (!id) {
        return Cause::UnknownApplicationId;
    }
    // "no agreement to access the country-wide ProSe application ID database" (6.2.2.5): there is
    // only this network's own.
    if (id->scope != ApplicationId::Scope::Plmn) {
        return Cause::ScopeViolation;
    }
    if (id->plmn != rules_.now()->home ||
        std::ranges::find(application->application_ids, request.application_id) ==
            application->application_ids.end()) {
        return Cause::UnknownApplicationId;
    }
    return std::nullopt;
}

Service::Result Service::charged(const Event& event,
                                 std::int64_t transaction,
                                 const std::function<Answer()>& service) {
    const auto charge = rules_.now()->charge;
    const auto rating_group = event.kind == EventKind::Announcing ? charge.announcing_rating_group
                              : event.kind == EventKind::Monitoring
                                  ? charge.monitoring_rating_group
                                  : charge.match_report_rating_group;
    const auto part = [&](Units units) { return service_part(event, home_, rating_group, units); };
    event_charging::Ticket ticket;
    if (charge.enabled) {
        const bool ecur = charge.mode == event_charging::Mode::Ecur;
        auto verdict = charging_.authorize({.mode = charge.mode,
                                            .subscriber = event.supi,
                                            .asked = part(ecur ? Units::Asked : Units::Used),
                                            .unknown = part(Units::None),
                                            .key = {}});
        if (!verdict) {
            if (verdict.error() == event_charging::Refusal::ChfFailure) {
                counted_(name_of(event.kind), "charging_failed");
                return tl::unexpected(Unavailable{});
            }
            counted_(name_of(event.kind), "not_covered");
            return Reject{transaction, Cause::UeAuthorizationFailure};
        }
        ticket = std::move(*verdict);
    }
    try {
        auto answer = service();
        const bool given = !std::holds_alternative<Reject>(answer);
        if (given || ticket.mode == event_charging::Mode::Ecur) { // PEC reports what was given
            charging_.report(ticket, part(given ? Units::Used : Units::None));
        }
        counted_(name_of(event.kind), given ? "ok" : "rejected");
        return answer;
    } catch (const std::exception& e) {
        spdlog::error("ddnmf: {}", e.what());
        if (ticket.mode == event_charging::Mode::Ecur) {
            charging_.report(ticket, part(Units::None));
        }
        counted_(name_of(event.kind), "failed");
        return tl::unexpected(Unavailable{});
    }
}

Service::Result Service::discover(const std::string& supi, const DiscoveryRequest& request) {
    const bool monitors = request.command == static_cast<int>(Command::Monitor);
    if (!monitors && request.command != static_cast<int>(Command::Announce) &&
        request.command != static_cast<int>(Command::MetadataUpdate)) {
        return Reject{request.transaction, Cause::InvalidMessageFormat};
    }
    if (request.timer == 0) { // it stops
        const auto entry = entries_.get(supi, request.entry);
        if (!entry || entry->announces == monitors) {
            counted_("stop", "rejected");
            return Reject{request.transaction, Cause::UnknownEntry};
        }
        entries_.remove(supi, request.entry);
        counted_("stop", "ok");
        if (monitors) {
            return MonitorAnswer{request.transaction, request.entry, std::nullopt};
        }
        return AnnounceAnswer{request.transaction, request.entry, std::nullopt};
    }
    const auto no = [&](Cause cause) {
        counted_(monitors ? "monitor" : "announce", "rejected");
        return Reject{request.transaction, cause};
    };
    if (const auto cause = not_allowed(request, !monitors)) {
        return no(*cause);
    }
    const auto permission = subscriptions_.of(supi);
    if (!permission) {
        spdlog::warn("ddnmf: {}", permission.error());
        counted_(monitors ? "monitor" : "announce", "failed");
        return tl::unexpected(Unavailable{});
    }
    if (!(monitors ? permission->monitor : permission->announce)) {
        return no(Cause::UeAuthorizationFailure);
    }
    // Another network's 5G DDNMF would have to agree (TS 29.555).
    if (request.announcing_plmn && *request.announcing_plmn != rules_.now()->home) {
        return no(Cause::UeAuthorizationFailure);
    }
    return monitors ? monitor(supi, request) : announce(supi, request);
}

Service::Result Service::announce(const std::string& supi, const DiscoveryRequest& request) {
    auto known = entries_.get(supi, request.entry);
    if (known && (!known->announces || known->application_id != request.application_id)) {
        known.reset(); // "shall behave as if the discovery entry ID [...] was set to 0"
    }
    const auto now = Clock::now();
    if (request.command == static_cast<int>(Command::MetadataUpdate) && known &&
        known->code_until > now) {
        // The code only gets another version; nothing is bought again.
        known->metadata = request.metadata.value_or("");
        known->code = with_metadata_index(
            known->code, static_cast<std::uint16_t>(metadata_index_of(known->code) + 1));
        try {
            entries_.put(*known);
        } catch (const std::exception& e) {
            spdlog::error("ddnmf: {}", e.what());
            counted_("metadata", "failed");
            return tl::unexpected(Unavailable{});
        }
        counted_("metadata", "ok");
        const auto left =
            std::chrono::duration_cast<std::chrono::minutes>(known->code_until - now).count();
        return AnnounceAnswer{
            request.transaction,
            known->id,
            AnnounceAnswer::Granted{
                known->code, std::max<std::int64_t>(left, 1), known->key, extension_of(request)}};
    }
    const Event event{.kind = EventKind::Announcing,
                      .supi = supi,
                      .application_id = request.application_id,
                      .os_app_id = request.os_app_id,
                      .monitored_plmn = std::nullopt,
                      .unix_seconds = now_seconds()};
    return charged(event, request.transaction, [&]() -> Answer {
        const auto minutes = std::min(request.timer.value_or(rules_.now()->code_minutes),
                                      rules_.now()->code_minutes);
        Entries::Entry entry;
        if (known) {
            entry = *known; // the same code and key for longer
        } else {
            entry.supi = supi;
            entry.announces = true;
            entry.application_id = request.application_id;
            entry.os_app_id = request.os_app_id;
            entry.code = make_code(
                rules_.now()->home, request.application_id, secret_, random_octets<6>(), 0);
            entry.key = random_octets<16>();
        }
        if (request.metadata && *request.metadata != entry.metadata) {
            entry.metadata = *request.metadata;
            entry.code = with_metadata_index(
                entry.code, static_cast<std::uint16_t>(metadata_index_of(entry.code) + 1));
        }
        entry.code_until = Clock::now() + std::chrono::minutes(minutes);
        entry.until = entry.code_until + kAfterwards;
        const auto kept = entries_.put(std::move(entry));
        if (!kept) {
            return Reject{request.transaction, Cause::UeAuthorizationFailure};
        }
        return AnnounceAnswer{
            request.transaction,
            kept->id,
            AnnounceAnswer::Granted{kept->code, minutes, kept->key, extension_of(request)}};
    });
}

Service::Result Service::monitor(const std::string& supi, const DiscoveryRequest& request) {
    if (!entries_.announced(request.application_id)) {
        counted_("monitor", "rejected");
        return Reject{request.transaction, Cause::NoValidCode};
    }
    auto known = entries_.get(supi, request.entry);
    if (known && (known->announces || known->application_id != request.application_id)) {
        known.reset();
    }
    const Event event{.kind = EventKind::Monitoring,
                      .supi = supi,
                      .application_id = request.application_id,
                      .os_app_id = request.os_app_id,
                      .monitored_plmn = std::nullopt,
                      .unix_seconds = now_seconds()};
    return charged(event, request.transaction, [&]() -> Answer {
        Entries::Entry entry;
        if (known) {
            entry = *known;
        } else {
            entry.supi = supi;
            entry.application_id = request.application_id;
            entry.os_app_id = request.os_app_id;
        }
        entry.code_until = Clock::now() + std::chrono::minutes(rules_.now()->filter_minutes);
        entry.until = entry.code_until + kAfterwards;
        const auto kept = entries_.put(std::move(entry));
        if (!kept) {
            return Reject{request.transaction, Cause::UeAuthorizationFailure};
        }
        const std::array<std::uint8_t, 6> anybody{};
        return MonitorAnswer{
            request.transaction,
            kept->id,
            MonitorAnswer::Granted{
                make_code(rules_.now()->home, request.application_id, secret_, anybody, 0),
                application_mask(),
                rules_.now()->filter_minutes,
                extension_of(request)}};
    });
}

Service::Result Service::match(const std::string& supi, const MatchReport& report) {
    const auto no = [&](Cause cause) {
        counted_("match", "rejected");
        return Reject{report.transaction, cause};
    };
    const auto permission = subscriptions_.of(supi);
    if (!permission) {
        spdlog::warn("ddnmf: {}", permission.error());
        counted_("match", "failed");
        return tl::unexpected(Unavailable{});
    }
    // What this network has given out may be announced in this network only.
    if (!permission->monitor || report.monitored_plmn != rules_.now()->home) {
        return no(Cause::UeAuthorizationFailure);
    }
    const auto message = parse_discovery_message(report.message);
    if (!message) {
        return no(Cause::InvalidMessageFormat);
    }
    const auto announcement = entries_.announcement_of(message->code);
    if (!announcement) {
        return no(Cause::UnknownCode);
    }
    // TS 33.503 6.1.3.1 steps 11 to 13. The counter wraps in 2036: its difference to now does not.
    const auto age = static_cast<std::int32_t>(utc_counter(now_seconds()) - report.counter);
    if ((report.counter & 0x0FU) != message->counter_bits || age < -rules_.now()->max_offset ||
        age > rules_.now()->oldest_report.count()) {
        return no(Cause::InvalidCounter);
    }
    const auto mic = mic_of(announcement->key, report.counter, report.message);
    if (!mic) {
        counted_("match", "failed");
        return tl::unexpected(Unavailable{});
    }
    if (CRYPTO_memcmp(mic->data(), message->mic.data(), mic->size()) != 0) {
        return no(Cause::InvalidMic);
    }
    const Event event{.kind = EventKind::MatchReport,
                      .supi = supi,
                      .application_id = announcement->application_id,
                      .os_app_id = {},
                      .monitored_plmn = report.monitored_plmn,
                      .unix_seconds = now_seconds()};
    return charged(event, report.transaction, [&]() -> Answer {
        return MatchAnswer{.transaction = report.transaction,
                           .application_id = announcement->application_id,
                           .minutes = rules_.now()->match_minutes,
                           .refresh_minutes = rules_.now()->refresh_minutes,
                           .metadata = report.metadata && !announcement->metadata.empty()
                                           ? std::optional(announcement->metadata)
                                           : std::nullopt};
    });
}

} // namespace ddnmf
