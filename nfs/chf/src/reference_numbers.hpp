#pragma once

#include <string>

#include "nf_config/redis_router.hpp"

namespace chf {

// The next number of the counter `key` in Valkey, for the references the CHF gives out ("chg-<n>").
// ADR-0874: a counter that is not there starts at the present time in microseconds, not at 1. A CHF
// whose Valkey lost its data would otherwise give out old references again, and Doris keeps one
// record for each date, subscriber, reference and sequence number: the new record replaces the old.
long long next_reference_number(nf_config::RedisRouter& redis, const std::string& key);

} // namespace chf
