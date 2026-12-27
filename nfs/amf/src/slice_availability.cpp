#include "slice_availability.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <fmt/format.h>
#include <map>
#include <utility>

#include "slice_admission.hpp"

namespace amf {

using nlohmann::json;

namespace {

constexpr std::chrono::seconds kRetry{5};
constexpr std::chrono::milliseconds kTimeout{3000};

} // namespace

tl::expected<NssfSlicesSettings, std::string> parse_nssf_slices(const json& setting) {
    NssfSlicesSettings out;
    if (!setting.is_object()) {
        return tl::make_unexpected("must be an object");
    }
    for (const auto& [key, value] : setting.items()) {
        if (key == "report_availability" && value.is_boolean()) {
            out.report_availability = value.get<bool>();
        } else if (key == "ask_at_registration" && value.is_boolean()) {
            out.ask_at_registration = value.get<bool>();
        } else if (key == "refresh_seconds" && value.is_number_integer() &&
                   value.get<std::int64_t>() >= 5 && value.get<std::int64_t>() <= 86400) {
            out.refresh = std::chrono::seconds(value.get<std::int64_t>());
        } else {
            return tl::make_unexpected("bad \"" + key + "\"");
        }
    }
    return out;
}

std::string amf_set_name(std::string_view mcc,
                         std::string_view mnc,
                         std::uint8_t region_id,
                         std::uint16_t set_id) {
    return fmt::format("{}-{}-{:02x}-{:03x}", mcc, mnc, region_id, set_id);
}

std::optional<json> availability_info(const std::vector<json>& areas,
                                      const Nssai& supported,
                                      const std::string& amf_set) {
    std::map<std::string, std::pair<json, Nssai>> found; // in a fixed order: equal means unchanged
    for (const auto& area : areas) {
        const auto& tai = area.at("tai");
        auto& [name, slices] = found[tai.dump()];
        name = tai;
        for (const auto& slice : nssai_from_json(area.at("slices"))) {
            if (std::ranges::find(supported, slice) != supported.end() &&
                std::ranges::find(slices, slice) == slices.end()) {
                slices.push_back(slice);
            }
        }
    }
    auto data = json::array();
    for (const auto& [key, area] : found) {
        auto slices = json::array();
        for (const auto& slice : supported) { // the order of the setting
            if (std::ranges::find(area.second, slice) != area.second.end()) {
                slices.push_back(to_json(slice));
            }
        }
        if (!slices.empty()) {
            data.push_back({{"tai", area.first}, {"supportedSnssaiList", std::move(slices)}});
        }
    }
    if (data.empty()) {
        return std::nullopt;
    }
    return json{{"supportedNssaiAvailabilityData", std::move(data)}, {"amfSetId", amf_set}};
}

SliceAvailability::SliceAvailability(const std::string& nssf_base,
                                     const std::string& amf_instance_id,
                                     std::chrono::seconds refresh,
                                     Info info,
                                     sbi_core::http2::TlsConfig tls)
    : url_(nssf_base + "/nnssf-nssaiavailability/v1/nssai-availability/" + amf_instance_id),
      refresh_(refresh), info_(std::move(info)), client_(std::move(tls)),
      thread_([this](const std::stop_token& stop) { run(stop); }) {}

void SliceAvailability::changed() {
    {
        const std::lock_guard lock(mutex_);
        changed_ = true;
    }
    wake_.notify_all();
}

void SliceAvailability::run(const std::stop_token& stop) {
    std::chrono::seconds wait = refresh_;
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, stop, wait, [this] { return changed_; });
            changed_ = false;
        }
        if (stop.stop_requested()) {
            break;
        }
        const auto info = info_();
        wait = !info.has_value() && !reported_ ? refresh_ : report(info) ? refresh_ : kRetry;
    }
    if (reported_) {
        report(std::nullopt);
    }
}

// PUT, or DELETE of the report when nothing is left.
bool SliceAvailability::report(const std::optional<json>& info) {
    sbi_core::http2::ClientRequest req; // the token is added by the process-wide source (ADR-0499)
    req.method = info.has_value() ? "PUT" : "DELETE";
    req.url = url_;
    req.timeout = kTimeout;
    if (info.has_value()) {
        req.headers.emplace("content-type", "application/json");
        req.body = info->dump();
    }
    const auto resp = client_.send(req);
    const auto status = resp.has_value() ? resp->status : 0;
    if (info.has_value() ? status != 200 && status != 204 : status != 204 && status != 404) {
        spdlog::warn("amf: the NSSF did not take the slices per tracking area ({}): {}",
                     req.method,
                     resp.has_value() ? std::to_string(status) + " " + resp->body : resp.error());
        return false;
    }
    if (reported_ != info.has_value()) {
        spdlog::info("amf: slices per tracking area {} the NSSF",
                     info.has_value() ? "reported to" : "withdrawn from");
    }
    if (status == 204 && info.has_value()) {
        spdlog::warn("amf: the NSSF authorized none of the slices reported to it");
    }
    reported_ = info.has_value();
    return true;
}

} // namespace amf
