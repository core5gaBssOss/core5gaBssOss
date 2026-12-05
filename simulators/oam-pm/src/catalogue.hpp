#pragma once

#include <array>
#include <span>
#include <string_view>

// ADR-0740: the TS 28.552 measurements the simulated OAM source can produce. Every entry is
// quoted from TS 28.552 V19.8.0 (specs/TS_28_552.pdf): the measurement name (item e), the
// measured object class (item f), the unit (item d) and which subcounters the name form allows.
// A name not in this table is never produced: a measJob asking for it gets it back in the
// unsupportedList (TS28550_PerfMeasJobCtrlMnS.yaml, unsupportedMeas-Type).

namespace oam_pm {

struct MeasurementDef {
    std::string_view name;                // TS 28.552 item e), without the subcounter suffix
    std::string_view clause;              // TS 28.552 clause
    std::array<std::string_view, 2> iocs; // item f); second entry empty when only one class
    std::string_view unit;                // item d)
    bool has_total = false;               // the plain name is itself a measurement
    bool per_five_qi = false;             // ".QOS" / ".5QI" subcounters
    bool per_snssai = false;              // ".SNSSAI" subcounters
    // "_Filter, where Filter is a combination of PLMN and QOS and SNSSAI": produced per
    // (5QI, S-NSSAI) pair; the PLMN part of the filter is not split (one PLMN in the lab).
    bool filtered_five_qi_snssai = false;
};

std::span<const MeasurementDef> catalogue();

// nullptr when `name` is not one this simulator produces.
const MeasurementDef* find_measurement(std::string_view name);

bool measured_by(const MeasurementDef& def, std::string_view ioc);

} // namespace oam_pm
