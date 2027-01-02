#pragma once

// The MB-UPF part of this UPF (TS 23.247 V19.3.0 5.3.2.4; they "may be co-located", its NOTE):
// takes the data of a multicast or broadcast session in once and sends it to each base station.
// N4mb as TS 29.244 V19.6.0 5.34.2, N3mb with unicast transport (ADR-1097).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#include "pfcp_core/ie.hpp"
#include "pfcp_core/mbs_ies.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "rate_limiter.hpp"

namespace upf::mbs {

struct Settings {
    pfcp_core::mbs::Ipv4 advertised{}; // in the tunnel that the maker of the data sends to
    pfcp_core::mbs::Ipv4 bind{};
    std::uint16_t first_port = 0; // of the ingress tunnels, one for each session
    std::size_t most = 0;         // sessions; 0: this UPF is no MB-UPF
    std::size_t most_stations = 0;
    int receive_buffer_octets = 0;
};

// True when the IEs of a Session Establishment Request are of an MBS session.
bool is_mbs_session(const std::vector<std::uint8_t>& ies);

class Sessions {
public:
    explicit Sessions(Settings settings);
    ~Sessions();
    Sessions(const Sessions&) = delete;
    Sessions& operator=(const Sessions&) = delete;

    bool owns(std::uint64_t seid) const;

    // The IEs of the answers, with the Cause; establish() without Node ID and F-SEID, which its
    // caller adds when `accepted`.
    struct Answer {
        bool accepted = false;
        std::vector<std::uint8_t> ies;
    };
    Answer establish(std::uint64_t seid, const std::vector<std::uint8_t>& ies);
    Answer modify(std::uint64_t seid, const std::vector<std::uint8_t>& ies);
    Answer remove(std::uint64_t seid);

    struct Counts {
        std::uint64_t packets_in = 0;
        std::uint64_t octets_in = 0;
        std::uint64_t packets_out = 0; // one for each base station
        std::uint64_t octets_out = 0;
        std::uint64_t dropped = 0; // no rule, no station yet, or over the rate
    };
    Counts counts() const;
    std::size_t size() const;

private:
    struct Pdr {
        std::uint32_t precedence = 0;
        std::vector<pfcp_core::IpFilterRule> filters; // empty: each packet
        std::uint32_t far = 0;
        std::optional<std::uint32_t> qer;
        std::vector<std::uint32_t> urrs;
    };
    struct Far {
        bool sends = false;
        std::map<std::uint16_t, pfcp_core::mbs::Station> stations;
    };
    struct Qer {
        std::uint8_t qfi = 0;
        bool closed = false;
        bool numbered = false;
        std::uint32_t next_number = 0;
    };
    struct Urr {
        std::uint64_t octets = 0;
        std::uint32_t reports = 0;
    };
    struct Session {
        ~Session();
        int socket = -1;
        bool removed = false;                     // run() can still hold it
        std::optional<pfcp_core::mbs::Ssm> group; // joined; its packets come without a tunnel
        std::uint16_t port = 0;
        std::map<std::uint16_t, Pdr> pdrs;
        std::map<std::uint32_t, Far> fars;
        std::map<std::uint32_t, Qer> qers;
        std::map<std::uint32_t, Urr> urrs;
        RateLimiter rates; // by QER ID
    };

    // False: a rule cannot be read or names one that is not there. With the lock.
    bool apply(Session& session, const std::vector<pfcp_core::Ie>& ies) const;
    bool open(Session& session, const pfcp_core::mbs::Control& control, std::uint16_t wanted_port);
    static std::vector<std::uint8_t>
    usage(std::uint32_t id, Urr& urr, const std::vector<std::uint8_t>& trigger);
    void forward(Session& session, std::span<const std::uint8_t> packet);
    void run();
    void wake() const;

    const Settings settings_;
    int out_ = -1; // the data goes to the base stations from here
    int wake_ = -1;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::shared_ptr<Session>> sessions_;
    Counts counts_;
    std::atomic<bool> ends_ = false;
    std::thread thread_;
};

} // namespace upf::mbs
