#include "connections.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace sealdd {

using nlohmann::json;

namespace {

std::int64_t seconds(Clock::time_point at) {
    return std::chrono::duration_cast<std::chrono::seconds>(at.time_since_epoch()).count();
}

json kept_limits(const Relay::Limits& limits) {
    return json::array({limits.up, limits.down});
}
Relay::Limits read_limits(const json& kept) {
    return {.up = kept.at(0).get<std::uint64_t>(), .down = kept.at(1).get<std::uint64_t>()};
}

Refusal forbidden(std::string why) {
    return {.status = 403, .why = std::move(why), .where = ""};
}

} // namespace

json conn_info(const std::string& host, std::uint16_t port) {
    json out{{host.find(':') == std::string::npos ? "ipv4Addr" : "ipv6Addr", host}};
    if (port != 0) {
        out["port"] = port;
    }
    return out;
}

std::optional<Endpoint> read_conn_info(const json& info) {
    if (info.contains("ipv4Addr") + info.contains("ipv6Addr") + info.contains("uri") != 1) {
        return std::nullopt;
    }
    if (info.contains("uri")) {
        const auto uri = info.at("uri").get<std::string>();
        for (const std::string scheme : {"udp://", "tcp://"}) {
            if (uri.starts_with(scheme)) {
                return parse_endpoint(uri.substr(scheme.size()));
            }
        }
        return std::nullopt;
    }
    const auto port = info.value("port", 0);
    if (port < 1 || port > 65535) {
        return std::nullopt;
    }
    return Endpoint{
        .host = info.at(info.contains("ipv4Addr") ? "ipv4Addr" : "ipv6Addr").get<std::string>(),
        .port = static_cast<std::uint16_t>(port)};
}

json Connection::kept() const {
    return {{"id", id},
            {"service", service},
            {"owner", owner},
            {"gpsi", gpsi},
            {"user", user},
            {"names", names},
            {"flow", flow},
            {"tcp", tcp},
            {"phone", phone},
            {"a_kid", a_kid},
            {"host", host},
            {"port", port},
            {"phone_port", phone_port},
            {"from", from},
            {"from_port", from_port},
            {"least", kept_limits(least)},
            {"most", kept_limits(most)},
            {"now", kept_limits(now)},
            {"total", kept_limits(total)},
            {"quality", quality},
            {"quality_id", quality_id},
            {"quality_until", quality_until},
            {"since", since},
            {"until", until},
            {"state", state}};
}

Connection Connection::read(const json& kept) {
    Connection out;
    kept.at("id").get_to(out.id);
    kept.at("service").get_to(out.service);
    kept.at("owner").get_to(out.owner);
    kept.at("gpsi").get_to(out.gpsi);
    out.user = kept.at("user");
    out.names = kept.at("names");
    kept.at("flow").get_to(out.flow);
    kept.at("tcp").get_to(out.tcp);
    kept.at("phone").get_to(out.phone);
    kept.at("a_kid").get_to(out.a_kid);
    kept.at("host").get_to(out.host);
    kept.at("port").get_to(out.port);
    kept.at("phone_port").get_to(out.phone_port);
    kept.at("from").get_to(out.from);
    kept.at("from_port").get_to(out.from_port);
    out.least = read_limits(kept.at("least"));
    out.most = read_limits(kept.at("most"));
    out.now = read_limits(kept.at("now"));
    out.total = read_limits(kept.at("total"));
    kept.at("quality").get_to(out.quality);
    kept.at("quality_id").get_to(out.quality_id);
    kept.at("quality_until").get_to(out.quality_until);
    kept.at("since").get_to(out.since);
    kept.at("until").get_to(out.until);
    kept.at("state").get_to(out.state);
    return out;
}

json report(const Connection& about, const std::string& event) {
    json out{{"event", event},
             {"valTgtUe", about.user},
             {"valServiceId", about.service},
             {"timestamp", sbi_core::format_rfc3339(Clock::now())}};
    if (event == "ESTABLISHED") {
        out["connEstData"] = {{"ddServerConnInfo", conn_info(about.from, about.from_port)}};
        if (about.until != 0) {
            out["connEstData"]["comLifetime"] =
                std::max<std::int64_t>(about.until - seconds(Clock::now()), 0);
        }
    } else if (event == "CLIENT_CONN_STATUS") {
        out["clientConnStat"] = about.state;
    }
    return out;
}

