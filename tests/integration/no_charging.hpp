#pragma once

#include <cstdlib>

// ADR-0891: the SMF refuses a PDU session that no CHF answers for. A test that includes this starts
// its SMF for a network without charging. That holds for all tests of the same program, so one with
// a CHF starts its SMF while it has a WithCharging.
namespace nf_test {

inline const int kNoCharging = ::setenv("SMF_CHARGING_ENABLED", "false", 1);

struct WithCharging {
    WithCharging() { ::setenv("SMF_CHARGING_ENABLED", "true", 1); }
    ~WithCharging() { ::setenv("SMF_CHARGING_ENABLED", "false", 1); }
    WithCharging(const WithCharging&) = delete;
    WithCharging& operator=(const WithCharging&) = delete;
};

} // namespace nf_test
