#include "entries.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

#include "aka_crypto/hex.hpp"

namespace ddnmf {
namespace {

using nlohmann::json;
constexpr std::uint32_t kLastId = 65535; // TS 24.554 11.4.2.26

std::int64_t seconds(Entries::Clock::time_point at) {
    return std::chrono::duration_cast<std::chrono::seconds>(at.time_since_epoch()).count();
}
Entries::Clock::time_point at(std::int64_t value) {
    return Entries::Clock::time_point(std::chrono::seconds(value));
}

} // namespace

std::string Entries::name_of(const Key& key) {
    return key.first + ":" + std::to_string(key.second);
}

Entries::Entries(nf_config::StateMap& state,
                 const aka_crypto::Aes256Key& kek,
                 std::size_t most_per_ue)
    : state_(state), kek_(kek), most_per_ue_(most_per_ue) {
    for (const auto& [name, value] : state_.load()) {
        const auto sealed = aka_crypto::from_hex(value);
        const auto opened = sealed ? aka_crypto::aes256gcm_open(kek_, *sealed, name) : std::nullopt;
        const auto kept =
            opened ? json::parse(*opened, nullptr, false) : json(json::value_t::discarded);
        if (!kept.is_object()) {
            // Another key: the phone asks again when its code or filter runs out.
            spdlog::warn("ddnmf: a kept discovery entry cannot be read and is dropped");
            state_.remove(name);
            continue;
        }
        Entry entry;
        entry.supi = kept.at("supi");
        entry.id = kept.at("id");
        entry.announces = kept.at("announces");
        entry.application_id = kept.at("applicationId");
        entry.os_app_id = kept.at("osAppId");
        entry.code = aka_crypto::from_hex<23>(kept.at("code").get<std::string>()).value();
        entry.key = aka_crypto::from_hex<16>(kept.at("key").get<std::string>()).value();
        entry.metadata = kept.at("metadata");
        entry.code_until = at(kept.at("codeUntil"));
        entry.until = at(kept.at("until"));
        const Key key{entry.supi, entry.id};
        if (entry.announces) {
            by_code_.insert_or_assign(with_metadata_index(entry.code, 0), key);
        }
        entries_.insert_or_assign(key, std::move(entry));
    }
    expire();
}

std::optional<Entries::Entry> Entries::get(const std::string& supi, std::uint32_t id) const {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find({supi, id});
    return it == entries_.end() || it->second.until <= Clock::now() ? std::nullopt
                                                                    : std::optional(it->second);
}

std::optional<Entries::Entry> Entries::put(Entry entry) {
    const std::lock_guard lock(mutex_);
    if (entry.id == 0) {
        const auto first = entries_.lower_bound({entry.supi, 0});
        std::size_t count = 0;
        std::uint32_t last = 0;
        for (auto it = first; it != entries_.end() && it->first.first == entry.supi; ++it) {
            ++count;
            last = it->first.second;
        }
        if (count >= most_per_ue_) {
            return std::nullopt;
        }
        entry.id = last + 1;
        if (last == kLastId) {
            for (entry.id = 1; entries_.contains({entry.supi, entry.id}); ++entry.id) {
            }
        }
    }
    const Key key{entry.supi, entry.id};
    const auto name = name_of(key);
    const auto text = json{{"supi", entry.supi},
                           {"id", entry.id},
                           {"announces", entry.announces},
                           {"applicationId", entry.application_id},
                           {"osAppId", entry.os_app_id},
                           {"code", aka_crypto::to_hex(entry.code)},
                           {"key", aka_crypto::to_hex(entry.key)},
                           {"metadata", entry.metadata},
                           {"codeUntil", seconds(entry.code_until)},
                           {"until", seconds(entry.until)}}
                          .dump();
    const auto sealed = aka_crypto::aes256gcm_seal(
        kek_, std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()), name);
    if (!sealed) {
        throw std::runtime_error("AES-256-GCM failed");
    }
    state_.put(name, aka_crypto::to_hex(*sealed));
    if (const auto old = entries_.find(key); old != entries_.end() && old->second.announces) {
        by_code_.erase(with_metadata_index(old->second.code, 0));
    }
    if (entry.announces) {
        by_code_.insert_or_assign(with_metadata_index(entry.code, 0), key);
    }
    entries_.insert_or_assign(key, entry);
    return entry;
}

void Entries::drop(std::map<Key, Entry>::iterator it) {
    state_.remove(name_of(it->first));
    if (it->second.announces) {
        by_code_.erase(with_metadata_index(it->second.code, 0));
    }
    entries_.erase(it);
}

void Entries::remove(const std::string& supi, std::uint32_t id) {
    const std::lock_guard lock(mutex_);
    if (const auto it = entries_.find({supi, id}); it != entries_.end()) {
        drop(it);
    }
}

std::optional<Entries::Entry> Entries::announcement_of(const Code& code) const {
    const std::lock_guard lock(mutex_);
    const auto key = by_code_.find(with_metadata_index(code, 0));
    if (key == by_code_.end()) {
        return std::nullopt;
    }
    const auto& entry = entries_.at(key->second);
    return entry.until <= Clock::now() ? std::nullopt : std::optional(entry);
}

bool Entries::announced(const std::string& application_id) const {
    const auto now = Clock::now();
    const std::lock_guard lock(mutex_);
    return std::ranges::any_of(by_code_, [&](const auto& one) {
        const auto& entry = entries_.at(one.second);
        return entry.application_id == application_id && entry.code_until > now;
    });
}

void Entries::expire() {
    const auto now = Clock::now();
    const std::lock_guard lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto one = it++;
        if (one->second.until <= now) {
            drop(one);
        }
    }
}

} // namespace ddnmf