Connections::Connections(
    Settings settings, Needs needs, Kept kept, Relay& relay, Policies& policies)
    : settings_(std::move(settings)), needs_(std::move(needs)), relay_(relay), policies_(policies),
      requests_(kept.requests, settings_.most_requests), state_(kept.connections) {
    for (const auto& [id, text] : state_.load()) {
        auto one = Connection::read(json::parse(text));
        const auto old_port = one.phone_port;
        const auto opened = relay_.open(id,
                                        {.tcp = one.tcp,
                                         .phone = one.phone,
                                         .server = one.host,
                                         .port = one.port,
                                         .phone_port = one.phone_port},
                                        one.now);
        if (opened && opened->phone_port == old_port) {
            if (!one.tcp) {
                one.from_port = opened->server_port;
            }
            state_.put(id, one.kept().dump());
            connections_.emplace(id, std::move(one));
            continue;
        }
        spdlog::warn("sealdd: a connection could not be opened again after the start");
        relay_.close(id);
        state_.remove(id);
        needs_.tell(one, report(one, "RELEASED"));
        if (!one.quality_id.empty()) {
            needs_.end_order(one.quality_id);
        }
    }
}

tl::expected<json, Refusal>
Connections::request(const Services& services, const std::string& caller, const json& wanted) {
    if (!wanted.contains("valServiceId")) {
        return tl::make_unexpected(bad("the service is needed", "/valServiceId"));
    }
    const auto own = mine(services, caller, {wanted.at("valServiceId").get<std::string>()});
    if (own.empty()) {
        return tl::make_unexpected(forbidden("the caller does not act for this service"));
    }
    if (wanted.contains("valTargetId") && own.front()->find(wanted.at("valTargetId")) == nullptr) {
        return tl::make_unexpected(forbidden("it is no user of this service"));
    }
    if (!wanted.contains("valServerConnInfo")) {
        return tl::make_unexpected(
            bad("where the application server is, is needed", "/valServerConnInfo"));
    }
    const auto server = read_conn_info(wanted.at("valServerConnInfo"));
    if (!server) {
        return tl::make_unexpected(bad(
            "it is an address with a port, or udp:// or tcp:// with both", "/valServerConnInfo"));
    }
    if (!own.front()->hosts.contains(server->host)) {
        return tl::make_unexpected(
            forbidden("the operator lets this service send no data to " + server->host));
    }
    if (wanted.contains("qosInfo") && !wanted.at("qosInfo").contains("qosReference")) {
        return tl::make_unexpected(forbidden("only a quality by name (qosReference) is possible"));
    }
    if (wanted.contains("valUsersBdw")) {
        const auto& users = wanted.at("valUsersBdw");
        for (const auto& [least, most, total] :
             {std::tuple{"minUlBdw", "maxUlBdw", "totalUlBdw"},
              std::tuple{"minDlBdw", "maxDlBdw", "totalDlBdw"}}) {
            if (users.at(least) > users.at(most)) {
                return tl::make_unexpected(bad("its least is over its most", "/valUsersBdw"));
            }
            if (wanted.contains("valServerBdw") &&
                wanted.at("valServerBdw").at(total) < users.at(least)) {
                return tl::make_unexpected(
                    bad("the server has less than one user needs", "/valServerBdw"));
            }
        }
    }
    const json kept{{"owner", caller},
                    {"until", seconds(Clock::now() + settings_.requests_live)},
                    {"host", server->host},
                    {"port", server->port},
                    {"content", wanted}};
    // There is no way to take a request back, so a new one replaces that for the same traffic.
    bool replaced = false;
    for (const auto& [id, old] : requests_.all()) {
        if (old.at("until").get<std::int64_t>() < seconds(Clock::now())) {
            requests_.remove(id);
        } else if (!replaced && old.at("owner") == caller && old.at("host") == kept.at("host") &&
                   old.at("port") == kept.at("port") &&
                   old.at("content").at("valServiceId") == wanted.at("valServiceId") &&
                   old.at("content").value("valTargetId", json()) ==
                       wanted.value("valTargetId", json())) {
            replaced = requests_.replace(id, kept);
        }
    }
    if (!replaced && !requests_.add(kept)) {
        return tl::make_unexpected(
            Refusal{.status = 503, .why = "there are too many requests", .where = ""});
    }
    return json{{"ddServerConnInfo", conn_info(settings_.server_address, 0)}};
}

