#include "credit_sessions.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <iterator>
#include <unordered_map>

#include "charging_engine.hpp"

namespace chf {

namespace {

// One sorted set of deadlines for all sessions, on one shard (as chf:cdr:active, ADR-0444). A
// session that is being closed is in it as "closing:<ref>".
constexpr const char* kDeadlines = "chf:credit:deadlines";
constexpr const char* kClosing = "closing:";
constexpr int kClaimSeconds = 60;

// KEYS[1] = deadlines; ARGV = ref, deadline.
constexpr const char* kRefresh = R"lua(
if not redis.call('ZSCORE', KEYS[1], ARGV[1]) then return 0 end
redis.call('ZADD', KEYS[1], ARGV[2], ARGV[1])
return 1
)lua";

// KEYS[1] = deadlines; ARGV = ref, closing member, now, end of the claim, expired only.
constexpr const char* kClaim = R"lua(
local open = redis.call('ZSCORE', KEYS[1], ARGV[1])
if open then
  if ARGV[5] == '1' and tonumber(open) > tonumber(ARGV[3]) then return 0 end
  redis.call('ZREM', KEYS[1], ARGV[1])
else
  local claimed = redis.call('ZSCORE', KEYS[1], ARGV[2])
  if not claimed or tonumber(claimed) > tonumber(ARGV[3]) then return 0 end
end
redis.call('ZADD', KEYS[1], ARGV[4], ARGV[2])
return 1
)lua";

std::int64_t now_s() {
    return static_cast<std::int64_t>(std::time(nullptr));
}

std::string session_key(const nf_config::RedisRouter& router, const std::string& ref) {
    return "chf:credit:session:" + router.tag(ref);
}

} // namespace

std::chrono::seconds CreditSessions::deadline(std::int64_t valid_seconds) const {
    // Longer than a day is no reason to hold money for more than two.
    const auto valid = std::chrono::seconds(std::clamp<std::int64_t>(valid_seconds, 0, 86400));
    return 2 * std::max(validity_, valid);
}

void CreditSessions::open(const std::string& ref, const Session& session) {
    if (validity_.count() <= 0) {
        return;
    }
    const auto key = session_key(redis_, ref);
    const std::unordered_map<std::string, std::string> fields{
        {"node", session.node},
        {"type", session.charging_information_type},
        {"attributes", session.attributes.dump()},
        {"sequence", std::to_string(session.sequence)}};
    redis_.with([&](auto& r) { r.hset(key, fields.begin(), fields.end()); });
    redis_.with([&](auto& r) {
        r.zadd(kDeadlines, ref, static_cast<double>(now_s() + deadline(0).count()));
    });
}

bool CreditSessions::refresh(const std::string& ref,
                             std::int64_t sequence,
                             std::int64_t valid_seconds) {
    if (validity_.count() <= 0) {
        return true;
    }
    const std::array<std::string, 1> keys{kDeadlines};
    const std::array<std::string, 2> args{
        ref, std::to_string(now_s() + deadline(valid_seconds).count())};
    const bool open = redis_.with([&](auto& r) {
        return r.template eval<long long>(
            kRefresh, keys.begin(), keys.end(), args.begin(), args.end());
    }) == 1;
    if (open) {
        const auto key = session_key(redis_, ref);
        redis_.with([&](auto& r) { r.hset(key, "sequence", std::to_string(sequence)); });
    }
    return open;
}

bool CreditSessions::claim(const std::string& ref, bool expired_only) {
    if (validity_.count() <= 0) {
        return true;
    }
    const auto now = now_s();
    const std::array<std::string, 1> keys{kDeadlines};
    const std::array<std::string, 5> args{ref,
                                          kClosing + ref,
                                          std::to_string(now),
                                          std::to_string(now + kClaimSeconds),
                                          expired_only ? "1" : "0"};
    return redis_.with([&](auto& r) {
        return r.template eval<long long>(
            kClaim, keys.begin(), keys.end(), args.begin(), args.end());
    }) == 1;
}

void CreditSessions::closed(const std::string& ref) {
    if (validity_.count() <= 0) {
        return;
    }
    const auto key = session_key(redis_, ref);
    redis_.with([&](auto& r) { r.del(key); });
    redis_.with([&](auto& r) { r.zrem(kDeadlines, kClosing + ref); });
}

std::vector<std::string> CreditSessions::expired(int limit) {
    std::vector<std::string> refs;
    if (validity_.count() <= 0) {
        return refs;
    }
    sw::redis::LimitOptions first;
    first.count = limit;
    redis_.with([&](auto& r) {
        r.zrangebyscore(kDeadlines,
                        sw::redis::RightBoundedInterval<double>(static_cast<double>(now_s()),
                                                                sw::redis::BoundType::LEFT_OPEN),
                        first,
                        std::back_inserter(refs));
    });
    for (auto& ref : refs) {
        if (ref.starts_with(kClosing)) {
            ref.erase(0, std::string_view(kClosing).size());
        }
    }
    return refs;
}

