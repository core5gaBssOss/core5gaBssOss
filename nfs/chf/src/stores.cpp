#include "stores.hpp"

#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <iterator>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "reference_numbers.hpp"
#include "spending_counters.hpp"

namespace chf {

namespace {

using nlohmann::json;

// docs/DECISIONS.md ADR-0444: these are GLOBAL keys (the active-ref set every session's create/
// release/is_active touches, and the sequence counters new refs/subs are allocated from) -- NOT
// per-subscriber, so they are deliberately NEVER passed through RedisRouter::tag(). Tagging a
// global set per-ref would SPLIT it into many separate per-ref sets, breaking is_active/release's
// own "one shared set of everything currently active" contract -- a real correctness bug, not an
// optimisation choice. In cluster mode each of these lives on exactly one shard, same as UDSF's
// own due-timer ZSETs; CHF's own real Tier-1 throughput ceiling for Create/Release/is_active is
// this one shard's throughput, which cluster mode does not raise -- disclosed, not fixed, here.
constexpr const char* kChargingDataActiveSet = "chf:cdr:active";
constexpr const char* kChargingDataNextIdKey = "chf:cdr:next_id";
constexpr const char* kOfflineActiveSet = "chf:offline:active";
constexpr const char* kOfflineNextIdKey = "chf:offline:next_id";
constexpr const char* kSpendingLimitNextIdKey = "chf:sub:next_id";
// ADR-0072 (gap-closure: real N28 end-to-end) -- real active-subscription set, same pattern as
// kChargingDataActiveSet/kOfflineActiveSet above, needed so a real policy-counter status change
// can enumerate which subscriptions to push a real statusNotification to.
constexpr const char* kSpendingLimitActiveSet = "chf:sub:active";
// Real, this-project-owned config surface (NOT a 3GPP-defined resource -- PolicyCounterInfo.
// currentStatus is explicitly operator-defined per TS29594's own spec text, see stores.hpp's own
// comment) for the "configuration parameters... to create from GUI later" requirement. Shared
// operator config, not sharded per subscriber -- deliberately untagged, same reasoning as the
// global sets above.
constexpr const char* kPolicyCounterConfigKeyPrefix = "chf:policycounter:";

// docs/DECISIONS.md ADR-0444: `id`/`ref`/`supi`/`key` below are each this store's own real
// per-entity identity (a subscriber, a charging session, an idempotency request) -- router.tag()
// wraps them in a Valkey Cluster hash tag in cluster mode (a no-op, byte-identical key, in single
// mode, the default this ADR does not change).
std::string spending_limit_key(const nf_config::RedisRouter& router, const std::string& id) {
    return "chf:sub:" + router.tag(id);
}

// ADR-0833: the ids of one subscriber's subscriptions.
std::string spending_limit_index_key(const nf_config::RedisRouter& router,
                                     const std::string& supi) {
    return "chf:sub:by-supi:" + router.tag(supi);
}

std::string policy_counter_config_key(const std::string& policy_counter_id) {
    // Untagged -- see kPolicyCounterConfigKeyPrefix's own comment.
    return std::string(kPolicyCounterConfigKeyPrefix) + policy_counter_id;
}

// P4.8 (ADR-0074): real per-SUPI/per-ratingGroup rolling feature key. Tagged by supi (CHF's own
// natural sharding/subscriber identity), not by supi+ratingGroup, so every rating group of one
// subscriber colocates on one shard.
std::string quota_feature_key(const nf_config::RedisRouter& router,
                              const std::string& supi,
                              std::int64_t rating_group) {
    return "chf:quotafeat:" + router.tag(supi) + ":" + std::to_string(rating_group);
}

std::string charging_data_content_key(const nf_config::RedisRouter& router,
                                      const std::string& ref) {
    return "chf:cdr:content:" + router.tag(ref);
}

} // namespace

std::string ChargingDataStore::create(const std::string& supi, const std::string& request_key) {
    const auto allocate = [&] {
        return "chg-" + std::to_string(next_reference_number(redis_, kChargingDataNextIdKey));
    };
    std::string ref;
    if (request_key.empty()) {
        ref = allocate();
    } else {
        // As long as the CHF remembers answers by default (idempotency_key_ttl_seconds).
        const auto key = "chf:request-ref:" + redis_.tag(request_key);
        const auto mine = redis_.with([&](auto& r) { return r.get(key); });
        ref = mine ? *mine : allocate();
        if (!mine) {
            redis_.with([&](auto& r) {
                r.set(key, ref, std::chrono::hours(1), sw::redis::UpdateType::NOT_EXIST);
                if (const auto kept = r.get(key)) {
                    ref = *kept;
                }
            });
        }
    }
    const auto content_key = charging_data_content_key(redis_, ref);
    redis_.with([&](auto& r) {
        r.sadd(kChargingDataActiveSet, ref);
        r.hset(content_key, "supi", supi);
        r.hsetnx(content_key, "reserved_total", "0");
    });
    return ref;
}

bool ChargingDataStore::release(const std::string& ref, const std::string& request_key) {
    const auto key = charging_data_content_key(redis_, ref);
    if (!request_key.empty()) {
        redis_.with([&](auto& r) { r.hset(key, "ended_by", request_key); });
    }
    const bool ended =
        redis_.with([&](auto& r) { return r.srem(kChargingDataActiveSet, ref); }) > 0;
    // ADR-0957: last, so that the data of a session that is still active never goes away.
    redis_.with([&](auto& r) { r.expire(key, keep_ended_); });
    return ended;
}

bool ChargingDataStore::ended_by(const std::string& ref, const std::string& request_key) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto by = redis_.with([&](auto& r) { return r.hget(key, "ended_by"); });
    return !request_key.empty() && by && *by == request_key;
}

