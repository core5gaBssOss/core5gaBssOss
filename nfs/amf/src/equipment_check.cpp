#include "equipment_check.hpp"

#include "sbi_core/logging.hpp"

#include <utility>

#include "peer_uris.hpp"

namespace amf {

tl::expected<EquipmentCheckSettings, std::string>
parse_equipment_check(const nlohmann::json& setting) {
    if (!setting.is_object()) {
        return tl::make_unexpected("must be an object");
    }
    EquipmentCheckSettings out;
    std::string wrong;
    const auto choice = [&](const char* key, bool& reject) {
        const auto it = setting.find(key);
        if (it == setting.end()) {
            return;
        }
        if (*it != "allow" && *it != "reject") {
            wrong = std::string(key) + " must be \"allow\" or \"reject\"";
        }
        reject = *it == "reject";
    };
    if (const auto it = setting.find("enabled"); it != setting.end()) {
        if (!it->is_boolean()) {
            return tl::make_unexpected("enabled must be true or false");
        }
        out.enabled = it->get<bool>();
    }
    choice("unknown_equipment", out.reject_unknown);
    choice("no_answer", out.reject_unanswered);
    if (!wrong.empty()) {
        return tl::make_unexpected(wrong);
    }
    return out;
}

EquipmentAnswer read_equipment_answer(long http_status, const std::string& body) {
    const auto parsed = nlohmann::json::parse(body, nullptr, /*allow_exceptions=*/false);
    if (!parsed.is_object()) {
        return EquipmentAnswer::Unanswered;
    }
    if (http_status == 404) {
        // Another 404 is a wrong address, not an answer about the phone.
        return parsed.value("cause", nlohmann::json()) == "ERROR_EQUIPMENT_UNKNOWN"
                   ? EquipmentAnswer::Unknown
                   : EquipmentAnswer::Unanswered;
    }
    if (http_status != 200) {
        return EquipmentAnswer::Unanswered;
    }
    const auto status = parsed.value("status", nlohmann::json());
    if (status == "WHITELISTED") {
        return EquipmentAnswer::Permitted;
    }
    if (status == "BLACKLISTED") {
        return EquipmentAnswer::Prohibited;
    }
    return status == "GREYLISTED" ? EquipmentAnswer::Tracked : EquipmentAnswer::Unanswered;
}

bool may_register(const EquipmentCheckSettings& settings, EquipmentAnswer answer) {
    switch (answer) {
        case EquipmentAnswer::Permitted:
        case EquipmentAnswer::Tracked:
            return true;
        case EquipmentAnswer::Prohibited:
            return false;
        case EquipmentAnswer::Unknown:
            return !settings.reject_unknown;
        case EquipmentAnswer::Unanswered:
            return !settings.reject_unanswered;
    }
    return false;
}

const char* to_string(EquipmentAnswer answer) {
    switch (answer) {
        case EquipmentAnswer::Permitted:
            return "permitted";
        case EquipmentAnswer::Prohibited:
            return "prohibited";
        case EquipmentAnswer::Tracked:
            return "tracked";
        case EquipmentAnswer::Unknown:
            return "unknown";
        case EquipmentAnswer::Unanswered:
            return "no answer";
    }
    return "?";
}

EquipmentCheck::EquipmentCheck(EquipmentCheckSettings settings,
                               std::string eir_base,
                               const std::string& nrf_base,
                               const std::string& amf_instance_id,
                               sbi_core::http2::TlsConfig tls)
    : settings_(settings), eir_base_(std::move(eir_base)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id, "n5g-eir-eic", "5G_EIR") {}

EquipmentAnswer EquipmentCheck::ask(const std::string& pei, const std::string& supi) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf: no token for the 5G-EIR: {}", token.error());
        return EquipmentAnswer::Unanswered;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = peer_uris::eir_equipment_status(eir_base_, pei, supi);
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("amf: the 5G-EIR gave no answer: {}", resp.error());
        return EquipmentAnswer::Unanswered;
    }
    const auto answer = read_equipment_answer(resp->status, resp->body);
    if (answer == EquipmentAnswer::Unanswered) {
        spdlog::warn("amf: the 5G-EIR answered {}, which says nothing about the phone",
                     resp->status);
    }
    return answer;
}

bool EquipmentCheck::may_register(const std::optional<std::string>& pei, const std::string& supi) {
    const auto answer = pei.has_value() ? ask(*pei, supi) : EquipmentAnswer::Unknown;
    const bool allowed = amf::may_register(settings_, answer);
    // A tracked phone is let in; the log line is how the operator learns of it.
    if (answer == EquipmentAnswer::Permitted) {
        spdlog::info("amf: equipment of SUPI {} is permitted", supi);
    } else {
        spdlog::warn("amf: equipment {} of SUPI {}: {}, registration {}",
                     pei.value_or("(none given)"),
                     supi,
                     to_string(answer),
                     allowed ? "goes on" : "refused");
    }
    return allowed;
}

} // namespace amf
