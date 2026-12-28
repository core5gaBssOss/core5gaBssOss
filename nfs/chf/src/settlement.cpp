#include "settlement.hpp"

#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <iterator>
#include <optional>
#include <unordered_map>
#include <utility>

namespace chf {

namespace {

// hash: ChargingDataRef, or "undo:" and the reservation's key -> settlement
constexpr const char* kOpen = "chf:settlement:open";
constexpr long long kPerRound = 200;

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

SettlementOutbox::SettlementOutbox(nf_config::RedisRouter redis,
                                   Send send,
                                   std::chrono::milliseconds retry_interval)
    : redis_(std::move(redis)), send_(std::move(send)), interval_(retry_interval),
      thread_([this] { run(); }) {}

SettlementOutbox::~SettlementOutbox() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

std::string SettlementOutbox::key_of(const std::string& charging_data_ref) {
    // In the session's own content (ChargingDataStore), which outlives its release.
    const auto content = "chf:cdr:content:" + redis_.tag(charging_data_ref);
    return redis_.with([&](auto& r) {
        r.hsetnx(content, "settlement_key", sbi_core::generate_uuid_v4());
        return r.hget(content, "settlement_key").value();
    });
}

void SettlementOutbox::settle(Settlement settlement, const Send& send) {
    settlement.key = key_of(settlement.charging_data_ref);
    write(settlement.charging_data_ref, settlement);
    if (send(settlement)) {
        redis_.with([&](auto& r) { r.hdel(kOpen, settlement.charging_data_ref); });
    } else {
        spdlog::warn("chf: {} is not settled yet, trying again", settlement.charging_data_ref);
    }
}

void SettlementOutbox::undo(const Settlement& settlement) {
    write("undo:" + settlement.key, settlement);
}

void SettlementOutbox::write(const std::string& field, const Settlement& settlement) {
    const nlohmann::json entry{{"ref", settlement.charging_data_ref},
                               {"undo_in_bucket", settlement.undo_in_bucket},
                               {"unit", settlement.unit},
                               {"supi", settlement.supi},
                               {"reserved", settlement.reserved},
                               {"debit", settlement.debit},
                               {"counted", settlement.counted.value_or(settlement.reserved)},
                               {"description", settlement.description},
                               {"key", settlement.key},
                               {"since_ms", now_ms()}};
    redis_.with([&](auto& r) { r.hset(kOpen, field, entry.dump()); });
}

void SettlementOutbox::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        cv_.wait_for(lock, interval_, [this] { return stopping_; });
        if (stopping_) {
            return;
        }
        lock.unlock();
        try {
            retry_open();
        } catch (const std::exception& e) {
            spdlog::warn("chf: open settlements not read: {}", e.what());
        }
        lock.lock();
    }
}

void SettlementOutbox::retry_open() {
    long long cursor = 0;
    do {
        std::unordered_map<std::string, std::string> open;
        cursor = redis_.with([&](auto& r) {
            return r.hscan(kOpen, cursor, kPerRound, std::inserter(open, open.end()));
        });
        for (const auto& [field, text] : open) {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_) {
                    return;
                }
            }
            const auto entry = nlohmann::json::parse(text, nullptr, false);
            if (!entry.is_object()) {
                spdlog::error("chf: unreadable settlement of {}: {}", field, text);
                continue;
            }
            // The request that wrote it may still be at it.
            if (now_ms() - entry.value("since_ms", std::int64_t{0}) < interval_.count()) {
                continue;
            }
            const Settlement settlement{.charging_data_ref = entry.value("ref", ""),
                                        .supi = entry.value("supi", ""),
                                        .reserved = entry.value("reserved", 0.0),
                                        .debit = entry.value("debit", 0.0),
                                        .description = entry.value("description", ""),
                                        .key = entry.value("key", ""),
                                        .undo_in_bucket = entry.value("undo_in_bucket", ""),
                                        .unit = entry.value("unit", ""),
                                        .counted =
                                            entry.value("counted", entry.value("reserved", 0.0))};
            if (!send_(settlement)) {
                return; // the balance system is away: all others would wait for it too
            }
            redis_.with([&, &field = field](auto& r) { r.hdel(kOpen, field); });
            spdlog::info("chf: {} is settled now", field);
        }
    } while (cursor != 0);
}

} // namespace chf