CreditSessions::Session CreditSessions::get(const std::string& ref) {
    const auto key = session_key(redis_, ref);
    std::unordered_map<std::string, std::string> fields;
    redis_.with([&](auto& r) { r.hgetall(key, std::inserter(fields, fields.end())); });
    Session out;
    out.node = fields["node"];
    out.charging_information_type = fields["type"];
    if (auto attributes = nlohmann::json::parse(fields["attributes"], nullptr, false);
        attributes.is_object()) {
        out.attributes = std::move(attributes);
    }
    if (const auto& sequence = fields["sequence"]; !sequence.empty()) {
        out.sequence = std::stoll(sequence);
    }
    return out;
}

double settle_credit_session(sbi_core::http2::Client& balance_client,
                             ChargingDataStore& sessions,
                             CdrWriter& cdr_writer,
                             RatingDecisionStore& decisions,
                             const std::vector<SettlementInputs>& parts,
                             const UsedUnits& used,
                             const std::string& description,
                             CdrRecord last) {
    const auto& ref = last.charging_data_ref;
    const auto& supi = last.subscriber_identifier;
    const auto reserved = sessions.get_reserved_total(ref);
    const auto debit = settlement_amount(parts);
    const auto currency = sessions.get_reserved_currency(ref);
    if (!supi.empty()) {
        finalize_subscriber_balance(balance_client,
                                    supi,
                                    reserved,
                                    debit,
                                    description,
                                    ref,
                                    sessions.is_postpaid(ref),
                                    sessions.get_counted(ref),
                                    shares_of(parts));
    }
    const auto held = sessions.get_grants(ref);
    const bool included = std::any_of(
        held.groups.begin(), held.groups.end(), [](const auto& g) { return g.included > 0.0; });
    if (included) { // ADR-1006
        settle_included(balance_client, held, supi, ref, description, parts);
    }
    if (reserved > 0.0 || included) { // ADR-0867
        decisions.record(settlement_decision(ref, supi, parts, debit, currency));
    }
    if (used.volume > 0) {
        last.used_total_volume = static_cast<std::uint64_t>(used.volume);
    }
    if (debit > 0.0) { // ADR-0849: the settled cost, as on Nchf
        last.reserved_cost = debit;
        last.reserved_cost_currency = currency;
    }
    for (const auto& each : closing_cdrs(last, closing_shares(parts, used))) {
        cdr_writer.write(each); // ADR-0949: one for each service, as on Nchf
    }
    sessions.release(ref); // after the settlement is safe (ADR-0862)
    return debit;
}

std::size_t close_expired_sessions(CreditSessions& credit_sessions,
                                   sbi_core::http2::Client& balance_client,
                                   ChargingDataStore& sessions,
                                   CdrWriter& cdr_writer,
                                   RatingDecisionStore& decisions,
                                   const std::stop_token& stop) {
    std::size_t count = 0;
    for (const auto& ref : credit_sessions.expired(500)) {
        if (stop.stop_requested()) {
            break;
        }
        if (!credit_sessions.claim(ref, /*expired_only=*/true)) {
            continue; // a request came, or another CHF has it
        }
        if (sessions.is_active(ref)) {
            const auto session = credit_sessions.get(ref);
            const auto used = credit_sessions.usage().total(ref);
            CdrRecord cdr{};
            cdr.charging_data_ref = ref;
            cdr.invocation_sequence_number = session.sequence + 1;
            cdr.service_type = "ConvergedCharging";
            cdr.operation = "Release";
            cdr.subscriber_identifier = sessions.get_supi(ref).value_or("");
            cdr.nf_consumer_node_functionality = session.node;
            cdr.charging_information_type = session.charging_information_type;
            if (const auto payload = session.attributes.find("_chargingInformationPayload");
                payload != session.attributes.end()) {
                cdr.service_charging_information = payload->dump();
            }
            const auto grants = sessions.get_grants(ref);
            if (grants.groups.size() == 1) {
                cdr.rating_group = grants.groups.front().rating_group;
            }
            set_serving_network(cdr, session.attributes);
            cdr.invocation_time_stamp = std::time(nullptr);
            const auto debit = settle_credit_session(balance_client,
                                                     sessions,
                                                     cdr_writer,
                                                     decisions,
                                                     settlement_parts(grants, used),
                                                     used,
                                                     session.node + " session timeout " + ref,
                                                     cdr);
            spdlog::warn("chf: no request came for the {} session {} of {}: closed, {} held, {} "
                         "debited ({} octets, {} s reported)",
                         session.node,
                         ref,
                         cdr.subscriber_identifier,
                         grants.total.reserved,
                         debit,
                         used.volume,
                         used.time);
            ++count;
        }
        credit_sessions.usage().erase(ref);
        credit_sessions.closed(ref);
    }
    return count;
}

} // namespace chf
