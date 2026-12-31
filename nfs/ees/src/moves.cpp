#include "moves.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <string_view>
#include <utility>

namespace ees {

using nlohmann::json;
using Clock = std::chrono::system_clock;

namespace {

bool has(const json& list, const std::string& one) {
    return std::ranges::any_of(list, [&](const json& entry) { return entry == one; });
}

std::optional<std::string> destination_error(const json& subscription) {
    return subscription.value("notificationDestination", "").starts_with("https://")
               ? std::nullopt
               : std::optional<std::string>("notificationDestination: an https URI is needed");
}

} // namespace

std::optional<std::string> phone_events_error(const json& subscription) {
    if (subscription.at("eecId").get<std::string>().empty()) {
        return "eecId is empty";
    }
    if (const auto event = subscription.at("eventIds").get<std::string>();
        event != "TARGET_INFORMATION" && event != "ACR_COMPLETE") {
        return "eventIds: " + event + " is not supported";
    }
    return destination_error(subscription);
}

std::optional<std::string> server_events_error(const json& subscription) {
    if (subscription.at("easId").get<std::string>().empty()) {
        return "easId is empty";
    }
    return destination_error(subscription);
}

json events_not_told(const json& subscription) {
    auto out = json::array();
    for (const auto& one : subscription.at("eventSubscs")) {
        const auto event = one.at("event").get<std::string>();
        if (event == "ACT_START_STOP" || event == "ACR_SELECTION") {
            continue;
        }
        const char* code = "OTHER_REASONS";
        if (event == "UP_PATH_CHG" || event == "ACR_MONITORING" || event == "ACR_FACILITATION") {
            code = "3GPP_UP_PATH_CHANGE_MON_NOT_AVAILABLE";
        } else if (event == "OUT_OF_SERVICE_AREA") {
            code = "3GPP_SERVICE_AREA_MON_NOT_AVAILABLE";
        }
        out.push_back({{"event", event}, {"failureCode", code}});
    }
    return out;
}

bool wants(const json& stored, const PhoneNews& news) {
    const auto& content = stored.at("content");
    // "If acIds is not included, it implies that the subscription corresponds to all ACs".
    return stored.at("ueId") == news.ue_id && content.at("eventIds") == news.event &&
           has(content.at("easIds"), news.eas_id) &&
           (!content.contains("acIds") || has(content.at("acIds"), news.ac_id));
}

json to_json(const Listener& listener) {
    json out{{"owner", listener.owner},
             {"ueId", listener.ue_id},
             {"content", listener.content},
             {"context", listener.context}};
    if (listener.expires.has_value()) {
        out["expires"] = std::chrono::duration_cast<std::chrono::milliseconds>(
                             listener.expires->time_since_epoch())
                             .count();
    }
    return out;
}

Listener listener_of(const json& stored) {
    Listener out{.owner = stored.at("owner").get<std::string>(),
                 .ue_id = stored.at("ueId").get<std::string>(),
                 .expires = std::nullopt,
                 .content = stored.at("content"),
                 .context = stored.at("context")};
    if (stored.contains("expires")) {
        out.expires =
            Clock::time_point(std::chrono::milliseconds(stored.at("expires").get<std::int64_t>()));
    }
    return out;
}

Moves::Moves(ue_tracking::Resources& phones,
             ue_tracking::Resources& servers,
             const sbi_core::http2::TlsConfig& tls)
    : phones_(phones), servers_(servers), client_(tls) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void Moves::later(std::function<void()> work) {
    if (!worker_.try_post(std::move(work))) {
        spdlog::warn("ees: too many moves of applications at once, one is not told");
    }
}

void Moves::tell_phone(PhoneNews news) {
    later([this, news = std::move(news)] {
        for (const auto& [id, stored] : phones_.all()) {
            auto listener = listener_of(stored);
            if ((listener.expires.has_value() && *listener.expires <= Clock::now()) ||
                !wants(stored, news)) {
                continue;
            }
            auto body = news.content;
            body["subId"] = id;
            body["easId"] = news.eas_id;
            body["eventId"] = news.event;
            if (!news.ac_id.empty()) {
                body["acId"] = news.ac_id;
            }
            if (std::string_view(news.event) == "ACR_COMPLETE" && !listener.context.empty()) {
                body.update(listener.context);
                listener.context = json::object();
                phones_.replace(id, to_json(listener));
            }
            send(listener.content.at("notificationDestination").get<std::string>(), body);
        }
    });
}

void Moves::tell_server(const std::string& owner, const std::string& eas_id, const json& report) {
    later([this, owner, eas_id, report] {
        for (const auto& [id, stored] : servers_.all()) {
            const auto& content = stored.at("content");
            if (stored.at("owner") != owner || content.at("easId") != eas_id ||
                std::ranges::none_of(content.at("eventSubscs"), [&](const json& one) {
                    return one.at("event") == report.at("event");
                })) {
                continue;
            }
            send(content.at("notificationDestination").get<std::string>(),
                 {{"subpId", id}, {"eventReports", {report}}});
        }
    });
}

void Moves::context_moved(const std::string& ue_id, const std::optional<json>& answer) {
    // "eecCtxtReloc" is there when it was tried, and "implReg" in it when it was done.
    json context{{"eecCtxtReloc", json::object()}};
    if (answer.has_value() && answer->contains("implReg")) {
        context["eecCtxtReloc"]["implReg"] = answer->at("implReg");
    }
    if (answer.has_value() && answer->contains("selAcrScenariosList")) {
        context["acrScenarioList"] = answer->at("selAcrScenariosList");
    }
    for (const auto& [id, stored] : phones_.all()) {
        if (auto listener = listener_of(stored); listener.ue_id == ue_id) {
            listener.context = context;
            phones_.replace(id, to_json(listener));
        }
    }
}

void Moves::expire() {
    for (const auto& [id, stored] : phones_.all()) {
        const auto listener = listener_of(stored);
        if (listener.expires.has_value() && *listener.expires <= Clock::now()) {
            phones_.remove(id);
        }
    }
}

void Moves::send(const std::string& uri, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = uri;
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ees: news of a move were not taken: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    }
}

} // namespace ees
