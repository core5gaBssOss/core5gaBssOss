#include "usage_settlement.hpp"

#include <array>
#include <exception>
#include <iterator>
#include <vector>

namespace chf {

namespace {

// KEYS[1] = the ref's ledger hash. ARGV = invocationSequenceNumber, volume, service units, time.
// HSETNX is the claim: 0 means this sequence number was already counted for this ref.
constexpr const char* kAddIntervalScript = R"lua(
if redis.call('HSETNX', KEYS[1], 'seq:' .. ARGV[1], '1') == 0 then
  return 0
end
redis.call('HINCRBY', KEYS[1], 'volume', ARGV[2])
redis.call('HINCRBY', KEYS[1], 'service_units', ARGV[3])
redis.call('HINCRBY', KEYS[1], 'time', ARGV[4])
return 1
)lua";

std::int64_t to_int(const sw::redis::OptionalString& value) {
    if (!value) {
        return 0;
    }
    try {
        return std::stoll(*value);
    } catch (const std::exception&) {
        return 0;
    }
}

} // namespace

std::optional<UsageSettlementMode> parse_usage_settlement_mode(std::string_view value) {
    if (value == "release_figure") {
        return UsageSettlementMode::kReleaseFigure;
    }
    if (value == "sum_of_intervals") {
        return UsageSettlementMode::kSumOfIntervals;
    }
    return std::nullopt;
}

UsedUnits sum_used_units(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    UsedUnits sum;
    if (!request.multipleUnitUsage.has_value()) {
        return sum;
    }
    for (const auto& usage : *request.multipleUnitUsage) {
        if (!usage.usedUnitContainer.has_value()) {
            continue;
        }
        for (const auto& container : *usage.usedUnitContainer) {
            sum.volume += container.totalVolume.value_or(0);
            sum.service_units += container.serviceSpecificUnits.value_or(0);
            sum.time += container.time.value_or(0);
        }
    }
    return sum;
}

std::string UsageIntervalLedger::key(const std::string& ref) const {
    return "chf:cdr:intervals:" + redis_.tag(ref);
}

bool UsageIntervalLedger::add_interval(const std::string& ref,
                                       std::int64_t invocation_sequence_number,
                                       const UsedUnits& units) {
    const std::array<std::string, 1> keys{key(ref)};
    const std::array<std::string, 4> args{std::to_string(invocation_sequence_number),
                                          std::to_string(units.volume),
                                          std::to_string(units.service_units),
                                          std::to_string(units.time)};
    const auto added = redis_.with([&](auto& r) {
        return r.template eval<long long>(
            kAddIntervalScript, keys.begin(), keys.end(), args.begin(), args.end());
    });
    return added == 1;
}

UsedUnits UsageIntervalLedger::total(const std::string& ref) const {
    const auto k = key(ref);
    const std::array<std::string, 3> fields{"volume", "service_units", "time"};
    std::vector<sw::redis::OptionalString> values;
    redis_.with([&](auto& r) {
        r.hmget(k, fields.begin(), fields.end(), std::back_inserter(values));
        return 0;
    });
    UsedUnits sum;
    if (values.size() == fields.size()) {
        sum.volume = to_int(values[0]);
        sum.service_units = to_int(values[1]);
        sum.time = to_int(values[2]);
    }
    return sum;
}

void UsageIntervalLedger::erase(const std::string& ref) {
    const auto k = key(ref);
    redis_.with([&](auto& r) { return r.del(k); });
}

UsedUnits settlement_units(UsageSettlementMode mode,
                           UsageIntervalLedger& ledger,
                           const std::string& ref,
                           const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& release) {
    const auto release_units = sum_used_units(release);
    if (mode == UsageSettlementMode::kReleaseFigure) {
        return release_units;
    }
    ledger.add_interval(ref, release.invocationSequenceNumber, release_units);
    return ledger.total(ref);
}

} // namespace chf
