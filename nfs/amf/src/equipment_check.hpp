#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace amf {

// ADR-0894: the `equipment_check` setting (TS 23.502 4.2.2.2.2 steps 11 and 12, N17). What happens
// to a phone that is on no list, and when the 5G-EIR gives no answer, is the operator's decision.
struct EquipmentCheckSettings {
    bool enabled = false;
    bool reject_unknown = false;
    bool reject_unanswered = false;
};

tl::expected<EquipmentCheckSettings, std::string>
parse_equipment_check(const nlohmann::json& setting);

enum class EquipmentAnswer { Permitted, Prohibited, Tracked, Unknown, Unanswered };

// What the answer to GetEquipmentStatus says (TS 29.511 5.2.2.2, EirResponseData).
EquipmentAnswer read_equipment_answer(long http_status, const std::string& body);

bool may_register(const EquipmentCheckSettings& settings, EquipmentAnswer answer);

const char* to_string(EquipmentAnswer answer);

// N5g-eir_EquipmentIdentityCheck_Get towards the configured 5G-EIR.
class EquipmentCheck {
public:
    EquipmentCheck(EquipmentCheckSettings settings,
                   std::string eir_base,
                   const std::string& nrf_base,
                   const std::string& amf_instance_id,
                   sbi_core::http2::TlsConfig tls);

    // `pei` as in TS 29.571; nullopt when the phone gave none though it was asked.
    bool may_register(const std::optional<std::string>& pei, const std::string& supi);

private:
    EquipmentAnswer ask(const std::string& pei, const std::string& supi);

    const EquipmentCheckSettings settings_;
    const std::string eir_base_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
};

} // namespace amf
