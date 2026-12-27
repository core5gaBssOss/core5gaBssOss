#pragma once

// ADR-0928: charging of open direct discovery on N48, Nchf_ConvergedCharging towards the CHF, by
// TS 32.277 V19.2.0 5.4.2.2 (PEC, IEC and ECUR) with the information of table 6.5.2.1.1.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>

#include "codes.hpp"

namespace ddnmf {

enum class EventKind : std::uint8_t { Announcing, Monitoring, MatchReport };

struct Event {
    EventKind kind = EventKind::Announcing;
    std::string supi;
    std::string application_id; // the ProSe application ID, empty while it is not known
    std::string os_app_id;      // empty in a match report
    std::optional<Plmn> monitored_plmn;
    std::int64_t unix_seconds = 0;
};

// A PlmnId of TS29571_CommonData.yaml. `mnc_digits`: 2 or 3.
nlohmann::json plmn_json(const Plmn& plmn, int mnc_digits);

enum class Units : std::uint8_t { Asked, Used, None };
// The parts of the Charging Data Request that belong to this service. `rating_group` 0: recorded
// without a price.
nlohmann::json service_part(const Event& event,
                            const nlohmann::json& home_plmn,
                            std::int64_t rating_group,
                            Units units);

} // namespace ddnmf
