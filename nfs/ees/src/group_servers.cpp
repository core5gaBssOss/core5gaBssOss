#include "group_servers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace ees {

using nlohmann::json;
using Clock = std::chrono::system_clock;

namespace {

std::int64_t seconds_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch())
        .count();
}

} // namespace

GroupServers::GroupServers(Settings settings,
                           std::vector<Peer> peers,
                           ue_tracking::Resources& kept,
                           const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), peers_(std::move(peers)), kept_(kept), client_(tls),
      token_(
          client_, settings_.nrf_base + "/oauth2/token", settings_.instance_id, "eees-cea", "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(3));
}

std::optional<std::pair<std::string, json>> GroupServers::entry(const std::string& group,
                                                                const std::string& eas_id) const {
    for (auto& [id, stored] : kept_.all()) {
        if (stored.at("group") == group && stored.at("easId") == eas_id &&
            stored.at("until").get<std::int64_t>() > seconds_now()) {
            return std::pair{id, stored};
        }
    }
    return std::nullopt;
}

std::optional<json> GroupServers::find(const std::string& group, const std::string& eas_id) const {
    const std::lock_guard lock(mutex_);
    auto found = entry(group, eas_id);
    return found.has_value() ? std::optional<json>(std::in_place, std::move(found->second))
                             : std::nullopt;
}

tl::expected<json, std::string> GroupServers::settle(const std::string& group,
                                                     const Registrations::Registration& server) {
    const auto& eas_id = server.profile.at("easId");
    json stored;
    std::optional<std::string> added;
    {
        const std::lock_guard lock(mutex_); // two phones that are first together agree
        if (auto there = entry(group, eas_id.get<std::string>())) {
            stored = std::move(there->second);
        } else {
            auto untold = json::array();
            for (const auto& peer : peers_) {
                untold.push_back(peer.ees_id);
            }
            stored = {{"group", group},
                      {"easId", eas_id},
                      {"endPt", server.profile.at("endPt")},
                      {"eesId", settings_.ees_id},
                      {"until", seconds_now() + settings_.lifetime.count()},
                      {"registration", server.id},
                      {"untold", untold}};
            added = kept_.add(stored);
            if (!added.has_value()) {
                return tl::make_unexpected("too many common servers");
            }
        }
    }
    if (added.has_value()) {
        worker_.try_post([this, id = *added] { announce(id); });
    }
    json binding{{"appGroupId", group},
                 {"easId", eas_id},
                 {"easEndpoints", json::array({stored.at("endPt")})}};
    if (stored.at("eesId") == settings_.ees_id) {
        binding["eesEndpoint"] = {{"uri", settings_.self_base}};
    } else if (stored.contains("eesEndPt")) {
        binding["eesEndpoint"] = stored.at("eesEndPt");
    }
    return binding;
}

GroupServers::Taken GroupServers::take(const json& info) {
    json stored{{"group", info.at("appGrpId")},
                {"easId", info.at("easId")},
                {"endPt", info.at("easEndPt")},
                {"eesId", info.at("requestorId")},
                {"until", seconds_now() + settings_.lifetime.count()}};
    if (info.contains("requestorEndPt")) {
        stored["eesEndPt"] = info.at("requestorEndPt");
    }
    const std::lock_guard lock(mutex_);
    const auto there =
        entry(info.at("appGrpId").get<std::string>(), info.at("easId").get<std::string>());
    if (!there.has_value()) {
        return kept_.add(stored).has_value() ? Taken::Yes : Taken::Full;
    }
    const auto& [id, before] = *there;
    if (before.at("eesId").get<std::string>() < info.at("requestorId").get<std::string>()) {
        return before.at("endPt") == info.at("easEndPt") ? Taken::Yes : Taken::Ours;
    }
    return kept_.replace(id, stored) ? Taken::Yes : Taken::Full;
}

void GroupServers::refresh(const Registrations& servers) {
    const std::lock_guard lock(mutex_);
    for (const auto& [id, stored] : kept_.all()) {
        if (stored.at("until").get<std::int64_t>() <= seconds_now() ||
            (stored.contains("registration") &&
             !servers.get(stored.at("registration").get<std::string>()).has_value())) {
            kept_.remove(id);
        } else if (!stored.value("untold", json::array()).empty()) {
            worker_.try_post([this, id] { announce(id); });
        }
    }
}

void GroupServers::announce(const std::string& id) {
    const auto stored = kept_.get(id);
    if (!stored.has_value()) {
        return;
    }
    const json info{{"requestorId", settings_.ees_id},
                    {"requestorEndPt", {{"uri", settings_.self_base}}},
                    {"easId", stored->at("easId")},
                    {"easEndPt", stored->at("endPt")},
                    {"appGrpId", stored->at("group")}};
    for (const auto& name : stored->value("untold", json::array())) {
        const auto peer = std::ranges::find(peers_, name.get<std::string>(), &Peer::ees_id);
        if (peer != peers_.end()) {
            const auto token = token_.get_bearer_token();
            if (!token.has_value()) {
                spdlog::warn("ees: no token to announce a common server: {}", token.error());
                return;
            }
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = peer->base_url + "/eees-cea/v1/declare";
            req.headers.emplace("authorization", "Bearer " + *token);
            req.headers.emplace("content-type", "application/json");
            req.body = info.dump();
            const auto resp = client_.send(req);
            const int status = resp.has_value() ? static_cast<int>(resp->status) : 0;
            if (status / 100 != 2) {
                spdlog::warn("ees: the EES {} did not take the common server of a group: {}",
                             peer->ees_id,
                             resp.has_value() ? "HTTP " + std::to_string(status) : resp.error());
            }
            if (status / 100 != 2 && status != 403) { // 403: it has one that comes first
                continue;
            }
        }
        const std::lock_guard lock(mutex_);
        if (auto now = kept_.get(id); now.has_value() && now->contains("untold")) {
            std::erase(now->at("untold").get_ref<json::array_t&>(), name);
            kept_.replace(id, std::move(*now));
        }
    }
}

} // namespace ees
