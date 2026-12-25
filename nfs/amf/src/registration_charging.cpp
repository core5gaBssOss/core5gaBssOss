#include "registration_charging.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <fmt/format.h>
#include <regex>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

namespace amf {

using nlohmann::json;

namespace {

bool is_url(const std::string& value) {
    return value.starts_with("https://") || value.starts_with("http://");
}

} // namespace

tl::expected<RegistrationChargingSettings, std::string>
parse_registration_charging(const json& setting) {
    RegistrationChargingSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    static const std::set<std::string> kKnown{"enabled",
                                              "chf_base_url",
                                              "home_chf_base_urls",
                                              "charge",
                                              "timeout_ms",
                                              "retry_interval_ms",
                                              "workers",
                                              "max_queued"};
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    try {
        out.enabled = setting.value("enabled", false);
        out.chf_base_url = setting.value("chf_base_url", "");
        out.home_chf_base_urls =
            setting.value("home_chf_base_urls", std::map<std::string, std::string>{});
        const auto positive = [&](const char* name, std::int64_t fallback) {
            const auto value = setting.value(name, fallback);
            if (value < 1) {
                throw std::invalid_argument(std::string(name) + " must be at least 1");
            }
            return value;
        };
        out.sending.timeout =
            std::chrono::milliseconds(positive("timeout_ms", out.sending.timeout.count()));
        out.sending.retry_interval = std::chrono::milliseconds(
            positive("retry_interval_ms", out.sending.retry_interval.count()));
        out.sending.workers = static_cast<std::size_t>(positive("workers", 2));
        out.sending.max_queued = static_cast<std::size_t>(positive("max_queued", 10000));
        if (setting.contains("charge")) {
            const auto known = std::exchange(out.charge, {});
            for (const auto& type : setting.at("charge")) {
                if (!known.contains(type.get<std::string>())) {
                    return tl::unexpected("charge: unknown value " + type.dump());
                }
                out.charge.insert(type.get<std::string>());
            }
        }
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.enabled && !is_url(out.chf_base_url)) {
        return tl::unexpected("chf_base_url is needed");
    }
    static const std::regex kPlmn("[0-9]{3}-[0-9]{2,3}");
    for (const auto& [plmn, url] : out.home_chf_base_urls) {
        if (!std::regex_match(plmn, kPlmn) || !is_url(url)) {
            return tl::unexpected("home_chf_base_urls: \"" + plmn +
                                  "\" must be <mcc>-<mnc> with the URL of a CHF");
        }
    }
    return out;
}

bool imsi_is_of(std::string_view supi, std::string_view mcc, std::string_view mnc) {
    constexpr std::string_view kImsi = "imsi-";
    if (!supi.starts_with(kImsi)) {
        return false;
    }
    const auto digits = supi.substr(kImsi.size());
    return digits.starts_with(mcc) && digits.substr(mcc.size()).starts_with(mnc);
}

json gnb_node_id(std::string_view mcc,
                 std::string_view mnc,
                 const std::vector<std::uint8_t>& bits,
                 std::size_t bit_length) {
    std::uint64_t value = 0;
    for (const auto octet : bits) {
        value = (value << 8) | octet;
    }
    if (bits.size() * 8 > bit_length) {
        value >>= bits.size() * 8 - bit_length;
    }
    return {{"plmnId", {{"mcc", mcc}, {"mnc", mnc}}},
            {"gNbId",
             {{"bitLength", bit_length},
              {"gNBValue", fmt::format("{:0{}x}", value, (bit_length + 3) / 4)}}}};
}

json charging_request(const RegistrationEvent& event, const AmfIdentity& amf, Roamer roamer) {
    json user = json::object();
    if (event.pei) {
        user["servedPEI"] = *event.pei;
    }
    if (roamer != Roamer::No) {
        user["roamerInOut"] = roamer == Roamer::In ? "IN_BOUND" : "OUT_BOUND";
    }
    json info{{"registrationMessagetype", event.message_type},
              {"amfUeNgapId", event.amf_ue_ngap_id},
              {"ranUeNgapId", event.ran_ue_ngap_id}};
    if (!user.empty()) {
        info["userInformation"] = user;
    }
    if (event.location) {
        info["userLocationinfo"] = *event.location;
    }
    if (!event.rat_type.empty()) {
        info["rATType"] = event.rat_type;
    }
    if (event.sms_allowed) {
        info["smsIndication"] = *event.sms_allowed ? "SMS_SUPPORTED" : "SMS_NOT_SUPPORTED";
    }
    if (!event.requested_nssai.empty()) {
        info["requestedNSSAI"] = event.requested_nssai;
    }
    if (!event.allowed_nssai.empty()) {
        info["allowedNSSAI"] = event.allowed_nssai;
    }
    if (!event.ran_node_id.is_null()) {
        info["ranNodeId"] = event.ran_node_id;
    }
    // TS 23.003 2.10.1: 8 bits region, 10 bits set, 6 bits pointer.
    const auto amf_id = (static_cast<std::uint32_t>(amf.region_id) << 16) |
                        (static_cast<std::uint32_t>(amf.set_id & 0x3FF) << 6) |
                        (amf.pointer & 0x3FU);
    const json body{{"subscriberIdentifier", event.supi},
                    {"nfConsumerIdentification",
                     {{"nodeFunctionality", "AMF"},
                      {"nFName", amf.instance_id},
                      {"nFPLMNID", {{"mcc", amf.mcc}, {"mnc", amf.mnc}}}}},
                    {"invocationTimeStamp", sbi_core::format_rfc3339(event.at)},
                    {"invocationSequenceNumber", 1},
                    {"oneTimeEvent", true},
                    {"oneTimeEventType", "PEC"},
                    {"aMFId", fmt::format("{:06x}", amf_id)},
                    {"registrationChargingInformation", info}};
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

std::vector<ChargingTarget> charging_targets(const RegistrationChargingSettings& settings,
                                             const AmfIdentity& amf,
                                             std::string_view supi) {
    // A SUPI that is no IMSI does not name a PLMN: taken as a subscriber of this network.
    if (!supi.starts_with("imsi-") || imsi_is_of(supi, amf.mcc, amf.mnc)) {
        return {{settings.chf_base_url, Roamer::No}};
    }
    std::vector<ChargingTarget> out{{settings.chf_base_url, Roamer::In}};
    // "001-01" also begins a "001-012": the longer MNC is the closer match.
    const std::string* home = nullptr;
    std::size_t longest = 0;
    for (const auto& [plmn, url] : settings.home_chf_base_urls) {
        const std::string_view name = plmn;
        if (plmn.size() > longest && imsi_is_of(supi, name.substr(0, 3), name.substr(4))) {
            home = &url;
            longest = plmn.size();
        }
    }
    if (home != nullptr) {
        out.push_back({*home, Roamer::Out});
    }
    return out;
}

RegistrationCharging::RegistrationCharging(RegistrationChargingSettings settings,
                                           AmfIdentity amf,
                                           const std::string& nrf_base,
                                           sbi_core::http2::TlsConfig tls)
    : settings_(std::move(settings)), amf_(std::move(amf)),
      events_(settings_.sending, "amf", amf_.instance_id, nrf_base, std::move(tls)) {}

void RegistrationCharging::report(const RegistrationEvent& event) {
    if (event.supi.empty() || !settings_.charge.contains(event.message_type)) {
        return;
    }
    for (const auto& target : charging_targets(settings_, amf_, event.supi)) {
        try {
            events_.report({.chf_base_url = target.chf_base_url,
                            .body = charging_request(event, amf_, target.roamer).dump(),
                            .idempotency_key = sbi_core::generate_uuid_v4(),
                            .what = event.message_type + " of " + event.supi});
        } catch (const json::exception& e) {
            spdlog::error(
                "amf: {} of {} not charged: {}", event.message_type, event.supi, e.what());
        }
    }
}

} // namespace amf