bool ChargingDataStore::is_active(const std::string& ref) {
    return redis_.with([&](auto& r) { return r.sismember(kChargingDataActiveSet, ref); });
}

bool ChargingDataStore::lock_for_release(const std::string& ref, const std::string& request_key) {
    const auto key = "chf:cdr:releasing:" + redis_.tag(ref);
    return redis_.with([&](auto& r) {
        if (r.set(key,
                  request_key.empty() ? "1" : request_key,
                  std::chrono::seconds(30),
                  sw::redis::UpdateType::NOT_EXIST)) {
            return true;
        }
        const auto holder = r.get(key);
        return !request_key.empty() && holder && *holder == request_key;
    });
}

namespace {
constexpr const char* kOpenSms = "chf:sms:open";
double unix_seconds() {
    return static_cast<double>(std::time(nullptr));
}
} // namespace

void ChargingDataStore::add_open_sms(const std::string& ref) {
    redis_.with([&](auto& r) { r.zadd(kOpenSms, ref, unix_seconds()); });
}

void ChargingDataStore::remove_open_sms(const std::string& ref) {
    redis_.with([&](auto& r) { r.zrem(kOpenSms, ref); });
}

std::vector<std::string> ChargingDataStore::open_sms_older_than(std::chrono::seconds age) {
    std::vector<std::string> refs;
    sw::redis::LimitOptions first;
    first.count = 500;
    redis_.with([&](auto& r) {
        r.zrangebyscore(
            kOpenSms,
            sw::redis::RightBoundedInterval<double>(
                unix_seconds() - static_cast<double>(age.count()), sw::redis::BoundType::LEFT_OPEN),
            first,
            std::back_inserter(refs));
    });
    return refs;
}

std::optional<std::string> ChargingDataStore::get_supi(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "supi"); });
    if (!value) {
        return std::nullopt;
    }
    return *value;
}

void ChargingDataStore::set_visited_network(const std::string& ref, const std::string& network) {
    const auto key = charging_data_content_key(redis_, ref);
    redis_.with([&](auto& r) { r.hset(key, "visited_network", network); });
}

std::optional<std::string> ChargingDataStore::visited_network(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "visited_network"); });
    return value ? std::optional<std::string>(*value) : std::nullopt;
}