std::optional<json> Connections::request_for(const Service& service,
                                             const User& user,
                                             const std::string& host,
                                             std::uint16_t port,
                                             Clock::time_point now) const {
    std::optional<json> found;
    for (const auto& [id, kept] : requests_.all()) {
        const auto& content = kept.at("content");
        if (kept.at("until").get<std::int64_t>() < seconds(now) ||
            content.at("valServiceId") != service.id ||
            (!host.empty() && (kept.at("host") != host || kept.at("port") != port))) {
            continue;
        }
        if (content.contains("valTargetId")) {
            if (user.is(content.at("valTargetId"))) {
                return std::optional<json>(kept); // one for this user counts before one for all
            }
        } else {
            found = kept;
        }
    }
    return found;
}

bool Connections::share(Connection& made, const Policies::Together& rules) {
    std::vector<Connection*> those;
    for (auto& [id, one] : connections_) {
        if (id != made.id && one.service == made.service && one.owner == made.owner) {
            those.push_back(&one);
        }
    }
    std::vector<Share> up;
    std::vector<Share> down;
    those.push_back(&made);
    for (const auto* one : those) {
        up.push_back({.least = one->least.up, .most = one->most.up, .now = one->now.up});
        down.push_back({.least = one->least.down, .most = one->most.down, .now = one->now.down});
    }
    if (!share_bandwidth(made.total.up, up, rules.share_up) ||
        !share_bandwidth(made.total.down, down, rules.share_down)) {
        return false;
    }
    for (std::size_t i = 0; i < those.size(); ++i) {
        const Relay::Limits now{.up = up[i].now, .down = down[i].now};
        if (those[i] != &made && !(now == those[i]->now)) {
            those[i]->now = now;
            relay_.limit(those[i]->id, now);
            keep(*those[i]);
        }
        those[i]->now = now;
    }
    return true;
}

void Connections::keep(const Connection& one) {
    state_.put(one.id, one.kept().dump());
}

tl::expected<Connection, Connections::Failed>
Connections::establish(const Services& services, const Phone& phone, const Establishment& wanted) {
    const auto fail = [](const char* cause, std::string why) {
        return tl::make_unexpected(Failed{.cause = cause, .why = std::move(why)});
    };
    const auto server = parse_endpoint(wanted.endpoint);
    if (!server) {
        return fail("VAL client error", "the endpoint is no address with a port");
    }
    const auto now = Clock::now();
    const Service* service = nullptr;
    const User* user = nullptr;
    std::optional<json> request;
    for (const auto& [id, one] : services) {
        const auto* known = one.by_gpsi(phone.gpsi);
        if (known == nullptr || (!wanted.service.empty() && wanted.service != id)) {
            continue;
        }
        if (auto found = request_for(one, *known, server->host, server->port, now);
            found && one.hosts.contains(server->host)) {
            service = &one;
            user = known;
            request = std::move(found);
            break;
        }
    }
    if (service == nullptr) {
        return fail("VAL client error", "no application server has asked for this connection");
    }
    const auto& content = request->at("content");
    Connection made;
    made.id = phone.gpsi + "." + std::to_string(wanted.flow);
    made.service = service->id;
    request->at("owner").get_to(made.owner);
    made.gpsi = phone.gpsi;
    made.user = user->target();
    made.names = user->names();
    made.flow = wanted.flow;
    made.tcp = wanted.tcp;
    made.phone = phone.address;
    made.a_kid = phone.a_kid;
    made.host = server->host;
    made.port = server->port;
    if (content.contains("valUsersBdw")) {
        const auto& limits = content.at("valUsersBdw");
        made.least = {.up = limits.at("minUlBdw"), .down = limits.at("minDlBdw")};
        made.most = {.up = limits.at("maxUlBdw"), .down = limits.at("maxDlBdw")};
    }
    if (content.contains("valServerBdw")) {
        const auto& limits = content.at("valServerBdw");
        made.total = {.up = limits.at("totalUlBdw"), .down = limits.at("totalDlBdw")};
    }
    made.quality = content.value("/qosInfo/qosReference"_json_pointer, std::string{});
    made.since = seconds(now);
    if (wanted.lifetime_ms > 0) {
        made.until = seconds(now + std::chrono::milliseconds(wanted.lifetime_ms + 999));
    }
    made.state = "REACHABLE";
    const auto rules = policies_.of(service->id, *user, now);
    if (!rules.is_time) {
        return fail("SEALDD policy mismatch", "it is not the time for it");
    }
    release(phone.gpsi, wanted.flow); // the same flow again
    {
        const std::lock_guard lock(mutex_);
        if (connections_.size() >= settings_.most) {
            return fail("Other", "there are too many connections");
        }
        if (!share(made, rules)) {
            return tl::make_unexpected(Failed{.cause = "Other",
                                              .why = "the bandwidth that is left is too little",
                                              .later = true});
        }
        connections_.emplace(made.id, made); // its bandwidth is taken
    }
    auto opened = open(std::move(made), false);
    if (!opened) {
        return opened;
    }
    needs_.tell(*opened, report(*opened, "ESTABLISHED"));
    return opened;
}

