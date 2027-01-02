#pragma once

// The group identities (TMGI) that this MB-SMF gives out for a time: TS 23.247 V19.3.0 6.1 and
// 7.1.1, TS 29.532 V19.3.0 5.2 (ADR-1094).

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"

namespace mbsmf {

using Time = std::chrono::sys_seconds;

struct Refusal {
    int status = 0;
    std::string cause; // of TS 29.532 or TS 29.500
    std::string why;
};

// A run of MBS Service IDs of one network; both ends belong to it.
struct TmgiRange {
    std::string mcc, mnc;
    std::uint32_t first = 0, last = 0;
};

// The setting `tmgi_ranges`; the error says what is wrong.
tl::expected<std::vector<TmgiRange>, std::string> parse_ranges(const nlohmann::json& setting);

// TmgiRange of TS 29.510 by key, for the profile at the NRF.
nlohmann::json ranges_for_nrf(const std::vector<TmgiRange>& ranges, const std::string& nid);

class Tmgis {
public:
    struct Limits {
        std::chrono::seconds lifetime{};
        std::size_t most = 0;              // of all consumers
        std::size_t most_per_consumer = 0; // of one network function
    };
    struct Given {
        nlohmann::json tmgis; // array(Tmgi)
        Time until;
    };

    // Reads what an earlier start gave out. Throws when that cannot be read.
    Tmgis(nf_config::StateMap& kept, std::vector<TmgiRange> ranges, Limits limits);

    void set(const Limits& limits); // for what is given out or refreshed from now on

    // `number` new ones or none. An identity that was given back is used again as late as possible.
    tl::expected<Given, Refusal> allocate(const std::string& consumer, int number, Time now);
    // All of `tmgis` get a new lifetime, or none.
    tl::expected<Given, Refusal> refresh(const nlohmann::json& tmgis, Time now);
    // All of `tmgis` are given back, or none.
    std::optional<Refusal> deallocate(const nlohmann::json& tmgis, Time now);
    void deallocate_all(const std::string& consumer, Time now);

    std::size_t in_use(Time now);
    // Until when it is given out; nothing: it is not.
    std::optional<Time> until(const nlohmann::json& tmgi, Time now);
    // A new lifetime for one that no consumer knows of, when half of the old one is over.
    void keep(const nlohmann::json& tmgi, Time now);

private:
    struct One {
        nlohmann::json tmgi;
        std::string consumer;
        Time until;
    };
    std::string key_of(const nlohmann::json& tmgi) const;
    nlohmann::json at(std::uint64_t position) const;
    void hold(const std::string& key, One one); // new, or with a new end
    void drop(const std::string& key);
    void drop_expired(Time now);
    // The keys of `tmgis`; a refusal when one of them is not held.
    tl::expected<std::set<std::string>, Refusal> held(const nlohmann::json& tmgis) const;

    nf_config::StateMap& kept_;
    const std::vector<TmgiRange> ranges_;
    std::uint64_t size_ = 0; // of all ranges together
    std::mutex mutex_;       // of everything below
    Limits limits_;
    std::uint64_t next_ = 0; // the position after the last one given out
    std::map<std::string, One> given_;
    std::set<std::pair<Time, std::string>> ends_;
    std::map<std::string, std::size_t> per_consumer_;
};

} // namespace mbsmf
