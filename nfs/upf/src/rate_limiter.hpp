#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

// Private to nfs/upf. ADR-0846: the Maximum Bitrate of the session's QER (TS 29.244 8.2.8), which
// is how the SMF gives the UPF the Session-AMBR (TS 23.501 5.8.2.7: a QER referenced by the PDRs of
// the PDU session). TS 23.501 5.7.1.8: "UL and DL Session-AMBR shall be enforced by the UPF".
//
// One token bucket per session and direction, for the userspace packet paths (downlink.hpp,
// uplink.hpp). It holds one second at the configured rate, as the XDP program's uplink bucket does,
// and never less than one 1500-octet packet, so that a very low rate still passes a packet now and
// then instead of none. A rate of 0 is no limit. What a QoS flow with a QER of its own carries is
// not checked here (the caller decides): the Session-AMBR does not apply to GBR flows (5.7.2.6).
// ADR-0879: also the Maximum Bitrate of each service data flow. The key is the caller's: the TEID
// for a session, the TEID and the QER ID for a flow.
namespace upf {

class RateLimiter {
public:
    enum class Direction { Uplink, Downlink };

    // Create QER: both directions, starting with full buckets.
    void set(std::uint64_t key, std::uint64_t ul_kbps, std::uint64_t dl_kbps) {
        const std::lock_guard lock(mutex_);
        sessions_[key] = Session{full(ul_kbps), full(dl_kbps)};
    }

    // Update QER with a Maximum Bitrate: the new rates, at once. What was left in a bucket stays,
    // at most what the new rate allows, so that a throttled session does not go on at its old
    // speed.
    void update(std::uint64_t key, std::uint64_t ul_kbps, std::uint64_t dl_kbps) {
        const std::lock_guard lock(mutex_);
        const auto [it, inserted] = sessions_.try_emplace(key);
        if (inserted) {
            it->second = Session{full(ul_kbps), full(dl_kbps)};
            return;
        }
        change(it->second.ul, ul_kbps);
        change(it->second.dl, dl_kbps);
    }

    // Remove QER, or the end of the session.
    void remove(std::uint64_t key) {
        const std::lock_guard lock(mutex_);
        sessions_.erase(key);
    }

    // True when a packet of `octets` may pass now; it is then charged to the bucket. `now_ns` is
    // from a clock that does not go backwards.
    bool allow(std::uint64_t key, Direction direction, std::uint64_t octets, std::uint64_t now_ns) {
        const std::lock_guard lock(mutex_);
        const auto it = sessions_.find(key);
        if (it == sessions_.end()) {
            return true;
        }
        Bucket& b = direction == Direction::Uplink ? it->second.ul : it->second.dl;
        if (b.kbps == 0) {
            return true;
        }
        if (b.last_ns.has_value() && now_ns > *b.last_ns) {
            const double elapsed_s = static_cast<double>(now_ns - *b.last_ns) / 1e9;
            b.octets =
                std::min(capacity(b.kbps),
                         b.octets + elapsed_s * static_cast<double>(b.kbps) * kOctetsPerKbit);
        }
        b.last_ns = now_ns;
        const auto size = static_cast<double>(octets);
        if (b.octets < size) {
            return false;
        }
        b.octets -= size;
        return true;
    }

private:
    static constexpr double kOctetsPerKbit = 125.0;
    static constexpr double kMinimumOctets = 1500.0;

    struct Bucket {
        std::uint64_t kbps = 0;
        double octets = 0;
        std::optional<std::uint64_t> last_ns;
    };
    struct Session {
        Bucket ul;
        Bucket dl;
    };

    static double capacity(std::uint64_t kbps) {
        return std::max(kMinimumOctets, static_cast<double>(kbps) * kOctetsPerKbit);
    }
    static Bucket full(std::uint64_t kbps) { return Bucket{kbps, capacity(kbps), std::nullopt}; }
    static void change(Bucket& b, std::uint64_t kbps) {
        if (b.kbps == 0) { // had no limit, so nothing was measured
            b = full(kbps);
            return;
        }
        b.kbps = kbps;
        b.octets = std::min(b.octets, capacity(kbps));
    }

    std::mutex mutex_;
    std::unordered_map<std::uint64_t, Session> sessions_;
};

} // namespace upf
