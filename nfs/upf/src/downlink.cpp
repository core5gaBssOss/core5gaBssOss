#include "downlink.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace upf::downlink {

namespace {

std::uint32_t ipv4_key(const pfcp_core::IpAddress& a) {
    return (static_cast<std::uint32_t>(a.octets[0]) << 24) |
           (static_cast<std::uint32_t>(a.octets[1]) << 16) |
           (static_cast<std::uint32_t>(a.octets[2]) << 8) | a.octets[3];
}

std::uint64_t prefix_key(const pfcp_core::IpAddress& a) {
    std::uint64_t key = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        key = (key << 8) | a.octets[i];
    }
    return key;
}

template <typename Map, typename Key>
void erase_own(Map& map, const Key& key, std::uint32_t session_teid) {
    const auto it = map.find(key);
    if (it != map.end() && it->second == session_teid) {
        map.erase(it);
    }
}

} // namespace

std::optional<pfcp_core::IpAddress> destination_of(std::span<const std::uint8_t> packet) {
    // Both have the version in the high nibble of octet 0. IPv4: header length in 32-bit words in
    // the low nibble, destination at octets 16-19. IPv6: 40 octets, destination at 24-39.
    constexpr std::size_t kIpv4Header = 20;
    constexpr std::size_t kIpv6Header = 40;
    if (packet.size() >= kIpv4Header && (packet[0] >> 4) == 4 && (packet[0] & 0x0F) >= 5) {
        return pfcp_core::IpAddress(Ipv4{packet[16], packet[17], packet[18], packet[19]});
    }
    if (packet.size() >= kIpv6Header && (packet[0] >> 4) == 6) {
        std::array<std::uint8_t, 16> destination{};
        std::copy_n(packet.begin() + 24, destination.size(), destination.begin());
        return pfcp_core::IpAddress(destination);
    }
    return std::nullopt;
}

void SessionByAddress::put(const pfcp_core::UeAddresses& ue, std::uint32_t session_teid) {
    if (ue.ipv4.has_value()) {
        by_ipv4_[ipv4_key(*ue.ipv4)] = session_teid;
    }
    if (ue.ipv6_prefix.has_value()) {
        by_prefix_[prefix_key(*ue.ipv6_prefix)] = session_teid;
    }
}

std::optional<std::uint32_t> SessionByAddress::find(const pfcp_core::IpAddress& address) const {
    const auto look = [](const auto& map, auto key) {
        const auto it = map.find(key);
        return it == map.end() ? std::nullopt : std::optional<std::uint32_t>(it->second);
    };
    return address.v6 ? look(by_prefix_, prefix_key(address)) : look(by_ipv4_, ipv4_key(address));
}

void SessionByAddress::remove(const pfcp_core::UeAddresses& ue, std::uint32_t session_teid) {
    if (ue.ipv4.has_value()) {
        erase_own(by_ipv4_, ipv4_key(*ue.ipv4), session_teid);
    }
    if (ue.ipv6_prefix.has_value()) {
        erase_own(by_prefix_, prefix_key(*ue.ipv6_prefix), session_teid);
    }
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

void RuleTable::set_target(std::uint32_t session_teid,
                           const pfcp_core::UeAddresses& ue,
                           std::uint32_t gnb_teid,
                           Ipv4 gnb_ipv4) {
    std::lock_guard lock(mutex_);
    auto& s = sessions_[session_teid];
    if (s.target.has_value()) {
        session_by_address_.remove(s.target->ue, session_teid);
    }
    s.target = Target{ue, gnb_teid, gnb_ipv4};
    s.action = Action::Forward;
    s.reported_ms.reset();
    session_by_address_.put(ue, session_teid);
}

bool RuleTable::retarget(std::uint32_t session_teid,
                         std::uint32_t far_id,
                         std::uint32_t gnb_teid,
                         Ipv4 gnb_ipv4,
                         bool end_marker) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(session_teid);
    if (it == sessions_.end() || it->second.far_id != far_id) {
        return false;
    }
    if (!it->second.target.has_value()) {
        if (it->second.relay) {
            it->second.target = Target{{}, gnb_teid, gnb_ipv4};
        }
        return it->second.relay;
    }
    auto& target = *it->second.target;
    if (end_marker && (target.gnb_teid != gnb_teid || target.gnb_ipv4 != gnb_ipv4)) {
        end_markers_.push_back({target.gnb_teid, target.gnb_ipv4});
    }
    target.gnb_teid = gnb_teid;
    target.gnb_ipv4 = gnb_ipv4;
    return true;
}

