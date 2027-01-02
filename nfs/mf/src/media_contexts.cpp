#include "media_contexts.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <utility>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // TS 29.176 is in this group

namespace mf {
namespace {

using data_channel::Address;
using data_channel::Delivery;
using data_channel::Engine;
using data_channel::Message;
using data_channel::State;
using nlohmann::json;

constexpr std::uint16_t kSctpPort = 5000; // a=sctp-port, each end has a UDP port of its own
constexpr std::size_t kRoom = 262144;     // octets that may wait for a phone

Refusal incorrect(const std::string& why) {
    return {.status = 400, .cause = "MANDATORY_IE_INCORRECT", .why = why};
}
json null_or(const json& from, const char* name) {
    const auto it = from.find(name);
    return it == from.end() ? json() : *it;
}
// Of Endpoint or MdcEndpoint; nothing: no IPv4 address.
std::optional<Address> address_of(const json& endpoint) {
    if (!endpoint.is_object() || !endpoint.at("ip").contains("ipv4Addr") ||
        endpoint.at("portNumber").get<std::int64_t>() < 1 ||
        endpoint.at("portNumber").get<std::int64_t>() > 65535) {
        return std::nullopt;
    }
    return Address{.ip = endpoint.at("ip").at("ipv4Addr").get<std::string>(),
                   .port = endpoint.at("portNumber").get<std::uint16_t>()};
}
std::vector<std::string> fingerprints_of(const json& endpoint) {
    auto out = endpoint.value("fingerprints", std::vector<std::string>{});
    if (out.empty() && endpoint.contains("fingerprint")) { // the one before, deprecated
        out.push_back(endpoint.at("fingerprint").get<std::string>());
    }
    return out;
}
// RFC 8842 5: who may choose starts DTLS.
std::string setup_for(const json& theirs) {
    const auto setup = theirs.is_object() ? theirs.value("securitySetup", "") : "";
    return !theirs.is_object() ? "ACTPASS" : setup == "ACTIVE" ? "PASSIVE" : "ACTIVE";
}
} // namespace

MediaContexts::MediaContexts(Settings settings,
                             const data_channel::Certificate& certificate,
                             Engine& engine,
                             HttpLines& lines)
    : settings_(std::move(settings)), fingerprint_(certificate.fingerprint()), engine_(engine),
      lines_(lines), next_port_(settings_.first_port) {}

// --- what may be asked ---

std::optional<Refusal> MediaContexts::check(const json& media) const {
    const auto id = media.at("mediaId").get<std::string>();
    const auto wrong = [&id](const std::string& why) { return incorrect(id + ": " + why); };
    if (media.at("mediaResourceType") != "DC") {
        return wrong("this MF has only data channels");
    }
    for (const char* not_here : {"arMedia", "avatarMedia", "localNonDcMedia", "remoteNonDcMedia"}) {
        if (media.contains(not_here)) {
            return wrong(std::string(not_here) + " is not offered");
        }
    }
    if (!media.contains("dcMedia")) {
        return wrong("dcMedia is missing");
    }
    const auto& dc = media.at("dcMedia");
    if (dc.contains("interworkingInfo")) {
        return wrong("interworkingInfo is not offered");
    }
    const auto mode = dc.at("mediaProxyConfig").get<std::string>();
    const bool http = mode == "HTTP_PROXY";
    const bool udp = mode == "UDP_PROXY";
    if (!http && !udp && mode != "DC_APPLICATION_PROXY") {
        return wrong("mediaProxyConfig is not known");
    }
    if (dc.at("streams").empty()) {
        return wrong("it has no streams");
    }
    for (const auto& [name, stream] : dc.at("streams").items()) {
        const auto number = stream.at("streamId").get<std::int64_t>();
        if (std::to_string(number) != name || number < 0 || number > 65534) { // RFC 8832 6
            return wrong("the key of a stream is its number, 0 to 65534");
        }
    }
    const bool mdc1 = dc.contains("mdc1Info");
    const bool mdc2 = dc.contains("mdc2Info");
    if (mdc1 && mdc2) {
        return wrong("a channel goes over MDC1 or MDC2");
    }
    if (const auto at = null_or(media, "remoteMbEndpoint"); !at.is_null()) {
        if (!address_of(at).has_value() || at.at("transport") != "UDP") {
            return wrong("remoteMbEndpoint needs an IPv4 address, a port and UDP");
        }
        const auto peer = null_or(dc, "remoteDcEndpoint");
        if (!udp && (!peer.is_object() || fingerprints_of(peer).empty())) {
            return wrong("remoteDcEndpoint needs a fingerprint");
        }
    }
    if (http && !mdc1 && !mdc2) {
        return wrong("HTTP needs mdc1Info or mdc2Info");
    }
    if (mdc1) {
        const auto at = null_or(dc.at("mdc1Info"), "remoteMdc1Endpoint");
        if (!http || !address_of(at).has_value() || fingerprints_of(at).empty()) {
            return wrong("MDC1 is HTTP over TLS and needs remoteMdc1Endpoint with a fingerprint");
        }
    }
    if (mdc2) {
        const auto& info = dc.at("mdc2Info");
        const auto at = null_or(info, "remoteMdc2Endpoint");
        const auto protocol = info.value("mdc2Protocol",
                                         http  ? "TCP"
                                         : udp ? "UDP"
                                               : "UDP/DTLS/SCTP");
        const bool good = http  ? protocol == "TCP" || protocol == "TCP/TLS"
                          : udp ? protocol == "UDP"
                                : protocol == "UDP/DTLS/SCTP";
        if (!good) {
            return wrong("mdc2Protocol " + protocol + " is not offered for " + mode);
        }
        if (!at.is_null()) {
            if (!address_of(at).has_value()) {
                return wrong("remoteMdc2Endpoint needs an IPv4 address and a port");
            }
            if (protocol != "TCP" && protocol != "UDP" && fingerprints_of(at).empty()) {
                return wrong("remoteMdc2Endpoint needs a fingerprint");
            }
        }
    }
    for (const auto& [name, one] : dc.value("replaceHttpUrl", json::object()).items()) {
        try {
            RequestRewriter(one.value("replaceHttpUrl", ""));
        } catch (const std::invalid_argument& e) {
            return wrong("replaceHttpUrl of stream " + name + ": " + e.what());
        }
    }
    return std::nullopt;
}

// Table 6.1.6.2.4-1 note 1, 6.1.6.2.5-1 note 1: what is connected stays as it is.
std::optional<Refusal> MediaContexts::change(Media& media, const json& wanted) const {
    const auto differs = [&](const json& before, const json& after, const char* name) {
        return null_or(before, name) != null_or(after, name);
    };
    const auto& old_dc = media.info.at("dcMedia");
    const auto& new_dc = wanted.at("dcMedia");
    const bool moved =
        (media.mb_connected && (differs(media.info, wanted, "remoteMbEndpoint") ||
                                differs(old_dc, new_dc, "remoteDcEndpoint"))) ||
        (media.mdc_connected &&
         differs(null_or(old_dc, "mdc2Info"), null_or(new_dc, "mdc2Info"), "remoteMdc2Endpoint"));
    if (moved || differs(old_dc, new_dc, "mediaProxyConfig") ||
        old_dc.contains("mdc1Info") != new_dc.contains("mdc1Info") ||
        old_dc.contains("mdc2Info") != new_dc.contains("mdc2Info")) {
        return Refusal{.status = 403,
                       .cause = "MEDIA_CONNECTION_CHANGED",
                       .why = media.info.at("mediaId").get<std::string>() +
                              ": its connection cannot be changed any more"};
    }
    return std::nullopt;
}

// --- its ends ---

std::optional<MediaContexts::End>
MediaContexts::open(bool mb, bool relay, Media& media, std::uint16_t& port) {
    const auto& ip = mb ? settings_.mb_address : settings_.mdc_address;
    for (int tries = settings_.last_port - settings_.first_port + 1; tries > 0; --tries) {
        port = next_port_;
        next_port_ = next_port_ == settings_.last_port ? settings_.first_port
                                                       : static_cast<std::uint16_t>(next_port_ + 1);
        if (ports_.contains(port)) {
            continue;
        }
        std::optional<End> end;
        if (relay) {
            end = engine_.open_relay({ip, port});
        } else {
            // The callbacks need the number of this end, which comes with the answer.
            const auto own = std::make_shared<std::atomic<End>>(0);
            end = engine_.open({ip, port},
                               kSctpPort,
                               {.message = [this, own](Message m) { heard(*own, std::move(m)); },
                                .state =
                                    [this, own](State state) {
                                        const std::lock_guard lock(ways_mutex_);
                                        states_[*own] = state;
                                    }});
            *own = end.value_or(0);
        }
        if (end.has_value()) {
            ports_.insert(port);
            media.ports.push_back(port);
            return end;
        }
    }
    return std::nullopt;
}

std::optional<Refusal> MediaContexts::start(Media& media) {
    const Refusal full{.status = 500,
                       .cause = "INSUFFICIENT_RESOURCES",
                       .why = "the MF has no free port for another data channel"};
    auto& dc = media.info["dcMedia"];
    media.mode = dc.at("mediaProxyConfig").get<std::string>();
    const bool relay = media.mode == "UDP_PROXY";
    std::uint16_t port = 0;
    const auto mb = open(true, relay, media, port);
    if (!mb.has_value()) {
        return full;
    }
    media.mb = *mb;
    media.info["localMbEndpoint"] = {
        {"ip", {{"ipv4Addr", settings_.mb_address}}}, {"transport", "UDP"}, {"portNumber", port}};
    const auto security = [&](json& endpoint, const json& theirs) {
        endpoint["fingerprints"] = json::array({fingerprint_});
        endpoint["tlsId"] = sbi_core::generate_uuid_v4(); // RFC 8842 4: new for each connection
        endpoint["securitySetup"] = setup_for(theirs);
    };
    if (!relay) {
        json own{{"sctpPort", kSctpPort}};
        security(own, null_or(dc, "remoteDcEndpoint"));
        dc["localDcEndpoint"] = std::move(own);
    }
    if (dc.contains("mdc1Info")) {
        // This end opens the connection, from any port: 9, as RFC 4145 4.1 writes it.
        json own{{"ip", {{"ipv4Addr", settings_.mdc_address}}}, {"portNumber", 9}};
        security(own, dc.at("mdc1Info").at("remoteMdc1Endpoint"));
        own["securitySetup"] = "ACTIVE";
        dc["mdc1Info"]["localMdc1Endpoint"] = std::move(own);
    } else if (dc.contains("mdc2Info")) {
        auto& info = dc["mdc2Info"];
        json own{{"ip", {{"ipv4Addr", settings_.mdc_address}}}, {"portNumber", 9}};
        if (media.mode != "HTTP_PROXY") {
            const auto mdc = open(false, relay, media, port);
            if (!mdc.has_value()) {
                return full;
            }
            media.mdc = *mdc;
            own["portNumber"] = port;
        }
        if (media.mode == "DC_APPLICATION_PROXY") {
            own["sctpPort"] = kSctpPort;
            security(own, null_or(info, "remoteMdc2Endpoint"));
        } else if (info.value("mdc2Protocol", "") == "TCP/TLS") {
            security(own, null_or(info, "remoteMdc2Endpoint"));
            own["securitySetup"] = "ACTIVE";
        }
        info["localMdc2Endpoint"] = std::move(own);
    }
    return std::nullopt;
}

void MediaContexts::connect(Media& media) {
    const auto& dc = media.info.at("dcMedia");
    const bool relay = media.mode == "UDP_PROXY";
    const auto meet = [&](End end, const Address& at, const json& theirs, const json& own) {
        if (relay) {
            engine_.connect_relay(end, at);
            return;
        }
        const auto setup = theirs.value("securitySetup", "");
        engine_.connect(end,
                        {.at = at,
                         .sctp_port = theirs.value("sctpPort", kSctpPort),
                         .fingerprints = fingerprints_of(theirs)},
                        // An offer of this end (ACTPASS) was answered: the other one chose.
                        own.at("securitySetup") == "ACTPASS" ? setup != "ACTIVE"
                                                             : own.at("securitySetup") == "ACTIVE");
    };
    if (const auto at = null_or(media.info, "remoteMbEndpoint");
        !media.mb_connected && !at.is_null()) {
        meet(media.mb,
             *address_of(at),
             null_or(dc, "remoteDcEndpoint"),
             null_or(dc, "localDcEndpoint"));
        media.mb_connected = true;
    }
    const auto mdc2 = null_or(dc, "mdc2Info");
    const auto at = mdc2.is_object() ? null_or(mdc2, "remoteMdc2Endpoint") : json();
    if (media.mdc != 0 && !media.mdc_connected && !at.is_null()) {
        meet(media.mdc, *address_of(at), at, null_or(mdc2, "localMdc2Endpoint"));
        media.mdc_connected = true;
    }
    for (const auto& [name, one] : dc.at("streams").items()) {
        Delivery delivery{
            .ordered = one.value("order", true), .most_retries = {}, .longest_ms = {}};
        if (one.contains("maxRetry")) {
            delivery.most_retries = one.at("maxRetry").get<std::uint32_t>();
        } else if (one.contains("maxTime")) {
            delivery.longest_ms = one.at("maxTime").get<std::uint32_t>();
        }
        const auto stream = one.at("streamId").get<std::uint16_t>();
        if (!relay) {
            engine_.set_delivery(media.mb, stream, delivery);
            if (media.mdc != 0) {
                engine_.set_delivery(media.mdc, stream, delivery);
            }
        }
    }
    if (media.mode != "HTTP_PROXY") {
        return;
    }
    const bool mdc1 = dc.contains("mdc1Info");
    const auto server = mdc1 ? dc.at("mdc1Info").at("remoteMdc1Endpoint") : at;
    const auto place = address_of(server);
    std::map<std::uint16_t, HttpLines::Id> now;
    for (const auto& [name, one] : dc.at("streams").items()) {
        if (!place.has_value()) {
            break; // the application is not known yet
        }
        const auto stream = one.at("streamId").get<std::uint16_t>();
        const HttpLines::Target target{.at = *place,
                                       .fingerprints =
                                           mdc1 || mdc2.value("mdc2Protocol", "") == "TCP/TLS"
                                               ? fingerprints_of(server)
                                               : std::vector<std::string>{},
                                       .root = dc.value("replaceHttpUrl", json::object())
                                                   .value(name, json::object())
                                                   .value("replaceHttpUrl", "")};
        if (const auto old = media.lines.find(stream); old != media.lines.end()) {
            lines_.change(old->second, target);
            now[stream] = old->second;
            media.lines.erase(old);
            continue;
        }
        now[stream] = lines_.open(
            target,
            {.answer =
                 [this, end = media.mb, stream](std::string text) {
                     engine_.send(end, {.stream = stream, .data = std::move(text)});
                 },
             .has_room = [this, end = media.mb] { return engine_.waiting(end) < kRoom; }});
    }
    for (const auto& [stream, line] : std::exchange(media.lines, std::move(now))) {
        lines_.close(line);
    }
}

void MediaContexts::stop(Media& media) {
    for (const auto& [stream, line] : media.lines) {
        lines_.close(line);
    }
    media.lines.clear();
    for (const auto end : {std::exchange(media.mb, 0), std::exchange(media.mdc, 0)}) {
        if (end != 0) {
            engine_.close(end);
            const std::lock_guard lock(ways_mutex_);
            ways_.erase(end);
            states_.erase(end);
        }
    }
    for (const auto port : media.ports) {
        ports_.erase(port);
    }
    media.ports.clear();
}

// Who talks to whom.
void MediaContexts::join(const Context& context) {
    std::map<End, Way> now;
    for (const auto& [id, media] : context.medias) {
        auto& way = now[media.mb];
        way.lines = media.lines;
        if (media.mdc != 0) {
            if (media.mode == "UDP_PROXY") {
                engine_.join_relays(media.mb, media.mdc);
            }
            for (const auto stream : media.streams) {
                way.ends[stream].push_back(media.mdc);
                now[media.mdc].ends[stream].push_back(media.mb);
            }
            continue;
        }
        if (media.mode == "HTTP_PROXY") {
            continue;
        }
        for (const auto& [other_id, other] : context.medias) {
            if (other.termination == media.termination || other.mode != media.mode ||
                other.mdc != 0 || media.info.at("dcMedia").contains("mdc2Info") ||
                other.info.at("dcMedia").contains("mdc2Info")) {
                continue;
            }
            for (const auto stream : media.streams) {
                if (std::ranges::contains(other.streams, stream)) {
                    way.ends[stream].push_back(other.mb);
                    if (media.mode == "UDP_PROXY") {
                        engine_.join_relays(media.mb, other.mb);
                    }
                }
            }
        }
    }
    const std::lock_guard lock(ways_mutex_);
    for (auto& [end, way] : now) {
        ways_[end] = std::move(way);
    }
}

void MediaContexts::heard(End from, Message message) {
    std::vector<End> ends;
    HttpLines::Id line = 0;
    {
        const std::lock_guard lock(ways_mutex_);
        const auto way = ways_.find(from);
        if (way == ways_.end()) {
            return;
        }
        if (const auto it = way->second.ends.find(message.stream); it != way->second.ends.end()) {
            ends = it->second;
        }
        if (const auto it = way->second.lines.find(message.stream); it != way->second.lines.end()) {
            line = it->second;
        }
    }
    if (line != 0) {
        lines_.send(line, std::move(message.data));
        return;
    }
    for (const auto end : ends) { // nobody: the stream was not agreed
        engine_.send(end, message);
    }
}

// --- contexts ---

// Makes the context what `wanted` says, or changes nothing.
std::optional<Refusal> MediaContexts::set(Context& context, const json& wanted) {
    (void)wanted.get<sbi_gen::MediaContext>(); // json::exception: a wrong type
    std::set<std::string> there;
    std::vector<std::string> order;
    std::vector<std::pair<std::string, json>> medias; // with their termination
    for (const auto& termination : wanted.at("terminations")) {
        auto name = termination.at("terminationId").get<std::string>();
        if (name.empty()) {
            name = sbi_core::generate_uuid_v4();
        } else if (!std::ranges::contains(context.order, name)) {
            return incorrect("there is no termination " + name + "; a new one has an empty ID");
        }
        if (std::ranges::contains(order, name) || termination.at("medias").empty()) {
            return incorrect("a termination is there once, and has media");
        }
        order.push_back(name);
        for (const auto& media : termination.at("medias")) {
            const auto id = media.at("mediaId").get<std::string>();
            if (!there.insert(id).second) {
                return Refusal{.status = 409,
                               .cause = "MEDIA_ID_CONFLICT",
                               .why = "there are two media " + id};
            }
            if (auto no = check(media)) {
                return no;
            }
            if (const auto old = context.medias.find(id); old != context.medias.end()) {
                if (old->second.termination != name) {
                    return Refusal{.status = 409,
                                   .cause = "MEDIA_ID_CONFLICT",
                                   .why = "media " + id + " is in another termination"};
                }
                if (auto no = change(old->second, media)) {
                    return no;
                }
            }
            medias.emplace_back(name, media);
        }
    }
    std::map<std::string, Media> fresh;
    for (const auto& [termination, info] : medias) {
        const auto id = info.at("mediaId").get<std::string>();
        if (context.medias.contains(id)) {
            continue;
        }
        auto& media = fresh[id];
        media.info = info;
        media.termination = termination;
        if (auto no = start(media)) {
            for (auto& [unused, one] : fresh) {
                stop(one);
            }
            return no;
        }
    }
    // From here on nothing fails.
    for (auto it = context.medias.begin(); it != context.medias.end();) {
        if (there.contains(it->first)) {
            ++it;
        } else {
            stop(it->second);
            it = context.medias.erase(it);
        }
    }
    context.medias.merge(fresh);
    context.order = std::move(order);
    for (const auto& [termination, info] : medias) {
        auto& media = context.medias.at(info.at("mediaId").get<std::string>());
        auto after = info; // and what the MF gave stays, whatever the request says
        if (media.info.contains("localMbEndpoint")) {
            after["localMbEndpoint"] = media.info.at("localMbEndpoint");
        }
        const auto& dc = media.info.at("dcMedia");
        if (dc.contains("localDcEndpoint")) {
            after["dcMedia"]["localDcEndpoint"] = dc.at("localDcEndpoint");
        }
        for (const auto& [name, own] : {std::pair{"mdc1Info", "localMdc1Endpoint"},
                                        std::pair{"mdc2Info", "localMdc2Endpoint"}}) {
            if (dc.contains(name) && dc.at(name).contains(own)) {
                after["dcMedia"][name][own] = dc.at(name).at(own);
            }
        }
        media.info = std::move(after);
        media.streams.clear();
        for (const auto& [name, stream] : media.info.at("dcMedia").at("streams").items()) {
            media.streams.push_back(stream.at("streamId").get<std::uint16_t>());
        }
    }
    join(context); // before the first message can come
    for (auto& [id, media] : context.medias) {
        connect(media);
    }
    join(context); // with the HTTP lines
    return std::nullopt;
}

json MediaContexts::shown(const std::string& id, const Context& context) {
    json out{{"contextId", id}, {"terminations", json::array()}};
    for (const auto& name : context.order) {
        auto medias = json::array();
        for (const auto& [unused, media] : context.medias) {
            if (media.termination == name) {
                medias.push_back(media.info);
            }
        }
        out["terminations"].push_back({{"terminationId", name}, {"medias", std::move(medias)}});
    }
    return out;
}

tl::expected<json, Refusal> MediaContexts::create(const std::string& owner, const json& wanted) {
    const std::lock_guard lock(mutex_);
    if (contexts_.size() >= settings_.most) {
        return tl::unexpected(Refusal{.status = 500,
                                      .cause = "INSUFFICIENT_RESOURCES",
                                      .why = "the MF has too many contexts"});
    }
    Context context;
    context.owner = owner;
    try {
        if (auto no = set(context, wanted)) {
            return tl::unexpected(std::move(*no));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(incorrect(std::string("it is no MediaContext: ") + e.what()));
    }
    const auto id = sbi_core::generate_uuid_v4();
    auto out = shown(id, context);
    contexts_.emplace(id, std::move(context));
    return out;
}

tl::expected<std::optional<json>, Refusal>
MediaContexts::update(const std::string& owner, const std::string& id, const json& changes) {
    const std::lock_guard lock(mutex_);
    const auto it = contexts_.find(id);
    if (it == contexts_.end() || it->second.owner != owner) {
        return tl::unexpected(Refusal{
            .status = 404, .cause = "CONTEXT_NOT_FOUND", .why = "there is no such context"});
    }
    json wanted;
    try {
        wanted = shown(id, it->second).patch(changes);
        if (wanted.at("contextId") != id) {
            return tl::unexpected(incorrect("contextId cannot be changed"));
        }
        if (wanted.at("terminations").empty()) {
            return tl::unexpected(incorrect("the last termination goes with the context"));
        }
        if (auto no = set(it->second, wanted)) {
            return tl::unexpected(std::move(*no));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(incorrect(std::string("the changes do not fit: ") + e.what()));
    }
    it->second.since = Clock::now();
    const bool only_less =
        std::ranges::all_of(changes, [](const json& one) { return one.at("op") == "remove"; });
    return only_less ? std::nullopt : std::optional(shown(id, it->second));
}

std::optional<Refusal> MediaContexts::remove(const std::string& owner, const std::string& id) {
    const std::lock_guard lock(mutex_);
    const auto it = contexts_.find(id);
    if (it == contexts_.end() || it->second.owner != owner) {
        return Refusal{
            .status = 404, .cause = "CONTEXT_NOT_FOUND", .why = "there is no such context"};
    }
    for (auto& [name, media] : it->second.medias) {
        stop(media);
    }
    contexts_.erase(it);
    return std::nullopt;
}

void MediaContexts::sweep(Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    for (auto it = contexts_.begin(); it != contexts_.end();) {
        auto& context = it->second;
        const bool used = std::ranges::any_of(context.medias, [this](const auto& one) {
            if (one.second.mode == "UDP_PROXY") { // no state of its own: packets show it
                return false;
            }
            const std::lock_guard ways(ways_mutex_);
            const auto state = states_.find(one.second.mb);
            return state != states_.end() && state->second == State::Up;
        });
        std::uint64_t octets = 0;
        for (const auto& [id, media] : context.medias) {
            octets += media.mode == "UDP_PROXY" ? engine_.octets(media.mb) : 0;
        }
        if (used || octets != std::exchange(context.octets, octets)) {
            context.since = now;
        }
        if (now - context.since < settings_.unused) {
            ++it;
            continue;
        }
        spdlog::warn("mf: context {} is not used and goes", it->first);
        for (auto& [id, media] : context.medias) {
            stop(media);
        }
        it = contexts_.erase(it);
    }
}

MediaContexts::Counts MediaContexts::counts() const {
    Counts out;
    {
        const std::lock_guard lock(mutex_);
        out.contexts = contexts_.size();
    }
    const std::lock_guard lock(ways_mutex_);
    out.up = static_cast<std::size_t>(
        std::ranges::count_if(states_, [](const auto& one) { return one.second == State::Up; }));
    return out;
}

} // namespace mf