ChargingDataStore::Added ChargingDataStore::add_grant(const std::string& ref,
                                                      const std::string& reservation_key,
                                                      const Grant& grant) {
    if (!grant.share_to.empty()) {
        const auto key = charging_data_content_key(redis_, ref);
        const auto group = "rg:" + std::to_string(grant.rating_group) + ":";
        redis_.with([&](auto& r) {
            r.hset(key, group + "share", fmt::format("{}", grant.share));
            r.hset(key, group + "share_to", grant.share_to);
        });
    }
    if (grant.free_below > 0.0) {
        const auto key = charging_data_content_key(redis_, ref);
        const auto field = "rg:" + std::to_string(grant.rating_group) + ":free_below";
        redis_.with([&](auto& r) { r.hset(key, field, fmt::format("{}", grant.free_below)); });
    }
    if (!grant.condition.empty()) {
        const auto key = charging_data_content_key(redis_, ref);
        const auto group = "rg:" + std::to_string(grant.rating_group) + ":";
        redis_.with([&](auto& r) {
            r.hsetnx(key, group + "condition", grant.condition);
            r.hsetnx(key, group + "since", std::to_string(unix_ms()));
        });
    }
    // One script: the mark and the figures belong together. One key, so it runs on a cluster too.
    static const std::string kScript = R"(
if redis.call('HSETNX', KEYS[1], 'added:' .. ARGV[1], '1') == 0 then
  if redis.call('HGET', KEYS[1], 'added:' .. ARGV[1]) == 'undone' then return 'undone' end
  return false
end
redis.call('HSETNX', KEYS[1], 'counted', redis.call('HGET', KEYS[1], 'reserved_total') or '0')
local last = 'last:' .. ARGV[7] .. ':' .. ARGV[12] .. ':'
local before = redis.call('HMGET', KEYS[1], last .. 'amount', last .. 'units', last .. 'until', last .. 'used')
local units = tonumber(ARGV[4])
if units == 0 then units = tonumber(ARGV[6]) end
if units == 0 then units = tonumber(ARGV[5]) end
local used = tonumber(ARGV[10] ~= '' and ARGV[10] or '0')
local rest = 0
if ARGV[10] ~= '' and before[1] and tonumber(before[2]) > 0 then
  if ARGV[11] == '1' then
    rest = tonumber(before[2]) - used
  elseif used >= tonumber(before[4]) then
    rest = tonumber(before[3]) - used
  end
  rest = math.max(0, math.min(rest, tonumber(before[2]))) / tonumber(before[2])
end
local spent = string.format('%.6f', tonumber(ARGV[2]) - rest * tonumber(before[1] or '0'))
redis.call('HINCRBYFLOAT', KEYS[1], 'counted', spent)
local in_use = '0'
if ARGV[14] == '0' or used > 0 then redis.call('HSET', KEYS[1], 'in_use', '1') end
if redis.call('HEXISTS', KEYS[1], 'in_use') == 1 then
  in_use = string.format('%.6f', tonumber(spent) + tonumber(redis.call('HGET', KEYS[1], 'idle') or '0'))
  redis.call('HDEL', KEYS[1], 'idle')
else
  redis.call('HINCRBYFLOAT', KEYS[1], 'idle', spent)
end
redis.call('HSET', KEYS[1], last .. 'amount', ARGV[2], last .. 'units', tostring(units),
           last .. 'until', string.format('%.0f', used + units), last .. 'used', string.format('%.0f', used))
if ARGV[3] ~= '' then redis.call('HSET', KEYS[1], 'reserved_currency', ARGV[3]) end
for _, of in ipairs({'', 'rg:' .. ARGV[7] .. ':'}) do
  redis.call('HINCRBYFLOAT', KEYS[1], of .. 'reserved_total', ARGV[2])
  if ARGV[4] ~= '0' then redis.call('HINCRBYFLOAT', KEYS[1], of .. 'granted_volume', ARGV[4]) end
  if ARGV[5] ~= '0' then redis.call('HINCRBYFLOAT', KEYS[1], of .. 'granted_service_units', ARGV[5]) end
  if ARGV[6] ~= '0' then redis.call('HINCRBYFLOAT', KEYS[1], of .. 'granted_time', ARGV[6]) end
  if ARGV[8] ~= '0' then redis.call('HSET', KEYS[1], of .. 'pool_octets_per_second', ARGV[8]) end
  if ARGV[9] ~= '0' then redis.call('HSET', KEYS[1], of .. 'pool_octets_per_service_unit', ARGV[9]) end
end
if ARGV[13] ~= '' then
  redis.call('HSET', KEYS[1], 'hold:' .. redis.call('HINCRBY', KEYS[1], 'holds', 1), ARGV[13])
end
return spent .. ' ' .. in_use)";
    const auto number = [](double v) { return fmt::format("{}", v); }; // shortest exact form
    const std::vector<std::string> keys{charging_data_content_key(redis_, ref)};
    const std::vector<std::string> args{reservation_key,
                                        number(grant.amount),
                                        grant.currency.value_or(""),
                                        number(grant.octets),
                                        number(grant.service_units),
                                        number(grant.seconds),
                                        std::to_string(grant.rating_group),
                                        number(grant.pool_octets_per_second),
                                        number(grant.pool_octets_per_service_unit),
                                        grant.used ? number(*grant.used) : "",
                                        grant.used_is_interval ? "1" : "0",
                                        grant.upf,
                                        grant.included > 0.0
                                            ? json{{"group", grant.rating_group},
                                                   {"units", grant.included},
                                                   {"unit", grant.included_unit},
                                                   {"bucket", grant.included_bucket}}
                                                  .dump()
                                            : "",
                                        grant.reports_use ? "1" : "0"};
    const auto spent = redis_.with([&](auto& r) {
        return r.template eval<sw::redis::OptionalString>(
            kScript, keys.begin(), keys.end(), args.begin(), args.end());
    });
    if (!spent) {
        return {};
    }
    if (*spent == "undone") {
        return {.undone = true, .spent = std::nullopt};
    }
    std::size_t first = 0;
    const double all = std::stod(*spent, &first);
    return {.undone = false, .spent = all, .in_use = std::stod(spent->substr(first))};
}