tl::expected<Connection, Connections::Failed> Connections::open(Connection made, bool again) {
    std::string why = "the charging system does not grant it";
    const auto now = [&] {
        const std::lock_guard lock(mutex_); // others may have changed it
        const auto it = connections_.find(made.id);
        return it == connections_.end() ? made.now : it->second.now;
    };
    const auto really = [&] {
        const auto opened = relay_.open(
            made.id,
            {.tcp = made.tcp, .phone = made.phone, .server = made.host, .port = made.port},
            now());
        if (!opened) {
            why = opened.error();
            return false;
        }
        made.phone_port = opened->phone_port;
        made.from =
            opened->server_address.empty() ? settings_.server_address : opened->server_address;
        made.from_port = opened->server_port;
        return true;
    };
    bool done = false;
    if (again) {
        done = really(); // it was paid for where it began
    } else {
        needs_.charge(made, [&] { return done = really(); });
    }
    if (!done) {
        const std::lock_guard lock(mutex_);
        connections_.erase(made.id);
        return tl::make_unexpected(Failed{.cause = "Other", .why = why});
    }
    if (!made.quality.empty()) {
        auto ordered = needs_.order(made, made.quality);
        made.quality_id = std::move(ordered.id);
        made.quality_until = ordered.until;
        if (made.quality_id.empty()) {
            spdlog::warn("sealdd: a connection is without the quality {}", made.quality);
        }
    }
    const std::lock_guard lock(mutex_);
    made.now = connections_.at(made.id).now;
    relay_.limit(made.id, made.now);
    connections_.at(made.id) = made;
    traffic_[made.id] = {.octets = 0, .last = Clock::now()};
    keep(made);
    return made;
}

void Connections::drop(const Connection& old) {
    relay_.close(old.id);
    needs_.tell(old, report(old, "RELEASED"));
    if (!old.quality_id.empty()) {
        needs_.end_order(old.quality_id);
    }
}

bool Connections::release(const std::string& gpsi, std::uint16_t flow) {
    std::optional<Connection> old;
    {
        const std::lock_guard lock(mutex_);
        const auto it = connections_.find(gpsi + "." + std::to_string(flow));
        if (it == connections_.end() || it->second.phone_port == 0) { // or it is being made
            return false;
        }
        old = std::move(it->second);
        connections_.erase(it);
        traffic_.erase(old->id);
        state_.remove(old->id);
    }
    drop(*old);
    return true;
}

void Connections::seen(const Phone& phone) {
    const std::lock_guard lock(mutex_);
    for (auto& [id, one] : connections_) {
        if (one.gpsi == phone.gpsi && one.phone_port != 0 && one.a_kid != phone.a_kid) {
            one.a_kid = phone.a_kid; // the relay stays with the address of the connection
            keep(one);
        }
    }
}

void Connections::said(const std::string& gpsi, const std::string& state) {
    std::vector<Connection> changed;
    {
        const std::lock_guard lock(mutex_);
        for (auto& [id, one] : connections_) {
            if (one.gpsi == gpsi && one.phone_port != 0 && one.state != state) {
                one.state = state;
                keep(one);
                changed.push_back(one);
            }
        }
    }
    for (const auto& one : changed) {
        needs_.tell(one, report(one, "CLIENT_CONN_STATUS"));
    }
}

std::vector<Connection> Connections::all() const {
    const std::lock_guard lock(mutex_);
    std::vector<Connection> out;
    for (const auto& [id, one] : connections_) {
        if (one.phone_port != 0) {
            out.push_back(one);
        }
    }
    return out;
}

std::vector<Connection> Connections::of(const std::string& service) const {
    auto out = all();
    std::erase_if(out, [&](const Connection& one) { return one.service != service; });
    return out;
}

