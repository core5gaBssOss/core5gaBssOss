#include "edge_load.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace adaes {

using nlohmann::json;

namespace {

std::int64_t milliseconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

// AnalyticsIdEl of a subscription: as it says, or by what it is about.
std::string id_of(const json& subscription) {
    const char* const meant = subscription.contains("destinationEasInfo") ? "EAS"
                              : subscription.contains("destinationEesId") ? "EES"
                                                                          : "EDGE_PLATFORM";
    return subscription.value("analyticsId", meant);
}

} // namespace

tl::expected<std::vector<Site>, std::string> parse_sites(const json& setting) {
    std::vector<Site> out;
    try {
        for (const auto& one : setting) {
            Site site{.ees_id = one.at("ees_id").get<std::string>(),
                      .base_url = one.at("base_url").get<std::string>(),
                      .dnn = one.at("dnn").get<std::string>(),
                      .dnais = one.value("dnais", std::set<std::string>{})};
            if (site.ees_id.empty() || site.dnn.empty() ||
                std::ranges::any_of(out, [&](const Site& s) { return s.ees_id == site.ees_id; })) {
                return tl::make_unexpected("ees_id or dnn is empty, or an ees_id is there twice");
            }
            if (!site.base_url.starts_with("https://")) {
                return tl::make_unexpected(site.ees_id + ": base_url is no https address");
            }
            out.push_back(std::move(site));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

json to_json(const History& history) {
    json out = json::array();
    for (const auto& sample : history) {
        json one{{"at", sample.at}};
        if (sample.answered) {
            one["clients"] = sample.clients;
            auto& applications = one["applications"] = json::object();
            for (const auto& [id, application] : sample.applications) {
                applications[id] = {application.connections, application.available};
            }
        }
        out.push_back(std::move(one));
    }
    return out;
}

History history_of(const json& stored) {
    History out;
    for (const auto& one : stored) {
        Sample sample{.at = one.at("at").get<std::int64_t>(),
                      .answered = one.contains("clients"),
                      .clients = one.value("clients", std::int64_t{0}),
                      .applications = {}};
        for (const auto& [id, application] : one.value("applications", json::object()).items()) {
            sample.applications[id] = {.connections = application.at(0).get<std::int64_t>(),
                                       .available = application.at(1).get<bool>()};
        }
        out.push_back(std::move(sample));
    }
    return out;
}

std::optional<Sample> sample_of(const std::string& output, std::int64_t at) {
    try {
        const auto said = json::parse(output);
        Sample out{.at = at,
                   .answered = true,
                   .clients = said.at("eesConn").get<std::int64_t>(),
                   .applications = {}};
        for (const auto& [id, one] : said.at("eas").items()) {
            out.applications[id] = {.connections = one.at("easConn").get<std::int64_t>(),
                                    .available = one.at("available").get<bool>()};
        }
        return out;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

std::optional<std::string> edge_error(const json& subscription) {
    const bool eas = subscription.contains("destinationEasInfo");
    const bool ees = subscription.contains("destinationEesId");
    const bool dnai = subscription.contains("dnai");
    const bool dnn = subscription.contains("dnn");
    if (!eas && !ees && dnai == dnn) { // the anyOf of the file
        return "destinationEasInfo, destinationEesId, or one of dnai and dnn is needed";
    }
    const auto id = id_of(subscription);
    if (id != "EAS" && id != "EES" && id != "EDGE_PLATFORM") {
        return "analyticsId: " + id + " is not known";
    }
    if ((id == "EAS" && !eas) || (id == "EES" && !ees) ||
        (id == "EDGE_PLATFORM" && !dnai && !dnn && !ees)) {
        return "what " + id + " is about is not said";
    }
    if (subscription.at("analyticsType").at("category") != "STATISTICS") {
        return "analyticsType: only STATISTICS are supported";
    }
    for (const char* name : {"area", "dataProdProfile"}) {
        if (subscription.contains(name)) {
            return std::string(name) + " is not supported";
        }
    }
    if (subscription.contains("timeInterval")) {
        const auto& interval = subscription.at("timeInterval");
        const auto from = sbi_core::parse_rfc3339(interval.at("startTime").get<std::string>());
        const auto to = sbi_core::parse_rfc3339(interval.at("stopTime").get<std::string>());
        if (!from.has_value() || !to.has_value() || *to <= *from) {
            return "timeInterval: a start and a later end are needed";
        }
    }
    if (!subscription.at("notifUri").get<std::string>().starts_with("https://")) {
        return "notifUri: an https URI is needed";
    }
    return std::nullopt;
}

std::optional<json> edge_analytics(const json& subscription,
                                   const std::vector<Site>& sites,
                                   const std::map<std::string, History>& histories) {
    const auto id = id_of(subscription);
    const auto eas = subscription.value("destinationEasInfo", "");
    std::int64_t from = 0;
    std::int64_t to = 0;
    std::size_t samples = 0;
    std::size_t missing = 0;
    double clients = 0;
    double connections = 0;
    for (const auto& site : sites) {
        const auto found = histories.find(site.ees_id);
        if (found == histories.end() || found->second.empty() ||
            (subscription.contains("destinationEesId") &&
             subscription.at("destinationEesId") != site.ees_id) ||
            (subscription.contains("dnn") && subscription.at("dnn") != site.dnn) ||
            (subscription.contains("dnai") &&
             !site.dnais.contains(subscription.at("dnai").get<std::string>()))) {
            continue;
        }
        auto history = found->second;
        if (subscription.contains("timeInterval")) {
            const auto time = [&](const char* name) {
                return milliseconds(*sbi_core::parse_rfc3339(
                    subscription.at("timeInterval").at(name).get<std::string>()));
            };
            const auto begin = time("startTime");
            const auto end = time("stopTime");
            std::erase_if(history,
                          [&](const Sample& one) { return one.at < begin || one.at > end; });
            if (history.empty()) {
                continue;
            }
        }
        // Of an application: from when the site had it first.
        auto first = history.begin();
        if (id == "EAS") {
            first = std::ranges::find_if(
                history, [&](const Sample& one) { return one.applications.contains(eas); });
            if (first == history.end()) {
                continue;
            }
        }
        std::size_t answered = 0;
        double site_clients = 0;
        double site_connections = 0;
        for (auto at = first; at != history.end(); ++at) {
            ++samples;
            const auto here = at->applications.find(eas);
            if (!at->answered ||
                (id == "EAS" && (here == at->applications.end() || !here->second.available))) {
                ++missing;
            }
            if (!at->answered) {
                continue;
            }
            ++answered;
            site_clients += static_cast<double>(at->clients);
            for (const auto& [unused, application] : at->applications) {
                site_connections += static_cast<double>(application.connections);
            }
        }
        if (answered > 0) { // the mean of each site, and all sites together
            clients += site_clients / static_cast<double>(answered);
            connections += site_connections / static_cast<double>(answered);
        }
        from = from == 0 ? first->at : std::min(from, first->at);
        to = std::max(to, history.back().at);
    }
    if (samples == 0) {
        return std::nullopt;
    }
    const auto time = [](std::int64_t at) {
        return sbi_core::format_rfc3339(Clock::time_point(std::chrono::milliseconds(at)));
    };
    json about{{"timeWnd", {{"startTime", time(from)}, {"stopTime", time(to)}}}};
    if (id == "EDGE_PLATFORM") {
        about["easConn"] = std::llround(connections);
        about["eesConn"] = std::llround(clients);
        return std::optional<json>(std::in_place,
                                   json{{"analyticsId", id}, {"platAnalytics", std::move(about)}});
    }
    const auto share =
        std::llround(100.0 * static_cast<double>(missing) / static_cast<double>(samples));
    about[id == "EES" ? "eesUnavailPer" : "easUnavailPer"] = share;
    return std::optional<json>(
        std::in_place,
        json{{"analyticsId", id},
             {id == "EES" ? "eesAnalytics" : "easAnalytics", std::move(about)}});
}

json edge_notification(const json& subscription, const json& output) {
    return subscription.contains("analyticsId") ? json{{"output", output}}
                                                : json{{"analyticsOutput", output.dump()}};
}

json edge_essence(json output) {
    for (const char* name : {"platAnalytics", "eesAnalytics", "easAnalytics"}) {
        if (output.contains(name)) {
            output.at(name).erase("timeWnd");
        }
    }
    return output;
}

EdgeLoad::EdgeLoad(Settings settings,
                   nf_config::StateMap& kept,
                   const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), kept_(kept), client_(tls),
      token_(client_,
             settings_.nrf_base + "/oauth2/token",
             settings_.instance_id,
             "ss-adccf-dc",
             "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    for (const auto& [id, text] : kept_.load()) {
        histories_[id] = history_of(json::parse(text));
    }
    for (const auto& site : settings_.sites) {
        keys_[sbi_core::generate_uuid_v4()] = site.ees_id;
        heard_[site.ees_id] = milliseconds(Clock::now());
    }
}

std::optional<json> EdgeLoad::result(const json& subscription) const {
    const std::lock_guard lock(mutex_);
    return edge_analytics(subscription, settings_.sites, histories_);
}

void EdgeLoad::add(const std::string& ees_id, Sample sample) {
    const std::lock_guard lock(mutex_);
    auto& history = histories_[ees_id];
    const auto oldest = sample.at - std::chrono::milliseconds(settings_.window).count();
    std::erase_if(history, [&](const Sample& one) { return one.at < oldest; });
    if (sample.answered) {
        heard_[ees_id] = sample.at;
    }
    history.push_back(std::move(sample));
    kept_.put(ees_id, to_json(history).dump());
}

bool EdgeLoad::reported(const std::string& key, const json& notification) {
    const auto site = keys_.find(key);
    if (site == keys_.end()) {
        return false;
    }
    auto sample = sample_of(notification.at("dataOutput").at("dataOutput").get<std::string>(),
                            milliseconds(Clock::now()));
    if (sample.has_value()) {
        add(site->second, std::move(*sample));
    } else {
        spdlog::warn("adaes: the report of {} cannot be read", site->second);
    }
    return true;
}

// The subscription ends by itself when this server does not renew it.
void EdgeLoad::order(const Site& site, const std::string& key) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("adaes: no token for {}: {}", site.ees_id, bearer.error());
        return;
    }
    const auto body = json{{"dataColEvnId", "EDGE_PLATFORM"},
                           {"dataColReq",
                            {{"dataFormat", "JSON"},
                             {"repFreq", settings_.period.count()},
                             {"abstraction", 0},
                             {"accuracy", 100}}},
                           {"duration", settings_.period.count() * 5},
                           {"notifUri", settings_.callback_base + "/" + key}}
                          .dump();
    const auto send = [&](const char* method, const std::string& url) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("authorization", "Bearer " + *bearer);
        req.headers.emplace("content-type", "application/json");
        req.body = body;
        return client_.send(req);
    };
    auto& mine = orders_[site.ees_id];
    if (!mine.empty()) {
        const auto resp = send("PUT", mine);
        if (!resp.has_value() || resp->status != 404) {
            if (!resp.has_value() || resp->status / 100 != 2) {
                spdlog::warn("adaes: {} does not renew its reports", site.ees_id);
            }
            return;
        }
        mine.clear(); // it has forgotten it
    }
    const auto resp = send("POST", site.base_url + "/ss-adccf-dc/v1/subscriptions");
    if (!resp.has_value() || resp->status != 201 || !resp->headers.contains("location")) {
        spdlog::warn("adaes: {} does not report its load: {}",
                     site.ees_id,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return;
    }
    const auto& at = resp->headers.find("location")->second;
    mine = at.starts_with("/") ? site.base_url + at : at;
}

void EdgeLoad::keep_up() {
    const auto silent = std::chrono::milliseconds(settings_.period).count() * 3 / 2;
    for (const auto& [key, ees_id] : keys_) {
        const auto now = milliseconds(Clock::now());
        bool missed = false;
        {
            const std::lock_guard lock(mutex_);
            // One that never said anything is not known, rather than not available.
            missed = !histories_[ees_id].empty() && now - heard_.at(ees_id) > silent;
        }
        if (missed) {
            add(ees_id, {.at = now, .answered = false, .clients = 0, .applications = {}});
        }
        order(*std::ranges::find(settings_.sites, ees_id, &Site::ees_id), key);
    }
}

} // namespace adaes