Counted ChargingDataStore::get_counted(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "counted"); });
    const auto idle = redis_.with([&](auto& r) { return r.hget(key, "idle"); });
    return {.all = value ? std::stod(*value) : get_reserved_total(ref),
            .idle = idle ? std::stod(*idle) : 0.0};
}

std::string ChargingDataStore::reservation_key(const std::string& ref, const std::string& which) {
    static const std::string kScript = R"(
local key = redis.call('HGET', KEYS[1], ARGV[1])
if key and redis.call('HGET', KEYS[1], 'added:' .. key) ~= 'undone' then return key end
redis.call('HSET', KEYS[1], ARGV[1], ARGV[2])
return ARGV[2])";
    const std::array<std::string, 1> keys{charging_data_content_key(redis_, ref)};
    const std::array<std::string, 2> args{"reservation:" + which, sbi_core::generate_uuid_v4()};
    return redis_.with([&](auto& r) {
        return r.template eval<std::string>(
            kScript, keys.begin(), keys.end(), args.begin(), args.end());
    });
}

void ChargingDataStore::forget_reservation(const std::string& ref, const std::string& which) {
    const auto key = charging_data_content_key(redis_, ref);
    redis_.with([&](auto& r) { r.hdel(key, "reservation:" + which); });
}

std::optional<std::string> ChargingDataStore::get_reserved_currency(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "reserved_currency"); });
    return value ? std::make_optional(*value) : std::nullopt;
}

double ChargingDataStore::get_reserved_total(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "reserved_total"); });
    if (!value) {
        return 0.0;
    }
    return std::stod(*value);
}

