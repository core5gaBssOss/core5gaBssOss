#include "usage_settlement.hpp"

#include <array>
#include <exception>
#include <iterator>
#include <unordered_map>
#include <vector>

namespace chf {

namespace {

// KEYS[1] = the ref's ledger hash. ARGV = invocationSequenceNumber, volume, service units, time,
// and for each rating group: its number, volume, service units, time.
// HSETNX is the claim: 0 means this sequence number was already counted for this ref.
constexpr const char* kAddIntervalScript = R"lua(
if redis.call('HSETNX', KEYS[1], 'seq:' .. ARGV[1], '1') == 0 then
  return 0
end
redis.call('HINCRBY', KEYS[1], 'volume', ARGV[2])
redis.call('HINCRBY', KEYS[1], 'service_units', ARGV[3])
redis.call('HINCRBY', KEYS[1], 'time', ARGV[4])
for i = 5, #ARGV, 4 do
  redis.call('HINCRBY', KEYS[1], 'rg:' .. ARGV[i] .. ':volume', ARGV[i + 1])
  redis.call('HINCRBY', KEYS[1], 'rg:' .. ARGV[i] .. ':service_units', ARGV[i + 2])
  redis.call('HINCRBY', KEYS[1], 'rg:' .. ARGV[i] .. ':time', ARGV[i + 3])
end
return 1
)lua";

std::int64_t to_int(const std::string& value) {
    try {
        return std::stoll(value);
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

void complete(sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    if (!request.subscriberIdentifier.has_value()) {
        request.subscriberIdentifier = request.tenantIdentifier;
    }
    if (!request.multipleUnitUsage.has_value()) {
        return;
    }
    for (auto& usage : *request.multipleUnitUsage) {
        if (!usage.usedUnitContainer.has_value()) {
            continue;
        }
        for (auto& used : *usage.usedUnitContainer) {
            if (!used.totalVolume.has_value() &&
                (used.uplinkVolume.has_value() || used.downlinkVolume.has_value())) {
                used.totalVolume = used.uplinkVolume.value_or(0) + used.downlinkVolume.value_or(0);
            }
        }
    }
}

UsageSettlementMode
settlement_mode_of(UsageSettlementMode configured,
                   const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    // ADR-1097: nor does TS 32.279 name cumulative counts.
    return request.iMSChargingInformation || request.mBSSessionChargingInformation
               ? UsageSettlementMode::kSumOfIntervals
               : configured;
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
            for (Units* units : {static_cast<Units*>(&sum),
                                 &sum.groups[static_cast<std::int64_t>(usage.ratingGroup)]}) {
                units->volume += container.totalVolume.value_or(0);
                units->service_units += container.serviceSpecificUnits.value_or(0);
                units->time += container.time.value_or(0);
            }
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
    std::vector<std::string> args{std::to_string(invocation_sequence_number)};
    const auto append = [&args](const Units& u) {
        for (const auto v : {u.volume, u.service_units, u.time}) {
            args.push_back(std::to_string(v));
        }
    };
    append(units);
    for (const auto& [rating_group, used] : units.groups) {
        args.push_back(std::to_string(rating_group));
        append(used);
    }
    const auto added = redis_.with([&](auto& r) {
        return r.template eval<long long>(
            kAddIntervalScript, keys.begin(), keys.end(), args.begin(), args.end());
    });
    return added == 1;
}

UsedUnits UsageIntervalLedger::total(const std::string& ref) const {
    const auto k = key(ref);
    std::unordered_map<std::string, std::string> fields;
    redis_.with([&](auto& r) {
        r.hgetall(k, std::inserter(fields, fields.end()));
        return 0;
    });
    UsedUnits sum;
    for (const auto& [field, value] : fields) {
        Units* units = &sum;
        auto what = field;
        if (field.starts_with("rg:")) {
            const auto colon = field.rfind(':');
            units = &sum.groups[to_int(field.substr(3, colon - 3))];
            what = field.substr(colon + 1);
        }
        if (what == "volume") {
            units->volume = to_int(value);
        } else if (what == "service_units") {
            units->service_units = to_int(value);
        } else if (what == "time") {
            units->time = to_int(value);
        }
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
