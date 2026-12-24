#include "downlink.hpp"

#include <iterator>
#include <utility>

namespace upf::downlink {

std::optional<Ipv4> ipv4_destination(std::span<const std::uint8_t> packet) {
    // RFC 791 3.1: version in the high nibble of octet 0, IHL (32-bit words) in the low nibble,
    // destination address at octets 16-19.
    constexpr std::size_t kMinHeader = 20;
    if (packet.size() < kMinHeader || (packet[0] >> 4) != 4 || (packet[0] & 0x0F) < 5) {
        return std::nullopt;
    }
    return Ipv4{packet[16], packet[17], packet[18], packet[19]};
}

std::vector<std::uint8_t>
encapsulate(std::uint32_t teid, std::uint8_t qfi, std::span<const std::uint8_t> tpdu, bool uplink) {
    // TS 29.281 V19.2.0 5.1: Length counts every octet after the first 8, so the Sequence Number,
    // N-PDU Number and Next Extension Header Type octets (present because E = 1) and the extension
    // header itself are included.
    constexpr std::uint8_t kFlags = 0x34;               // version 1, PT 1, spare 0, E 1, S 0, PN 0
    constexpr std::uint8_t kGpdu = 0xFF;                // Table 6.1-1, G-PDU
    constexpr std::uint8_t kPduSessionContainer = 0x85; // Figure 5.2.1-3
    constexpr std::size_t kOptionalFields = 4; // Sequence Number (2), N-PDU (1), next type (1)
    constexpr std::size_t kContainer = 4;      // Figure 5.2.2.7-1 with n = 1
    const std::size_t length = kOptionalFields + kContainer + tpdu.size();

    std::vector<std::uint8_t> out;
    out.reserve(8 + length);
    out.push_back(kFlags);
    out.push_back(kGpdu);
    out.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(length & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((teid >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(teid & 0xFF));
    out.push_back(0x00); // Sequence Number, not interpreted (S = 0)
    out.push_back(0x00);
    out.push_back(0x00); // N-PDU Number, not interpreted (PN = 0)
    out.push_back(kPduSessionContainer);
    // Figure 5.2.2.7-1: length in 4-octet units, then the TS 38.415 frame, then the next type.
    out.push_back(0x01);
    out.push_back(uplink ? 0x10 : 0x00);                  // PDU Type 1 or 0 (bits 7-4), the flags 0
    out.push_back(static_cast<std::uint8_t>(qfi & 0x3F)); // PPP 0, RQI 0, QFI (bits 5-0)
    out.push_back(0x00);                                  // no further extension header
    out.insert(out.end(), tpdu.begin(), tpdu.end());
    return out;
}

std::uint32_t RuleTable::key(const Ipv4& a) {
    return (static_cast<std::uint32_t>(a[0]) << 24) | (static_cast<std::uint32_t>(a[1]) << 16) |
           (static_cast<std::uint32_t>(a[2]) << 8) | static_cast<std::uint32_t>(a[3]);
}

void RuleTable::set_target(std::uint32_t session_teid,
                           Ipv4 ue_ipv4,
                           std::uint32_t gnb_teid,
                           Ipv4 gnb_ipv4) {
    std::lock_guard lock(mutex_);
    auto& s = sessions_[session_teid];
    if (s.target.has_value()) {
        session_by_ue_ip_.erase(key(s.target->ue_ipv4));
    }
    s.target = Target{ue_ipv4, gnb_teid, gnb_ipv4};
    s.action = Action::Forward;
    s.reported_ms.reset();
    session_by_ue_ip_[key(ue_ipv4)] = session_teid;
}

void RuleTable::set_qfi(std::uint32_t session_teid, std::uint8_t qfi) {
    std::lock_guard lock(mutex_);
    sessions_[session_teid].qfi = static_cast<std::uint8_t>(qfi & 0x3F);
}

void RuleTable::set_gate_closed(std::uint32_t session_teid, bool closed) {
    std::lock_guard lock(mutex_);
    sessions_[session_teid].gate_closed = closed;
}

void RuleTable::remove(std::uint32_t session_teid) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    if (it == sessions_.end()) {
        return;
    }
    if (it->second.target.has_value()) {
        const auto ip = session_by_ue_ip_.find(key(it->second.target->ue_ipv4));
        if (ip != session_by_ue_ip_.end() && ip->second == session_teid) {
            session_by_ue_ip_.erase(ip);
        }
    }
    discard_locked(it->second);
    with_waiting_.erase(session_teid);
    sessions_.erase(it);
}

void RuleTable::set_buffer_limits(const BufferLimits& limits) {
    std::lock_guard lock(mutex_);
    limits_ = limits;
}

void RuleTable::set_rule_ids(std::uint32_t session_teid,
                             std::uint16_t pdr_id,
                             std::uint32_t far_id) {
    std::lock_guard lock(mutex_);
    auto& s = sessions_[session_teid];
    s.pdr_id = pdr_id;
    s.far_id = far_id;
}

bool RuleTable::set_action(std::uint32_t session_teid,
                           std::uint32_t far_id,
                           Action action,
                           bool notify) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    if (it == sessions_.end() || it->second.far_id != far_id) {
        return false;
    }
    auto& s = it->second;
    if (action != s.action) {
        s.reported_ms.reset();
    }
    s.action = action;
    s.notify = notify;
    if (action == Action::Drop) { // TS 23.502 4.2.3.3 step 3c
        discard_locked(s);
        with_waiting_.erase(session_teid);
    }
    return true;
}

void RuleTable::discard_locked(Session& s) {
    for (const auto& w : s.waiting) {
        stats_.octets -= w.packet.size();
        ++stats_.discarded;
    }
    s.waiting.clear();
}

void RuleTable::discard_old_locked(Session& s, std::uint64_t now_ms) {
    while (!s.waiting.empty() && now_ms - s.waiting.front().since_ms >= limits_.max_age_ms) {
        stats_.octets -= s.waiting.front().packet.size();
        ++stats_.discarded;
        s.waiting.pop_front();
    }
}

std::optional<std::uint16_t> RuleTable::buffer(std::uint32_t session_teid,
                                               std::span<const std::uint8_t> packet,
                                               std::uint64_t now_ms,
                                               std::optional<std::uint8_t> anchor_qfi) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    if (it == sessions_.end() || it->second.action == Action::Drop) {
        return std::nullopt;
    }
    auto& s = it->second;
    discard_old_locked(s, now_ms);
    if (s.waiting.size() >= limits_.packets_per_session ||
        stats_.octets + packet.size() > limits_.total_octets) {
        ++stats_.discarded;
    } else {
        s.waiting.push_back({now_ms, {packet.begin(), packet.end()}, anchor_qfi});
        with_waiting_.insert(session_teid);
        stats_.octets += packet.size();
        ++stats_.buffered;
    }
    // Also when it found no room: the UE has to be paged all the same.
    const bool due =
        !s.reported_ms.has_value() ||
        (limits_.report_again_ms > 0 && now_ms - *s.reported_ms >= limits_.report_again_ms);
    if (s.action != Action::Buffer || !s.notify || !due) {
        return std::nullopt;
    }
    s.reported_ms = now_ms;
    return s.pdr_id;
}