SessionGrants ChargingDataStore::get_grants(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    std::unordered_map<std::string, std::string> fields;
    redis_.with([&](auto& r) {
        r.hgetall(key, std::inserter(fields, fields.end()));
        return 0;
    });
    SessionGrants out;
    std::map<std::int64_t, SettlementInputs> groups;
    const auto set = [](SettlementInputs& in, const std::string& what, const std::string& value) {
        for (const auto& [name, member] :
             {std::pair{"reserved_total", &SettlementInputs::reserved},
              std::pair{"granted_volume", &SettlementInputs::granted_volume},
              std::pair{"granted_service_units", &SettlementInputs::granted_service_units},
              std::pair{"granted_time", &SettlementInputs::granted_time},
              std::pair{"pool_octets_per_second", &SettlementInputs::pool_octets_per_second},
              std::pair{"pool_octets_per_service_unit",
                        &SettlementInputs::pool_octets_per_service_unit}}) {
            if (what == name) {
                in.*member = std::stod(value);
            }
        }
    };
    for (const auto& [field, value] : fields) {
        if (!field.starts_with("rg:")) {
            set(out.total, field, value);
            continue;
        }
        const auto colon = field.rfind(':');
        const auto rating_group = std::stoll(field.substr(3, colon - 3));
        auto& group = groups[rating_group];
        group.rating_group = rating_group;
        set(group, field.substr(colon + 1), value);
    }
    for (int n = 1; fields.contains("hold:" + std::to_string(n)); ++n) { // ADR-1006
        const auto hold = json::parse(fields.at("hold:" + std::to_string(n)));
        auto& group = groups[hold.at("group").get<std::int64_t>()];
        const auto units = hold.at("units").get<double>();
        const auto bucket = hold.at("bucket").get<std::string>();
        group.rating_group = hold.at("group").get<std::int64_t>();
        group.included += units;
        group.included_unit = hold.at("unit").get<std::string>();
        const auto same = std::find_if(group.holds.begin(),
                                       group.holds.end(),
                                       [&](const auto& other) { return other.bucket == bucket; });
        if (same != group.holds.end()) {
            same->units += units;
        } else {
            group.holds.push_back({bucket, units});
        }
    }
    for (auto& [rating_group, group] : groups) {
        const auto of = "rg:" + std::to_string(rating_group) + ":";
        if (const auto to = fields.find(of + "share_to"); to != fields.end()) {
            group.share_to = to->second;
            group.share = std::stod(fields.at(of + "share"));
        }
        if (const auto below = fields.find(of + "free_below"); below != fields.end()) {
            group.free_below = std::stod(below->second);
        }
        if (const auto stored = fields.find(of + "condition"); stored != fields.end()) {
            const auto condition = condition_from_json(json::parse(stored->second, nullptr, false));
            const auto since = fields.find(of + "since");
            auto part = condition.has_value() && since != fields.end()
                            ? charged_part(*condition,
                                           facts_.history(condition->subjects, condition->fact),
                                           std::stoll(since->second),
                                           unix_ms())
                            : 1.0;
            redis_.with([&](auto& r) {
                r.hsetnx(key, of + "part", fmt::format("{}", part));
                if (const auto kept = r.hget(key, of + "part")) {
                    part = std::stod(*kept);
                }
            });
            group.charged_part = part;
        }
        out.groups.push_back(group);
    }
    if (out.groups.size() == 1) {
        out.total.charged_part = out.groups.front().charged_part;
        out.total.free_below = out.groups.front().free_below;
        out.total.share = out.groups.front().share;
        out.total.share_to = out.groups.front().share_to;
        out.total.included = out.groups.front().included;
        out.total.included_unit = out.groups.front().included_unit;
        out.total.holds = out.groups.front().holds;
    }
    return out;
}

json ChargingDataStore::pin_facts(const std::string& ref,
                                  const std::vector<std::string>& subjects) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto read = [&] { return redis_.with([&](auto& r) { return r.hget(key, "facts"); }); };
    auto kept = read();
    if (!kept) {
        const auto now = facts_.now(subjects).dump();
        redis_.with([&](auto& r) { r.hsetnx(key, "facts", now); });
        kept = read();
    }
    return kept ? json::parse(*kept) : json::object();
}

bool ChargingDataStore::pin_postpaid(const std::string& ref, bool postpaid) {
    const auto key = charging_data_content_key(redis_, ref);
    const bool first =
        redis_.with([&](auto& r) { return r.hsetnx(key, "postpaid", postpaid ? "1" : "0"); });
    return first ? postpaid : is_postpaid(ref);
}

bool ChargingDataStore::knows_payment_mode(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    return redis_.with([&](auto& r) { return r.hexists(key, "postpaid"); });
}

bool ChargingDataStore::is_postpaid(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "postpaid"); });
    return value && *value == "1";
}

void ChargingDataStore::pin_product_end(const std::string& ref, std::time_t end) {
    const auto key = charging_data_content_key(redis_, ref);
    redis_.with([&](auto& r) { return r.hsetnx(key, "product_end", std::to_string(end)); });
}

