#include "gateway.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

#include "TS29538_MSGG_L3GDelivery_grp.hpp"

namespace msggw {

using nlohmann::json;
using Type = sbi_gen::AddressType;
using Outcome = sbi_gen::ReportDeliveryStatus;

namespace {

bool is_https(const std::string& url) {
    return url.starts_with("https://") && url.size() > 8;
}
bool is_number(const std::string& text) {
    return !text.empty() && text.size() <= 15 &&
           std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}
std::pair<std::string, std::string> split(const std::string& service_id) {
    const auto at = service_id.rfind('@');
    return at == std::string::npos ? std::pair(service_id, std::string{})
                                   : std::pair(service_id.substr(0, at), service_id.substr(at + 1));
}
std::string address_of(const json& body, const char* which) {
    return body.contains(which) ? body.at(which).at("addr").get<std::string>() : std::string{};
}
tl::unexpected<Refusal> no(int status, std::string why, std::string where = "") {
    return tl::unexpected(Refusal{status, std::move(why), std::move(where)});
}
// 4xx of a peer means that it will never take this; anything else, that it may later.
Done taken(const std::optional<Answer>& answer, const std::string& who) {
    if (!answer) {
        return no(504, who + " does not answer");
    }
    if (answer->status >= 200 && answer->status < 300) {
        return {};
    }
    const bool never = answer->status >= 400 && answer->status < 500 && answer->status != 429;
    return no(never ? 400 : 503, who + " answers " + std::to_string(answer->status));
}

// To the MSGin5G server, which says in a 200 whether it could deliver.
Done to_server(const Peers& peers, const std::string& what, const json& body) {
    const auto answer = peers.ask(peers.server_base + "/msgs-msgdelivery/v1/" + what, body);
    if (auto done = taken(answer, "the MSGin5G server"); !done) {
        return done;
    }
    if (answer->body.is_object() &&
        answer->body.value("status", "") == sbi_gen::DeliveryStatus_MSGS_MSGDelivery::DELY_FAILED) {
        return no(404, answer->body.value("failureCause", "not delivered"));
    }
    return {};
}

const Platform* platform_of(const Settings& settings, const std::string& service_id) {
    const auto it = settings.platforms.find(split(service_id).second);
    return it == settings.platforms.end() ? nullptr : &it->second;
}

// A device speaks through its platform only.
tl::expected<json, Refusal> sender_of(const Settings& settings,
                                      const std::function<bool(const std::string&)>& caller_is,
                                      const json& message) {
    const auto from = message.at("from").get<std::string>();
    const auto* platform = platform_of(settings, from);
    if (platform == nullptr || !caller_is(platform->caller)) {
        return no(403, "this caller may not send for this device");
    }
    return json{{"addrType", Type::UE}, {"addr", from}};
}

json recipient_of(const json& message) {
    return {{"addrType", message.value("to_type", Type::AS)}, {"addr", message.at("to")}};
}

} // namespace

tl::expected<Settings, std::string> parse_settings(const json& config) {
    Settings out;
    try {
        out.sms_domain = config.at("sms_domain").get<std::string>();
        for (const auto& one : config.at("application_numbers")) {
            const auto id = one.at("as_svc_id").get<std::string>();
            const auto number = one.at("number").get<std::string>();
            if (id.empty() || !is_number(number) || !out.numbers.emplace(id, number).second ||
                std::ranges::count(out.numbers, number, [](const auto& n) { return n.second; }) >
                    1) {
                return tl::unexpected("application_numbers: each application has one number of "
                                      "its own, digits only");
            }
        }
        for (const auto& one : config.at("device_platforms")) {
            const auto domain = one.at("domain").get<std::string>();
            Platform platform{.url = one.at("url").get<std::string>(),
                              .caller = one.at("caller").get<std::string>(),
                              .reports = one.at("reports").get<bool>()};
            if (domain.empty() || domain == out.sms_domain || !is_https(platform.url) ||
                platform.caller.empty() ||
                !out.platforms.emplace(domain, std::move(platform)).second) {
                return tl::unexpected("device_platforms: each needs a domain of its own, an https "
                                      "url and a caller");
            }
        }
        for (const auto& one : config.at("broadcast_areas")) {
            const auto id = one.at("area_id").get<std::string>();
            if (id.empty() || one.at("tracking_areas").empty() ||
                one.at("on_air_seconds").get<std::int64_t>() < 1 ||
                !out.areas.emplace(id, one).second) {
                return tl::unexpected("broadcast_areas: each needs an area_id of its own, "
                                      "tracking_areas and on_air_seconds");
            }
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

json report_on(const json& message, const std::string& why_not) {
    json out{{"oriAddr", message.at("destAddr")},
             {"destAddr", message.at("oriAddr")},
             {"msgId", message.at("msgId")},
             {"delivSt", why_not.empty() ? Outcome::REPT_DELY_SUCCESS : Outcome::REPT_DELY_FAILED}};
    if (!why_not.empty()) {
        out["failureCause"] = why_not;
    }
    return out;
}

tl::expected<std::string, Refusal>
send_sms(const Settings& settings, const Peers& peers, const json& body) {
    const auto [phone, domain] = split(address_of(body, "destAddr"));
    if (domain != settings.sms_domain || !is_number(phone)) {
        return no(404, "there is no such phone", "/destAddr");
    }
    const auto number = settings.numbers.find(address_of(body, "oriAddr"));
    if (number == settings.numbers.end()) {
        return no(403, "the sender has no number for SMS", "/oriAddr");
    }
    const auto answer = peers.ask(peers.smsc_base + "/smsc-admin/v1/messages",
                                  {{"gpsi", "msisdn-" + phone},
                                   {"from", number->second},
                                   {"text", body.value("payload", "")}});
    if (const auto done = taken(answer, "the SMS centre"); !done) {
        return tl::unexpected(done.error());
    }
    return answer->body.is_object() ? answer->body.value("id", "") : std::string{};
}

Done send_to_device(const Settings& settings, const Peers& peers, const json& body) {
    const auto to = address_of(body, "destAddr");
    const auto* platform = platform_of(settings, to);
    if (platform == nullptr) {
        return no(404, "no platform knows this device", "/destAddr");
    }
    json message{{"to", to},
                 {"from", address_of(body, "oriAddr")},
                 {"from_type", body.at("oriAddr").at("addrType")},
                 {"id", body.at("msgId")},
                 {"payload", body.value("payload", "")},
                 {"report", body.value("delivStReqInd", false)}};
    if (body.contains("appId")) {
        message["application"] = body.at("appId");
    }
    if (body.value("segInd", false) && body.contains("segParams")) {
        message["segment"] = body.at("segParams");
    }
    return taken(peers.ask(platform->url, message), "the platform of the device");
}

Done report_to_device(const Settings& settings, const Peers& peers, const json& body) {
    const auto to = address_of(body, "destAddr");
    const auto* platform = platform_of(settings, to);
    if (platform == nullptr) {
        return no(404, "no platform knows this device", "/destAddr");
    }
    json report{{"to", to},
                {"from", address_of(body, "oriAddr")},
                {"from_type", body.at("oriAddr").at("addrType")},
                {"id", body.at("msgId")},
                {"delivered", body.at("delivSt") == Outcome::REPT_DELY_SUCCESS}};
    if (body.contains("failureCause")) {
        report["why"] = body.at("failureCause");
    }
    return taken(peers.ask(platform->url, report), "the platform of the device");
}

Done send_broadcast(const Settings& settings,
                    const Peers& peers,
                    const json& body,
                    Clock::time_point now) {
    const auto area = settings.areas.find(address_of(body, "destAddr"));
    if (area == settings.areas.end()) {
        return no(404, "there is no such broadcast area", "/destAddr");
    }
    json areas = json::array();
    for (const auto& one : area->second.at("tracking_areas")) {
        areas.push_back(
            {{"plmnId", {{"mcc", one.at("mcc")}, {"mnc", one.at("mnc")}}}, {"tac", one.at("tac")}});
    }
    // docs/operations/public-warnings.md
    return taken(
        peers.ask(peers.broadcast_base + "/cbcf/v1/warnings",
                  {{"messageIdentifier", area->second.at("message_identifier")},
                   {"text", body.value("payload", "")},
                   {"area", {{"trackingAreas", areas}}},
                   {"endsAt",
                    sbi_core::format_rfc3339(
                        now + std::chrono::seconds(
                                  area->second.at("on_air_seconds").get<std::int64_t>()))}}),
        "the cell broadcast centre");
}

Done sms_from_phone(const Settings& settings, const Peers& peers, const json& sms) {
    const auto number = sms.at("number").get<std::string>();
    const auto application =
        std::ranges::find(settings.numbers, number, [](const auto& one) { return one.second; });
    const auto gpsi = sms.at("from").get<std::string>();
    constexpr std::string_view kMsisdn = "msisdn-";
    if (application == settings.numbers.end() || !gpsi.starts_with(kMsisdn)) {
        return no(404, "no application has this number", "/number");
    }
    return to_server(peers,
                     "deliver-ue-message",
                     {{"oriAddr",
                       {{"addrType", Type::UE},
                        {"addr", gpsi.substr(kMsisdn.size()) + "@" + settings.sms_domain}}},
                      {"destAddr", {{"addrType", Type::AS}, {"addr", application->first}}},
                      {"msgId", sbi_core::generate_uuid_v4()},
                      {"payload", sms.at("text")},
                      {"stoAndFwInd", true}});
}

Done message_from_device(const Settings& settings,
                         const Peers& peers,
                         const std::function<bool(const std::string&)>& caller_is,
                         const json& message) {
    const auto sender = sender_of(settings, caller_is, message);
    if (!sender) {
        return tl::unexpected(sender.error());
    }
    return to_server(peers,
                     "deliver-ue-message",
                     {{"oriAddr", *sender},
                      {"destAddr", recipient_of(message)},
                      {"msgId", message.at("id").get<std::string>()},
                      {"payload", message.at("payload").get<std::string>()},
                      {"delivStReqInd", message.value("report", false)},
                      {"stoAndFwInd", message.value("keep", true)}});
}

Done report_from_device(const Settings& settings,
                        const Peers& peers,
                        const std::function<bool(const std::string&)>& caller_is,
                        const json& report) {
    const auto sender = sender_of(settings, caller_is, report);
    if (!sender) {
        return tl::unexpected(sender.error());
    }
    const bool delivered = report.at("delivered").get<bool>();
    return to_server(peers,
                     "deliver-report",
                     report_on({{"destAddr", *sender},
                                {"oriAddr", recipient_of(report)},
                                {"msgId", report.at("id").get<std::string>()}},
                               delivered ? "" : report.value("why", "the device says no more")));
}

Reports::Reports(nf_config::StateMap& state,
                 std::size_t most,
                 std::chrono::seconds every,
                 std::chrono::seconds longest,
                 Peers peers)
    : all_(state, most), every_(every), longest_(longest), peers_(std::move(peers)),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

bool Reports::add(json entry) {
    entry["until"] = Clock::to_time_t(Clock::now() + longest_);
    if (!all_.add(std::move(entry))) {
        spdlog::warn("msggw: too many reports wait, one is lost");
        return false;
    }
    {
        const std::scoped_lock lock(mutex_);
        news_ = true;
    }
    wake_.notify_one();
    return true;
}

bool Reports::expect_sms(const std::string& sms_id, const json& message) {
    return add({{"sms", sms_id},
                {"message",
                 {{"oriAddr", message.at("oriAddr")},
                  {"destAddr", message.at("destAddr")},
                  {"msgId", message.at("msgId")}}}});
}

bool Reports::send(const json& report) {
    return add({{"report", report}});
}

bool Reports::deliver(const json& report) const {
    const auto answer =
        peers_.ask(peers_.server_base + "/msgs-msgdelivery/v1/deliver-report", report);
    return answer && answer->status < 500; // what the server refuses it will always refuse
}

bool Reports::settle(json& entry) const {
    if (!entry.contains("report")) {
        const auto answer = peers_.ask(peers_.smsc_base + "/smsc-admin/v1/messages/" +
                                           entry.at("sms").get<std::string>(),
                                       nullptr);
        std::string state = answer && answer->status == 200 && answer->body.is_object()
                                ? answer->body.value("state", "")
                                : std::string{};
        if (answer && answer->status == 404) {
            state = "forgotten";
        }
        if (state.empty() || state == "pending" || state == "sending") {
            return false;
        }
        entry["report"] =
            report_on(entry.at("message"), state == "delivered" ? "" : "the SMS is " + state);
    }
    return deliver(entry.at("report"));
}

void Reports::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        for (auto& [id, entry] : all_.all()) {
            if (stop.stop_requested()) {
                return;
            }
            if (settle(entry) ||
                Clock::from_time_t(entry.at("until").get<std::time_t>()) < Clock::now()) {
                all_.remove(id);
            } else {
                all_.replace(id, entry);
            }
        }
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, stop, every_, [this] { return news_; });
        news_ = false;
    }
}

} // namespace msggw
