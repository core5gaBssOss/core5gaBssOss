#include "ecs_link.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/nrf_heartbeat.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "TS29558_Eecs_EESRegistration_grp.hpp"

namespace ees {

using nlohmann::json;
using namespace std::chrono_literals;

tl::expected<EcsSettings, std::string> parse_ecs(const json& setting) {
    EcsSettings out;
    try {
        for (const auto& [name, unused] : setting.items()) {
            if (name != "enabled" && name != "base_url" && name != "lifetime_seconds" &&
                name != "profile") {
                return tl::make_unexpected(name + " is not known");
            }
        }
        out.enabled = setting.at("enabled").get<bool>();
        out.base_url = setting.at("base_url").get<std::string>();
        out.lifetime = std::chrono::seconds(setting.at("lifetime_seconds").get<int>());
        out.profile = setting.at("profile");
        if (!out.enabled) {
            return out;
        }
        if (out.profile.contains("endPt") || out.profile.contains("easIds")) {
            return tl::make_unexpected("profile: endPt and easIds are set by the EES itself");
        }
        if (out.base_url.empty() || out.lifetime < 10s) {
            return tl::make_unexpected("base_url, and lifetime_seconds of 10 or more are needed");
        }
        if (out.profile.at("eesId").get<std::string>().empty()) {
            return tl::make_unexpected("profile: eesId is empty");
        }
        // What the ECS would refuse, or not see, is said here already.
        auto whole = out.profile;
        whole["endPt"] = {{"uri", "https://ees"}};
        const json read = whole.get<sbi_gen::EESProfile>();
        for (const auto& [name, unused] : whole.items()) {
            if (!read.contains(name)) {
                return tl::make_unexpected("profile: " + name + " is not of an EESProfile");
            }
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

EcsLink::EcsLink(EcsSettings settings,
                 const std::string& self_base,
                 const std::string& nrf_base,
                 const std::string& instance_id,
                 const sbi_core::http2::TlsConfig& tls,
                 std::function<json()> servers)
    : settings_(std::move(settings)), self_base_(self_base), servers_(std::move(servers)),
      client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, "eecs-eesregistration", "AF"),
      thread_([this](const std::stop_token& stop) {
          // An ECS that does not answer must not hold up the end of this program.
          client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
          run(stop);
      }) {}

std::optional<sbi_core::http2::ClientResponse>
EcsLink::call(const char* method, const std::string& url, const std::string& body) {
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the ECS: {}", token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body;
    }
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("ees: no answer of the ECS: {}", resp.error());
        return std::nullopt;
    }
    return *resp;
}

bool EcsLink::say(const json& profile) {
    const auto until = std::chrono::system_clock::now() + settings_.lifetime;
    const auto body =
        json{{"eesProf", profile}, {"expTime", sbi_core::format_rfc3339(until)}}.dump();
    if (!registration_.empty()) {
        const auto resp = call("PUT", registration_, body);
        if (!resp.has_value() || resp->status != 404) {
            const bool done = resp.has_value() && resp->status / 100 == 2;
            if (resp.has_value() && !done) {
                spdlog::warn("ees: the ECS refuses an update: HTTP {}", resp->status);
            }
            return done;
        }
        registration_.clear(); // it has forgotten this EES
    }
    const auto resp =
        call("POST", settings_.base_url + "/eecs-eesregistration/v1/registrations", body);
    if (!resp.has_value()) {
        return false;
    }
    const auto location = resp->headers.find("location");
    if (resp->status != 201 || location == resp->headers.end()) {
        spdlog::warn("ees: the ECS refuses the registration: HTTP {}", resp->status);
        return false;
    }
    registration_ = location->second.starts_with("/") ? settings_.base_url + location->second
                                                      : location->second;
    spdlog::info("ees: registered with the ECS");
    return true;
}

void EcsLink::run(const std::stop_token& stop) {
    json told;
    std::chrono::steady_clock::time_point again; // when it has to be renewed
    while (sbi_core::nrf::sleep_unless_stopped(stop, 1s)) {
        auto profile = settings_.profile;
        profile["endPt"] = {{"uri", self_base_}};
        if (auto servers = servers_(); !servers.empty()) {
            profile["easIds"] = std::move(servers);
        }
        const auto now = std::chrono::steady_clock::now();
        if (profile == told && now < again) {
            continue;
        }
        if (say(profile)) {
            told = std::move(profile);
            again = now + settings_.lifetime / 2;
        } else if (!sbi_core::nrf::sleep_unless_stopped(stop, 4s)) {
            break;
        }
    }
    if (!registration_.empty()) {
        call("DELETE", registration_, "");
    }
}

} // namespace ees