std::optional<std::time_t> ChargingDataStore::product_end(const std::string& ref) {
    const auto key = charging_data_content_key(redis_, ref);
    const auto value = redis_.with([&](auto& r) { return r.hget(key, "product_end"); });
    return value ? std::optional<std::time_t>(std::stoll(*value)) : std::nullopt;
}

std::string OfflineChargingDataStore::create() {
    const auto id = next_reference_number(redis_, kOfflineNextIdKey);
    auto ref = "offchg-" + std::to_string(id);
    redis_.with([&](auto& r) { r.sadd(kOfflineActiveSet, ref); });
    return ref;
}

bool OfflineChargingDataStore::release(const std::string& ref) {
    return redis_.with([&](auto& r) { return r.srem(kOfflineActiveSet, ref); }) > 0;
}

bool OfflineChargingDataStore::is_active(const std::string& ref) {
    return redis_.with([&](auto& r) { return r.sismember(kOfflineActiveSet, ref); });
}

std::string SpendingLimitSubscriptionStore::create(sbi_gen::SpendingLimitContext context) {
    const auto id = next_reference_number(redis_, kSpendingLimitNextIdKey);
    auto sub_id = "sub-" + std::to_string(id);
    const json j = context;
    const auto key = spending_limit_key(redis_, sub_id);
    redis_.with([&](auto& r) {
        r.set(key, j.dump());
        r.sadd(kSpendingLimitActiveSet, sub_id);
    });
    if (context.supi.has_value()) {
        const auto index = spending_limit_index_key(redis_, *context.supi);
        redis_.with([&](auto& r) { r.sadd(index, sub_id); });
    }
    return sub_id;
}

bool SpendingLimitSubscriptionStore::update(const std::string& id,
                                            sbi_gen::SpendingLimitContext context) {
    const auto key = spending_limit_key(redis_, id);
    // Real update-in-place semantics: only set if the subscription already exists. This has the
    // same non-atomic check-then-act shape as ChargingDataStore::is_active's own callers
    // elsewhere in this codebase (e.g. the Update route checking is_active before proceeding) --
    // consistent with this project's existing concurrency-simplification level, not a new gap.
    const auto previous = get(id);
    if (!previous.has_value()) {
        return false;
    }
    if (previous->supi != context.supi) {
        if (previous->supi.has_value()) {
            const auto index = spending_limit_index_key(redis_, *previous->supi);
            redis_.with([&](auto& r) { r.srem(index, id); });
        }
        if (context.supi.has_value()) {
            const auto index = spending_limit_index_key(redis_, *context.supi);
            redis_.with([&](auto& r) { r.sadd(index, id); });
        }
    }
    const json j = context;
    redis_.with([&](auto& r) { r.set(key, j.dump()); });
    return true;
}

bool SpendingLimitSubscriptionStore::remove(const std::string& id) {
    const auto key = spending_limit_key(redis_, id);
    if (const auto context = get(id); context.has_value() && context->supi.has_value()) {
        const auto index = spending_limit_index_key(redis_, *context->supi);
        redis_.with([&](auto& r) { r.srem(index, id); });
    }
    redis_.with([&](auto& r) { r.srem(kSpendingLimitActiveSet, id); });
    return redis_.with([&](auto& r) { return r.del(key); }) > 0;
}

std::optional<sbi_gen::SpendingLimitContext>
SpendingLimitSubscriptionStore::get(const std::string& id) {
    const auto key = spending_limit_key(redis_, id);
    const auto value = redis_.with([&](auto& r) { return r.get(key); });
    if (!value) {
        return std::nullopt;
    }
    return json::parse(*value).get<sbi_gen::SpendingLimitContext>();
}

std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>>
SpendingLimitSubscriptionStore::list_all() {
    std::vector<std::string> ids;
    redis_.with([&](auto& r) { r.smembers(kSpendingLimitActiveSet, std::back_inserter(ids)); });
    std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (auto context = get(id); context.has_value()) {
            out.emplace_back(id, std::move(*context));
        }
    }
    return out;
}

