#include "usage_meter.hpp"

namespace upf::usage {

void Meter::provision(std::uint32_t teid,
                      std::uint64_t volume_threshold,
                      std::uint64_t volume_quota) {
    std::lock_guard lock(mutex_);
    sessions_[teid] = State{volume_threshold, volume_quota, 0, 0, false, false};
}

bool Meter::update(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.volume_threshold = volume_threshold;
    it->second.volume_quota = volume_quota;
    it->second.threshold_reported = false;
    it->second.quota_reported = false;
    return true;
}

bool Meter::add_downlink(std::uint32_t teid, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.downlink_octets += octets;
    return true;
}

bool Meter::add_uplink(std::uint32_t teid, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.uplink_octets += octets;
    return true;
}

std::optional<Crossing> Meter::check(std::uint32_t teid, std::uint64_t kernel_uplink_octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    State& s = it->second;
    const std::uint64_t uplink = kernel_uplink_octets + s.uplink_octets;
    const Volumes v{uplink + s.downlink_octets, uplink, s.downlink_octets};
    // Same order as gtpu_decap.bpf.c: the quota first, else the threshold.
    if (s.volume_quota != 0 && v.total >= s.volume_quota && !s.quota_reported) {
        s.quota_reported = true;
        // ADR-0669: as in gtpu_decap.bpf.c, the quota report covers a threshold also crossed.
        if (s.volume_threshold != 0 && v.total >= s.volume_threshold) {
            s.threshold_reported = true;
        }
        return Crossing{v, true};
    }
    if (s.volume_threshold != 0 && v.total >= s.volume_threshold && !s.threshold_reported) {
        s.threshold_reported = true;
        return Crossing{v, false};
    }
    return std::nullopt;
}

std::optional<Counts> Meter::counts(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return Counts{it->second.uplink_octets, it->second.downlink_octets};
}

std::optional<Counts> Meter::remove(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    const Counts c{it->second.uplink_octets, it->second.downlink_octets};
    sessions_.erase(it);
    return c;
}

} // namespace upf::usage
