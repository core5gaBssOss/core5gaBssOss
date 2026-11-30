#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

// ADR-0646: the URR's volume measurement over both directions (TS 29.244 V19.6.0 5.2.2.2).
//
// The uplink is counted in the kernel: the XDP program adds each decapsulated T-PDU's length to
// its urr_map entry (ADR-0050) and raises a ring-buffer event when the uplink count alone crosses
// the Volume Threshold or Volume Quota. The downlink (ADR-0645) is userspace, so this meter keeps
// the downlink count and decides threshold and quota crossings on the sum, Total = Uplink +
// Downlink, with its own one-shot latches. Every crossing the UPF reports goes through check(),
// whichever side noticed it, so a crossing is reported once even when both the kernel event and a
// userspace check see it.
//
// ADR-0647 adds a second uplink path, the userspace N3 receive socket, whose T-PDUs the kernel
// never sees: the meter counts those too, and Uplink = the kernel's count + this userspace count.
//
// Pure logic, no BPF map: the caller passes the uplink count it read from urr_map.
namespace upf::usage {

// The three counters of a volume Usage Report (TS 29.244 5.2.2.2, Figure 8.2.44-1), in octets.
struct Volumes {
    std::uint64_t total = 0;
    std::uint64_t uplink = 0;
    std::uint64_t downlink = 0;
    bool operator==(const Volumes&) const = default;
};

// What the meter itself counted for a session.
struct Counts {
    std::uint64_t uplink = 0; // userspace N3 receive path only (ADR-0647)
    std::uint64_t downlink = 0;
    bool operator==(const Counts&) const = default;
};

struct Crossing {
    Volumes volumes;
    bool quota_exhausted = false; // false: Volume Threshold reached
};

// Thread-safe: the PFCP thread provisions, the ring-buffer thread and the downlink thread count
// and check.
class Meter {
public:
    // Create URR (Session Establishment): a fresh measurement, downlink count 0, latches clear.
    // 0 means "not provisioned" for either value, as in the kernel's urr_state.
    void provision(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // Update URR (Session Modification): new values, the counts carried on (TS 29.244 5.2.2.2
    // NOTE 1, the convention ADR-0050 Stage 5 follows for the uplink), latches clear. False when
    // the session has no URR.
    bool update(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // One forwarded downlink T-PDU. False when the session has no URR: its traffic is not
    // measured, as for the uplink.
    bool add_downlink(std::uint32_t teid, std::uint64_t octets);
    // One uplink T-PDU received on the userspace N3 path (ADR-0647). False without a URR.
    bool add_uplink(std::uint32_t teid, std::uint64_t octets);
    // Total = `kernel_uplink_octets` + the meter's own uplink and downlink counts against the
    // session's threshold and quota. The
    // quota is checked first and each is reported once until update() re-arms it, mirroring the
    // kernel's urr_state latches.
    std::optional<Crossing> check(std::uint32_t teid, std::uint64_t kernel_uplink_octets);
    std::optional<Counts> counts(std::uint32_t teid) const;
    // Session Deletion: forgets the session and returns what the meter counted.
    std::optional<Counts> remove(std::uint32_t teid);

private:
    struct State {
        std::uint64_t volume_threshold = 0;
        std::uint64_t volume_quota = 0;
        std::uint64_t downlink_octets = 0;
        std::uint64_t uplink_octets = 0; // userspace N3 path only
        bool threshold_reported = false;
        bool quota_reported = false;
    };
    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t, State> sessions_;
};

} // namespace upf::usage