std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>>
SpendingLimitSubscriptionStore::list_for(const std::string& supi) {
    const auto index = spending_limit_index_key(redis_, supi);
    std::vector<std::string> ids;
    redis_.with([&](auto& r) { r.smembers(index, std::back_inserter(ids)); });
    std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (auto context = get(id); context.has_value()) {
            out.emplace_back(id, std::move(*context));
        }
    }
    return out;
}

std::optional<std::string>
PolicyCounterConfigStore::status_for(const std::string& supi,
                                     const std::string& policy_counter_id) {
    if (spending_ != nullptr) {
        if (auto status = spending_->status(supi, policy_counter_id); status.has_value()) {
            return status;
        }
    }
    return get_status(policy_counter_id);
}

PolicyCounterConfigStore::PolicyCounterConfigStore(nf_config::RedisRouter redis)
    : redis_(std::move(redis)) {}

void PolicyCounterConfigStore::set_status(const std::string& policy_counter_id,
                                          const std::string& status) {
    const auto key = policy_counter_config_key(policy_counter_id);
    redis_.with([&](auto& r) { r.set(key, status); });
}

std::optional<std::string>
PolicyCounterConfigStore::get_status(const std::string& policy_counter_id) {
    const auto key = policy_counter_config_key(policy_counter_id);
    const auto value = redis_.with([&](auto& r) { return r.get(key); });
    if (!value) {
        return std::nullopt;
    }
    return std::make_optional(*value);
}

std::optional<QuotaHistorySnapshot> QuotaFeatureStore::get(const std::string& supi,
                                                           std::int64_t rating_group) {
    const auto key = quota_feature_key(redis_, supi, rating_group);
    std::vector<sw::redis::OptionalString> values;
    redis_.with(
        [&](auto& r) { r.hmget(key, {"u1", "u2", "u3", "ts", "g"}, std::back_inserter(values)); });
    // hmget returns one entry per requested field, nullopt when unset -- a hash with no "u1" at
    // all means this SUPI+ratingGroup has never reported usage before (real cold start).
    // sw::redis::Optional<T> is redis-plus-plus's own pre-C++17 Optional, not std::optional --
    // real, disclosed API mismatch found via actual compilation: it has `explicit operator
    // bool()`/`operator*()`, not `.has_value()`.
    if (!values[0]) {
        return std::nullopt;
    }
    QuotaHistorySnapshot snapshot;
    for (const std::size_t idx : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
        if (values[idx]) {
            snapshot.recentUsedVolumes.push_back(std::stod(*values[idx]));
        }
    }
    if (values[3]) {
        snapshot.lastInvocationUnixSec = std::stoll(*values[3]);
    }
    if (values[4]) {
        snapshot.lastGrantedTotalVolume = std::stod(*values[4]);
    }
    return snapshot;
}

void QuotaFeatureStore::record_usage(const std::string& supi,
                                     std::int64_t rating_group,
                                     double used_total_volume,
                                     std::optional<double> granted_total_volume,
                                     std::int64_t invocation_unix_sec) {
    const auto key = quota_feature_key(redis_, supi, rating_group);
    // Shift the rolling window: this request's own used_total_volume becomes the new "most
    // recent" (u1); the old u1/u2 slide down. Real, disclosed non-atomicity: this is a
    // read-then-write (hmget then hset), same concurrency-simplification level as
    // SpendingLimitSubscriptionStore::update's own check-then-act -- acceptable at this project's
    // real lab scale, not claimed to be race-free under concurrent Updates for the same
    // SUPI+ratingGroup.
    std::vector<sw::redis::OptionalString> prior;
    redis_.with([&](auto& r) { r.hmget(key, {"u1", "u2"}, std::back_inserter(prior)); });

    redis_.with([&](auto& r) {
        r.hset(key, "u1", std::to_string(used_total_volume));
        if (prior[0]) {
            r.hset(key, "u2", *prior[0]);
        }
        if (prior[1]) {
            r.hset(key, "u3", *prior[1]);
        }
        r.hset(key, "ts", std::to_string(invocation_unix_sec));
        if (granted_total_volume.has_value()) {
            r.hset(key, "g", std::to_string(*granted_total_volume));
        }
    });
}

} // namespace chf