tl::expected<Connection, Refusal> Connections::take_over(const Services& services,
                                                         const Connection& from) {
    const auto no = [](std::string why) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = std::move(why), .where = "RELOCATION_REJECTED"});
    };
    const auto service = services.find(from.service);
    const auto* user = service == services.end() ? nullptr : service->second.find(from.user);
    if (user == nullptr) {
        return no("it is no user of a service here");
    }
    const auto request = request_for(service->second, *user, "", 0, Clock::now());
    if (!request) {
        return no("no application server here has asked for this service");
    }
    auto made = from;
    made.gpsi = user->gpsi;
    made.id = made.gpsi + "." + std::to_string(made.flow);
    made.user = user->target();
    made.names = user->names();
    request->at("owner").get_to(made.owner);
    request->at("host").get_to(made.host);
    request->at("port").get_to(made.port);
    if (!service->second.hosts.contains(made.host)) {
        return no("the operator lets this service send no data to " + made.host);
    }
    const auto rules = policies_.of(made.service, *user, Clock::now());
    release(made.gpsi, made.flow);
    {
        const std::lock_guard lock(mutex_);
        if (connections_.size() >= settings_.most || !share(made, rules)) {
            return no("there is no room for it");
        }
        connections_.emplace(made.id, made);
    }
    auto opened = open(std::move(made), true);
    if (!opened) {
        return no(opened.error().why);
    }
    needs_.tell(*opened, report(*opened, "ESTABLISHED"));
    return *std::move(opened);
}

void Connections::better_quality(const std::string& id, const std::string& quality) {
    std::optional<Connection> one;
    {
        const std::lock_guard lock(mutex_);
        const auto it = connections_.find(id);
        if (it == connections_.end() || it->second.quality == quality) {
            return;
        }
        it->second.quality = quality; // asked for once
        one = it->second;
    }
    const auto ordered = needs_.order(*one, quality);
    std::string over = ordered.id; // the one that nobody needs
    {
        const std::lock_guard lock(mutex_);
        const auto it = connections_.find(id);
        if (it != connections_.end()) {
            if (!ordered.id.empty()) {
                over = std::exchange(it->second.quality_id, ordered.id);
                it->second.quality_until = ordered.until;
            }
            keep(it->second);
        }
    }
    if (!over.empty()) {
        needs_.end_order(over);
    }
}

void Connections::look(const Services& services, Clock::time_point now) {
    std::vector<std::pair<std::string, std::uint16_t>> over;
    for (const auto& one : all()) {
        const auto service = services.find(one.service);
        const auto* user = service == services.end() ? nullptr : service->second.by_gpsi(one.gpsi);
        bool ends = user == nullptr || (one.until != 0 && seconds(now) >= one.until) ||
                    !policies_.of(one.service, *user, now).is_time;
        if (const auto count = relay_.count(one.id)) {
            const std::lock_guard lock(mutex_);
            const auto it = traffic_.try_emplace(one.id, Traffic{.octets = 0, .last = now}).first;
            if (const auto octets = count->up + count->down; octets != it->second.octets) {
                it->second = {.octets = octets, .last = now};
            }
            ends = ends || (settings_.idle.count() > 0 && now - it->second.last > settings_.idle);
        }
        if (ends) {
            over.emplace_back(one.gpsi, one.flow);
        }
    }
    for (const auto& [gpsi, flow] : over) {
        release(gpsi, flow);
    }
    for (const auto& one : all()) {
        if (one.quality_id.empty() || one.quality_until > seconds(now) + 300) {
            continue;
        }
        const auto longer = needs_.order_longer(one);
        const std::lock_guard lock(mutex_);
        const auto it = connections_.find(one.id);
        if (it != connections_.end() && it->second.quality_id == one.quality_id) {
            it->second.quality_id = longer.id; // empty: the network gives it no more
            it->second.quality_until = longer.until;
            keep(it->second);
        }
    }
    // What those who have gone leave goes to the others, where their owner lets it move.
    for (auto& one : all()) {
        const auto service = services.find(one.service);
        const auto* user = service == services.end() ? nullptr : service->second.by_gpsi(one.gpsi);
        if (user == nullptr) {
            continue;
        }
        const auto rules = policies_.of(one.service, *user, now);
        const std::lock_guard lock(mutex_);
        const auto it = connections_.find(one.id);
        if ((rules.share_up || rules.share_down) && it != connections_.end()) {
            const auto before = it->second.now;
            if (share(it->second, rules) && !(it->second.now == before)) {
                relay_.limit(one.id, it->second.now);
                keep(it->second);
            }
        }
    }
}

} // namespace sealdd