bool RuleTable::next_released(std::vector<std::uint8_t>& packet,
                              Forward& out,
                              std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (auto teid = with_waiting_.begin(); teid != with_waiting_.end();) {
        auto& s = sessions_.at(*teid);
        if (s.action != Action::Forward || !s.target.has_value()) {
            ++teid;
            continue;
        }
        discard_old_locked(s, now_ms);
        if (s.waiting.empty()) {
            teid = with_waiting_.erase(teid);
            continue;
        }
        packet = std::move(s.waiting.front().packet);
        const auto anchor_qfi = s.waiting.front().anchor_qfi;
        const auto qfi = anchor_qfi.value_or(s.qfi);
        s.waiting.pop_front();
        stats_.octets -= packet.size();
        out = Forward{s.target->gnb_ipv4,
                      encapsulate(s.target->gnb_teid, qfi, packet),
                      *teid,
                      s.target->gnb_teid,
                      qfi,
                      anchor_qfi.has_value()};
        if (s.waiting.empty()) {
            with_waiting_.erase(teid);
        }
        return true;
    }
    return false;
}

void RuleTable::expire(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (auto teid = with_waiting_.begin(); teid != with_waiting_.end();) {
        auto& s = sessions_.at(*teid);
        discard_old_locked(s, now_ms);
        teid = s.waiting.empty() ? with_waiting_.erase(teid) : std::next(teid);
    }
}

RuleTable::BufferStats RuleTable::buffer_stats() const {
    std::lock_guard lock(mutex_);
    return stats_;
}

Outcome RuleTable::route(std::span<const std::uint8_t> packet, std::optional<Forward>& out) const {
    out.reset();
    const auto dst = ipv4_destination(packet);
    if (!dst.has_value()) {
        return Outcome::NotIpv4;
    }
    std::lock_guard lock(mutex_);
    const auto by_ip = session_by_ue_ip_.find(key(*dst));
    if (by_ip == session_by_ue_ip_.end()) {
        return Outcome::NoRule;
    }
    const auto s = sessions_.find(by_ip->second);
    if (s == sessions_.end() || !s->second.target.has_value()) {
        return Outcome::NoTarget;
    }
    if (s->second.gate_closed) {
        return Outcome::GateClosed;
    }
    if (s->second.action == Action::Drop) {
        return Outcome::Discarded;
    }
    out = Forward{s->second.target->gnb_ipv4,
                  encapsulate(s->second.target->gnb_teid, s->second.qfi, packet),
                  by_ip->second,
                  s->second.target->gnb_teid,
                  s->second.qfi};
    // Behind the packets that still wait, or the UE gets them in the wrong order.
    if (s->second.action == Action::Buffer || !s->second.waiting.empty()) {
        return Outcome::Buffering;
    }
    return Outcome::Forwarded;
}

std::size_t RuleTable::sessions() const {
    std::lock_guard lock(mutex_);
    return sessions_.size();
}

} // namespace upf::downlink
