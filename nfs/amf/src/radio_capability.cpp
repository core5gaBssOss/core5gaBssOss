#include "radio_capability.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nrf_heartbeat.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace amf {

using nlohmann::json;
namespace radio_id = tbcd_core::radio_capability_id;

namespace {

constexpr const char* kEntries = "/nucmf-uecm/v1/dic-entries";
constexpr const char* kSubscriptions = "/nucmf-uecm/v1/subscriptions";
constexpr const char* kNgap = "application/vnd.3gpp.ngap";

std::vector<std::uint8_t> hex(const json& from, const char* name) {
    return aka_crypto::from_hex(from.value(name, "")).value_or(std::vector<std::uint8_t>{});
}

std::string text(const json& from, const char* name) {
    const auto it = from.find(name);
    return it != from.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::string in_query(const std::string& base64) {
    std::string out;
    for (const char c : base64) {
        out += c == '+' ? "%2B" : c == '/' ? "%2F" : c == '=' ? "%3D" : std::string(1, c);
    }
    return out;
}

} // namespace

json to_json(const UeRadio& radio) {
    return {{"capability", aka_crypto::to_hex(radio.capability.all)},
            {"forPaging", aka_crypto::to_hex(radio.capability.for_paging)},
            {"racs", radio.racs},
            {"id", radio.id},
            {"idTold", radio.id_told}};
}

UeRadio radio_from_json(const json& stored) {
    if (!stored.is_object()) {
        return {};
    }
    return {.capability = {hex(stored, "capability"), hex(stored, "forPaging")},
            .racs = stored.value("racs", false),
            .id = stored.value("id", ""),
            .id_told = stored.value("idTold", false)};
}

tl::expected<RadioCapabilitySettings, std::string> parse_radio_capability_ids(const json& setting) {
    RadioCapabilitySettings out;
    try {
        out.enabled = setting.value("enabled", false);
        out.id_to_gnb = setting.value("id_to_gnb", false);
        const auto timeout = setting.value("timeout_ms", 2000);
        const auto most = setting.value("max_cached", 10000);
        if (timeout < 1 || timeout > 60000 || most < 1) {
            return tl::make_unexpected("timeout_ms must be 1 to 60000 and max_cached at least 1");
        }
        out.timeout = std::chrono::milliseconds(timeout);
        out.most = static_cast<std::size_t>(most);
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

RadioCapabilities::RadioCapabilities(RadioCapabilitySettings settings,
                                     std::string ucmf_base,
                                     const std::string& nrf_base,
                                     const std::string& amf_instance_id,
                                     std::string notification_uri,
                                     sbi_core::http2::TlsConfig tls)
    : settings_(settings), ucmf_base_(std::move(ucmf_base)),
      notification_uri_(std::move(notification_uri)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id, "nucmf-uecm", "UCMF") {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
    subscriber_ = std::jthread([this](const std::stop_token& stop) { keep_subscribed(stop); });
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
RadioCapabilities::ask(sbi_core::http2::ClientRequest request) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        return tl::make_unexpected("no token: " + token.error());
    }
    request.headers.emplace("authorization", "Bearer " + *token);
    auto resp = client_.send(request);
    if (!resp.has_value()) {
        return tl::make_unexpected(resp.error());
    }
    return *resp;
}

void RadioCapabilities::remember(const std::string& id, const RadioCapability& capability) {
    const std::lock_guard lock(mutex_);
    if (known_.size() >= settings_.most) {
        known_.erase(known_.begin());
    }
    known_[id] = capability;
}

bool RadioCapabilities::manufacturers_only(const std::string& tac) {
    const std::lock_guard lock(mutex_);
    return manufacturer_tacs_.contains(tac);
}

RadioCapabilities::Resolved RadioCapabilities::resolve(const std::string& id) {
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = known_.find(id); it != known_.end()) {
            return {Known::Yes, it->second};
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = ucmf_base_ + kEntries + "?" +
              (radio_id::by_network(id) ? "plmnAssiUeRadioCapId=" : "manAssiUeRadioCapId=") +
              in_query(aka_crypto::eap::base64_encode(radio_id::element(id))) + "&rac-format=5GS";
    const auto resp = ask(std::move(req));
    if (resp.has_value() && resp->status == 404) {
        // Both causes say it: NO_DICTIONARY_ENTRY_FOUND and OUT_DATED_VERSION_ID_IN_RAC_ID. A 404
        // of something else in between does not.
        const auto problem = json::parse(resp->body, nullptr, false);
        const auto cause = problem.is_object() ? text(problem, "cause") : std::string{};
        if (cause == "NO_DICTIONARY_ENTRY_FOUND" || cause == "OUT_DATED_VERSION_ID_IN_RAC_ID") {
            return {Known::No, {}};
        }
    }
    const auto type = resp.has_value() ? resp->headers.find("content-type")
                                       : sbi_core::http2::ClientResponse{}.headers.end();
    if (!resp.has_value() || resp->status != 200 || type == resp->headers.end()) {
        spdlog::warn("amf: the UCMF does not say what {} is: {}",
                     id,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return {};
    }
    const auto parts = sbi_core::multipart::parse(type->second, resp->body);
    const auto data = parts.has_value() && !parts->empty()
                          ? json::parse(parts->front().body, nullptr, false)
                          : json();
    const auto part = [&](const char* attribute) -> std::vector<std::uint8_t> {
        if (!data.is_object() || !data.contains(attribute) || !data.at(attribute).is_object()) {
            return {};
        }
        const auto wanted = text(data.at(attribute), "contentId");
        for (const auto& p : *parts) {
            if (p.content_id == wanted) {
                return {p.body.begin(), p.body.end()};
            }
        }
        return {};
    };
    Resolved out{Known::Yes, {part("ueRadioCapability5GS"), part("ueRadioCap5GSForPaging")}};
    if (out.capability.all.empty()) {
        spdlog::warn("amf: the UCMF's entry for {} has no radio capabilities for 5GS", id);
        return {};
    }
    remember(id, out.capability);
    return out;
}

std::string RadioCapabilities::assign(const std::string& tac, const RadioCapability& capability) {
    json data{{"typeAllocationCode", tac}};
    std::vector<sbi_core::multipart::Part> parts(1);
    const auto add = [&](const char* attribute, const std::vector<std::uint8_t>& octets) {
        if (!octets.empty()) {
            data[attribute] = {{"contentId", attribute}};
            parts.push_back({kNgap, attribute, std::string(octets.begin(), octets.end())});
        }
    };
    add("ueRadioCapability5GS", capability.all);
    add("ueRadioCap5GSForPaging", capability.for_paging);
    parts.front() = {"application/json", std::nullopt, data.dump()};
    const auto body = sbi_core::multipart::encode(parts);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = ucmf_base_ + kEntries;
    req.headers.emplace("content-type", body.content_type_header);
    req.body = body.body;
    const auto resp = ask(std::move(req));
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("amf: the UCMF gives no ID to the model {}: {}",
                     tac,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return {};
    }
    const auto answer = json::parse(resp->body, nullptr, false);
    const auto ie = aka_crypto::eap::base64_decode(
        answer.is_object() ? text(answer, "plmnAssiUeRadioCapId") : std::string{});
    const auto id = ie.has_value() ? radio_id::from_element(*ie) : std::nullopt;
    if (!id.has_value() || !radio_id::by_network(*id)) {
        spdlog::error("amf: an answer of the UCMF without a UE Radio Capability ID");
        return {};
    }
    remember(*id, capability);
    return *id;
}

bool RadioCapabilities::notified(const json& notification) {
    if (!notification.is_object() || !notification.contains("dicEntryId") ||
        text(notification, "eventType").empty()) {
        return false;
    }
    const auto event = text(notification, "eventType");
    const std::lock_guard lock(mutex_);
    if (event == "NEW_VERSION_ID_OF_PLMN_ASSIGNED_IDs") {
        std::erase_if(known_, [](const auto& k) { return radio_id::by_network(k.first); });
    } else if (event == "DELETION_OF_PLMN_ASSIGNED_IDS") {
        const auto list = notification.value("manAssOpRequestlist", json::object());
        if (list.contains("typeAllocationCode")) { // the complete list, Table 6.1.6.2.9-1
            manufacturer_tacs_.clear();
            for (const auto& tac : list.at("typeAllocationCode")) {
                if (tac.is_string()) {
                    manufacturer_tacs_.insert(tac.get<std::string>());
                }
            }
        }
        for (const auto& id : list.value("plmnAssiUeRadioCapId", json::array())) {
            const auto ie = id.is_string() ? aka_crypto::eap::base64_decode(id.get<std::string>())
                                           : std::nullopt;
            if (const auto digits = ie.has_value() ? radio_id::from_element(*ie) : std::nullopt) {
                known_.erase(*digits);
            }
        }
    } else { // an AF may have changed what a manufacturer's ID stands for
        std::erase_if(known_, [](const auto& k) { return !radio_id::by_network(k.first); });
    }
    return true;
}

// How long until the next time.
std::chrono::seconds RadioCapabilities::subscribe() {
    constexpr std::chrono::seconds kAgain{2}, kDay{86400};
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = ucmf_base_ + kSubscriptions;
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"ucmfNotificationUri", notification_uri_}}.dump();
    const auto resp = ask(std::move(req));
    if (!resp.has_value() || resp->status != 201) {
        const auto why = resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error();
        if (std::exchange(no_subscription_, why) != why) { // not every two seconds
            spdlog::warn("amf: no subscription at the UCMF, it is tried again: {}", why);
        }
        return kAgain;
    }
    no_subscription_.clear();
    if (const auto location = resp->headers.find("location"); location != resp->headers.end()) {
        subscription_uri_ =
            location->second.starts_with("/") ? ucmf_base_ + location->second : location->second;
    }
    const auto answer = json::parse(resp->body, nullptr, false);
    const auto expires = answer.is_object()
                             ? sbi_core::parse_rfc3339(text(answer, "confirmedExpires"))
                             : std::nullopt;
    if (!expires.has_value()) {
        return kDay;
    }
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(
        *expires - std::chrono::system_clock::now());
    return std::clamp(left * 9 / 10, std::chrono::seconds(1), kDay);
}

void RadioCapabilities::keep_subscribed(const std::stop_token& stop) {
    const auto unsubscribe = [this](const std::string& uri) {
        if (!uri.empty()) {
            sbi_core::http2::ClientRequest req;
            req.method = "DELETE";
            req.url = uri;
            static_cast<void>(ask(std::move(req)));
        }
    };
    // The new one first, so that no notification is missed.
    std::chrono::seconds wait{0};
    while (sbi_core::nrf::sleep_unless_stopped(stop, wait)) {
        const auto old = subscription_uri_;
        wait = subscribe();
        if (subscription_uri_ != old) {
            unsubscribe(old);
        }
    }
    unsubscribe(subscription_uri_);
}

} // namespace amf
