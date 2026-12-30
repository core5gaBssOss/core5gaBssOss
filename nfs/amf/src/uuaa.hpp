#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "access.hpp"
#include "nssai.hpp"
#include "uas_core/uav_authentication.hpp"

namespace amf {

// The `uas` setting: UUAA-MM, the authentication of a drone by its USS at registration (TS 23.256
// V19.5.0 5.2.2).
struct UuaaSettings {
    bool enabled = false;
    struct Service { // a DNN for UAS services, on one slice or on any
        std::string dnn;
        std::optional<ngap::SNssaiBytes> slice;
    };
    std::vector<Service> services;
    bool deregister_on_failure = false;       // else the UE stays, without UAS services
    std::chrono::milliseconds timeout{10000}; // of the NEF, which waits for the USS
    std::chrono::milliseconds ue_answer{30000};
    std::chrono::milliseconds t3555{6000}; // TS 24.501 table 10.2.2
    std::chrono::seconds retry{60};        // after no answer
};
tl::expected<UuaaSettings, std::string> parse_uuaa(const nlohmann::json& setting);

bool is_aerial_service(const UuaaSettings& settings,
                       const std::string& dnn,
                       const ngap::SNssaiBytes& slice);
// TS 23.256 5.2.2.1 step 6: one of the allowed slices is for UAS services.
bool has_aerial_slice(const UuaaSettings& settings, const Nssai& allowed);

// The UUAA of a UE as "uuaa" of its UE context.
struct UuaaRecord {
    enum class Status { Pending, Success, Failed }; // UuaaMmStatus of TS 29.518
    Status status = Status::Pending;
    std::string gpsi;
    std::string device_id; // the CAA-level UAV ID
    std::string server_address;
    std::string notify_corr_id;
    std::optional<uas::AaPayload> payload; // of the UE for the USS or, with `untold`, for the UE
    bool again = false;                    // the USS wants a new authentication
    bool untold = false;                   // the UE has to hear of the status
};
nlohmann::json to_json(const UuaaRecord& record);
std::optional<UuaaRecord> uuaa_of(const std::optional<nlohmann::json>& ue_context);

// Whether the UE may have a PDU session for UAS services (TS 23.256 5.2.2.1).
bool may_use_aerial_services(const std::optional<nlohmann::json>& ue_context, Access access);

// What a registration with, or without, a Service-level-AA container leads to (TS 24.501
// 5.5.1.2.4 and 5.5.1.2.5).
struct UuaaDecision {
    bool rejected = false;                // cause #79
    std::optional<UuaaRecord> record;     // a new one
    std::vector<std::uint8_t> for_accept; // the container of the REGISTRATION ACCEPT, may be empty
};
UuaaDecision decide_uuaa(const uas::ServiceLevelAa& asked,
                         bool aerial_subscription,
                         const std::string& gpsi,
                         const std::optional<UuaaRecord>& known);

} // namespace amf
