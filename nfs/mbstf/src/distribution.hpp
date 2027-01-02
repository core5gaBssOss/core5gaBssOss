#pragma once

// One MBS distribution session at work: takes the data of a provider in and sends it to the
// MB-UPF. TS 26.502 V19 6.1 and 6.2, TS 26.517 V19 6 and 7, TS 29.581 V19 6.1.6.2 (ADR-1098).

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "flute.hpp"

namespace mbstf {

using Ipv4 = std::array<std::uint8_t, 4>;
std::optional<Ipv4> ipv4_of(const std::string& text);

// A UDP packet from `from` to `to` with its IPv4 header. TS 23.247: an MBS data packet.
flute::Octets ip_packet(Ipv4 from,
                        Ipv4 to,
                        std::uint16_t port,
                        std::uint16_t number,
                        std::uint8_t dscp,
                        std::span<const std::uint8_t> payload);

// BitRate of TS 29.571, such as "10 Mbps", in bit/s.
std::optional<double> bits_per_second(const std::string& rate);

struct Object {
    flute::File file;
    flute::Octets content;
};
struct Fetched {
    flute::Octets content;
    std::string type;
    std::string etag;
};

class Distribution {
public:
    struct Settings {
        Ipv4 own{};                       // where the data of providers comes to
        std::uint16_t first_port = 31000; // and the ports for it
        std::uint16_t last_port = 31999;
        std::uint16_t symbol_length = 1300;
        std::chrono::milliseconds table_again{2000}; // the file table, while files are sent
        std::chrono::milliseconds carousel{10000};   // an object without repetitionInterval
        std::chrono::seconds silent{30};             // without packets: DATA_INGEST_FAILURE
        std::chrono::seconds fetch_again{10};
        std::size_t most_objects = 100;
    };
    // Gets an object; nothing: it is not there, or too large.
    using Fetch = std::function<std::optional<Fetched>(const std::string& url)>;
    // DistSessionEventType.
    using Tell = std::function<void(const std::string& event)>;

    // `session`: a DistSession that check() took. `port`: of an earlier run, or 0. Throws
    // std::runtime_error when there is no port for its data.
    Distribution(
        nlohmann::json session, Settings settings, std::uint16_t port, Fetch fetch, Tell tell);
    ~Distribution();
    Distribution(const Distribution&) = delete;
    Distribution& operator=(const Distribution&) = delete;

    // Why this MBSTF cannot do it; nothing: it can.
    static std::optional<std::string> check(const nlohmann::json& session);

    void change(const nlohmann::json& session);
    // An object that the provider pushes. False: no session for it, or too many.
    bool push(const std::string& name, Fetched object);
    std::uint16_t port() const { return port_; } // 0: it has none
    std::uint64_t octets_sent() const { return octets_; }
    std::uint64_t packets_dropped() const { return dropped_; }

private:
    using Clock = std::chrono::steady_clock;
    struct Plan; // what the session says, read once
    struct Turn {
        Object object;
        std::chrono::milliseconds again{0}; // 0: once
        Clock::time_point due;
        std::chrono::seconds look_again{0}; // for a newer one; 0: never
        Clock::time_point look_at;
        bool sent = false;
    };

    Plan plan() const;
    bool is_active() const;
    void carry(const std::stop_token& stop);   // packets
    void publish(const std::stop_token& stop); // files
    bool collect(const Plan& plan, Clock::time_point now);
    bool
    take(const std::string& url, std::chrono::milliseconds again, std::chrono::seconds look_again);
    void send(const Plan& plan, std::span<const std::uint8_t> payload, const std::stop_token& stop);
    void
    send_raw(const Plan& plan, std::span<const std::uint8_t> packet, const std::stop_token& stop);
    void send_table(const Plan& plan, const std::stop_token& stop);
    bool rest(const std::stop_token& stop, std::chrono::milliseconds longest); // false: it ends
    void told_once(const std::string& event);

    const Settings settings_;
    const Fetch fetch_;
    const Tell tell_;
    int in_ = -1;  // from the provider
    int out_ = -1; // to the MB-UPF
    std::uint16_t port_ = 0;
    std::atomic<std::uint64_t> octets_{0};
    std::atomic<std::uint64_t> dropped_{0};
    mutable std::mutex mutex_;
    std::condition_variable_any woken_;
    bool awake_ = false;
    nlohmann::json session_;
    std::map<std::string, Fetched> pushed_;
    // Of the thread alone.
    std::string last_event_;
    std::uint16_t number_ = 0; // of IP packets
    std::uint32_t next_toi_ = 1;
    std::uint32_t table_ = 0;
    std::string table_text_;            // without its expiry
    std::map<std::string, Turn> turns_; // by URL
    Clock::time_point manifest_at_;
    bool collected_ = false;
    Clock::time_point free_at_; // when the limit lets the next packet go
    std::jthread worker_;       // last: it uses the others
};

} // namespace mbstf
