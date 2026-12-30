#include "uuaa.hpp"

#include <algorithm>

#include "aka_crypto/eap_aka_prime.hpp"
#include "slice_admission.hpp"

namespace amf {

using nlohmann::json;

tl::expected<UuaaSettings, std::string> parse_uuaa(const json& setting) {
    UuaaSettings out;
    try {
        out.enabled = setting.value("enabled", false);
        const auto on_failure = setting.value("on_failure", std::string("keep_registered"));
        if (on_failure != "keep_registered" && on_failure != "deregister") {
            throw std::invalid_argument("on_failure must be \"keep_registered\" or \"deregister\"");
        }
        out.deregister_on_failure = on_failure == "deregister";
        const auto in_range = [&](const char* name, std::int64_t fallback, std::int64_t most) {
            const auto value = setting.value(name, fallback);
            if (value < 1 || value > most) {
                throw std::out_of_range(std::string(name) + " must be 1 to " +
                                        std::to_string(most));
            }
            return value;
        };
        out.timeout = std::chrono::milliseconds(in_range("timeout_ms", 10000, 60000));
        out.ue_answer = std::chrono::milliseconds(in_range("ue_answer_ms", 30000, 600000));
        out.t3555 = std::chrono::milliseconds(in_range("t3555_ms", 6000, 600000));
        out.retry = std::chrono::seconds(in_range("retry_seconds", 60, 86400));
        for (const auto& one : setting.value("services", json::array())) {
            UuaaSettings::Service service{.dnn = one.at("dnn").get<std::string>(),
                                          .slice = std::nullopt};
            if (one.contains("snssai")) {
                service.slice = slice_from_json(one.at("snssai"));
                if (!service.slice.has_value()) {
                    throw std::invalid_argument("services: a malformed snssai");
                }
            }
            out.services.push_back(std::move(service));
        }
        if (out.enabled && out.services.empty()) {
            throw std::invalid_argument("services must name the DNNs for UAS services");
        }
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

bool is_aerial_service(const UuaaSettings& settings,
                       const std::string& dnn,
                       const ngap::SNssaiBytes& slice) {
    return std::ranges::any_of(settings.services, [&](const auto& service) {
        return std::ranges::equal(service.dnn,
                                  dnn,
                                  [](unsigned char a, unsigned char b) {
                                      return std::tolower(a) == std::tolower(b);
                                  }) &&
               (!service.slice.has_value() || *service.slice == slice);
    });
}

bool has_aerial_slice(const UuaaSettings& settings, const Nssai& allowed) {
    return std::ranges::any_of(settings.services, [&](const auto& service) {
        return !service.slice.has_value() ||
               std::ranges::find(allowed, *service.slice) != allowed.end();
    });
}

json to_json(const UuaaRecord& record) {
    const char* status = record.status == UuaaRecord::Status::Success  ? "SUCCESS"
                         : record.status == UuaaRecord::Status::Failed ? "FAILED"
                                                                       : "PENDING";
    json out{{"status", status},
             {"gpsi", record.gpsi},
             {"deviceId", record.device_id},
             {"server", record.server_address},
             {"corrId", record.notify_corr_id},
             {"again", record.again},
             {"untold", record.untold}};
    if (record.payload.has_value()) {
        out["payload"] = aka_crypto::eap::base64_encode(record.payload->data);
        if (record.payload->type.has_value()) {
            out["payloadType"] = *record.payload->type;
        }
    }
    return out;
}

std::optional<UuaaRecord> uuaa_of(const std::optional<json>& ue_context) {
    if (!ue_context.has_value() || !ue_context->contains("uuaa")) {
        return std::nullopt;
    }
    const auto& in = ue_context->at("uuaa");
    const auto status = in.value("status", "");
    UuaaRecord out{.status = status == "SUCCESS"  ? UuaaRecord::Status::Success
                             : status == "FAILED" ? UuaaRecord::Status::Failed
                                                  : UuaaRecord::Status::Pending,
                   .gpsi = in.value("gpsi", ""),
                   .device_id = in.value("deviceId", ""),
                   .server_address = in.value("server", ""),
                   .notify_corr_id = in.value("corrId", ""),
                   .payload = std::nullopt,
                   .again = in.value("again", false),
                   .untold = in.value("untold", false)};
    if (in.contains("payload")) {
        if (auto data = aka_crypto::eap::base64_decode(in.at("payload").get<std::string>())) {
            out.payload = uas::AaPayload{.type = std::nullopt, .data = std::move(*data)};
            if (in.contains("payloadType")) {
                out.payload->type = in.at("payloadType").get<std::uint8_t>();
            }
        }
    }
    return out;
}

bool may_use_aerial_services(const std::optional<json>& ue_context, Access access) {
    const auto record = uuaa_of(ue_context);
    return access == Access::ThreeGpp && record.has_value() &&
           record->status == UuaaRecord::Status::Success;
}

UuaaDecision decide_uuaa(const uas::ServiceLevelAa& asked,
                         bool aerial_subscription,
                         const std::string& gpsi,
                         const std::optional<UuaaRecord>& known) {
    UuaaDecision out;
    if (asked.device_id.empty()) {
        return out; // no result of before is taken from it, and it gets none
    }
    if (!aerial_subscription) {
        out.rejected = true;
        return out;
    }
    uas::ServiceLevelAa answer;
    if (known.has_value() && known->status == UuaaRecord::Status::Success &&
        known->device_id == asked.device_id) {
        answer.result = uas::AaResult::Successful;
    } else {
        answer.pending = true;
        out.record =
            UuaaRecord{.status = UuaaRecord::Status::Pending,
                       .gpsi = gpsi,
                       .device_id = asked.device_id,
                       .server_address = asked.server_address,
                       .notify_corr_id = {},
                       .payload = asked.payloads.empty() ? std::nullopt
                                                         : std::optional(asked.payloads.front()),
                       .again = false,
                       .untold = false};
    }
    out.for_accept = uas::encode_service_level_aa(answer);
    return out;
}

} // namespace amf