void RuleTable::set_relay(std::uint32_t session_teid, std::uint16_t pdr_id, std::uint32_t far_id) {
    std::lock_guard lock(mutex_);
    auto& s = sessions_[session_teid];
    s.relay = true;
    s.pdr_id = pdr_id;
    s.far_id = far_id;
    s.action = Action::Drop;
}

std::optional<RuleTable::Tunnel> RuleTable::next_end_marker() {
    std::lock_guard lock(mutex_);
    if (end_markers_.empty()) {
        return std::nullopt;
    }
    const auto tunnel = end_markers_.front();
    end_markers_.pop_front();
    return tunnel;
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
        session_by_address_.remove(it->second.target->ue, session_teid);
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
                                               std::optional<std::uint8_t> anchor_qfi,
                                               bool from_smf) {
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
        s.waiting.push_back({now_ms, {packet.begin(), packet.end()}, anchor_qfi, from_smf});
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
        const bool from_smf = s.waiting.front().from_smf;
        const auto qfi = anchor_qfi.value_or(s.qfi);
        s.waiting.pop_front();
        stats_.octets -= packet.size();
        out = Forward{s.target->gnb_ipv4,
                      encapsulate(s.target->gnb_teid, qfi, packet),
                      *teid,
                      s.target->gnb_teid,
                      qfi,
                      anchor_qfi.has_value(),
                      from_smf};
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
    const auto dst = destination_of(packet);
    if (!dst.has_value()) {
        return Outcome::NotIp;
    }
    std::lock_guard lock(mutex_);
    const auto session_teid = session_by_address_.find(*dst);
    return session_teid.has_value() ? route_locked(*session_teid, packet, out) : Outcome::NoRule;
}

Outcome RuleTable::route_session(std::uint32_t session_teid,
                                 std::span<const std::uint8_t> packet,
                                 std::optional<Forward>& out) const {
    out.reset();
    std::lock_guard lock(mutex_);
    return route_locked(session_teid, packet, out);
}

Outcome RuleTable::route_from_anchor(std::uint32_t session_teid,
                                     std::span<const std::uint8_t> packet,
                                     std::optional<Forward>& out) const {
    out.reset();
    const auto dst = destination_of(packet);
    std::lock_guard lock(mutex_);
    const auto s = sessions_.find(session_teid);
    if (s != sessions_.end() && s->second.relay) {
        return route_locked(session_teid, packet, out);
    }
    if (!dst.has_value()) {
        return Outcome::NotIp;
    }
    return session_by_address_.find(*dst) == session_teid ? route_locked(session_teid, packet, out)
                                                          : Outcome::NoRule;
}

Outcome RuleTable::route_locked(std::uint32_t session_teid,
                                std::span<const std::uint8_t> packet,
                                std::optional<Forward>& out) const {
    const auto s = sessions_.find(session_teid);
    if (s == sessions_.end()) {
        return Outcome::NoTarget;
    }
    if (!s->second.target.has_value()) {
        // ADR-0923: a new I-SMF took the session over while the UE is idle, so no gNB had a tunnel
        // here yet. next_released() makes the headers when one has.
        if (!s->second.relay || s->second.action != Action::Buffer) {
            return Outcome::NoTarget;
        }
        out = Forward{{}, {}, session_teid, 0, s->second.qfi};
        return Outcome::Buffering;
    }
    if (s->second.gate_closed) {
        return Outcome::GateClosed;
    }
    if (s->second.action == Action::Drop) {
        return Outcome::Discarded;
    }
    out = Forward{s->second.target->gnb_ipv4,
                  encapsulate(s->second.target->gnb_teid, s->second.qfi, packet),
                  session_teid,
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
