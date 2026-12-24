#include "uplink.hpp"

namespace upf::uplink {

void SessionTable::add(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    gate_closed_by_teid_.try_emplace(teid, false);
}

void SessionTable::set_gate_closed(std::uint32_t teid, bool closed) {
    std::lock_guard lock(mutex_);
    const auto it = gate_closed_by_teid_.find(teid);
    if (it != gate_closed_by_teid_.end()) {
        it->second = closed;
    }
}

void SessionTable::remove(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    gate_closed_by_teid_.erase(teid);
}

Outcome SessionTable::route(std::span<const std::uint8_t> datagram, Message& msg) const {
    switch (parse(datagram, msg)) {
        case Parse::NotGtpU:
            return Outcome::NotGtpU;
        case Parse::Malformed:
            return Outcome::Malformed;
        case Parse::ComprehensionRequired:
            return Outcome::ComprehensionRequired;
        case Parse::Ok:
            break;
    }
    if (msg.type == kEchoRequest) {
        // 5.1: the S flag is 1 in an Echo Request; without it there is no sequence to copy.
        return msg.sequence.has_value() ? Outcome::EchoRequest : Outcome::Malformed;
    }
    if (msg.type != kGpdu) {
        return Outcome::NotGpdu;
    }
    std::lock_guard lock(mutex_);
    const auto it = gate_closed_by_teid_.find(msg.teid);
    if (it == gate_closed_by_teid_.end()) {
        return Outcome::UnknownTeid;
    }
    if (it->second) {
        return Outcome::GateClosed;
    }
    if (msg.payload_offset >= msg.end) {
        return Outcome::Empty;
    }
    return Outcome::Forwarded;
}

std::size_t SessionTable::sessions() const {
    std::lock_guard lock(mutex_);
    return gate_closed_by_teid_.size();
}

} // namespace upf::uplink
