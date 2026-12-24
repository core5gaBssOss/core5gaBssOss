#include "uplink.hpp"

namespace upf::uplink {

namespace {
constexpr std::uint8_t kFlagE = 0x04;
constexpr std::uint8_t kFlagS = 0x02;
constexpr std::uint8_t kFlagPn = 0x01;
constexpr std::uint8_t kPduSessionContainer = 0x85;  // Figure 5.2.1-3
constexpr std::uint8_t kUlPduSessionInformation = 1; // TS 38.415 5.5.2.2, PDU Type 1
} // namespace

Parse parse(std::span<const std::uint8_t> d, Message& out) {
    out = Message{};
    // Figure 5.1-1: version (bits 8-6) 1, PT (bit 5) 1.
    if (d.size() < 8 || (d[0] >> 5) != 1 || (d[0] & 0x10) == 0) {
        return Parse::NotGtpU;
    }
    out.type = d[1];
    const std::size_t length = (static_cast<std::size_t>(d[2]) << 8) | d[3];
    out.teid = (static_cast<std::uint32_t>(d[4]) << 24) | (static_cast<std::uint32_t>(d[5]) << 16) |
               (static_cast<std::uint32_t>(d[6]) << 8) | static_cast<std::uint32_t>(d[7]);
    // Length counts every octet after the first 8 (5.1).
    if (8 + length > d.size()) {
        return Parse::Malformed;
    }
    out.end = 8 + length;
    std::size_t offset = 8;
    std::uint8_t next = 0;
    // The Sequence Number, N-PDU Number and Next Extension Header Type octets are present when
    // any of E, S, PN is set, and each is interpreted only when its own flag is.
    if ((d[0] & (kFlagE | kFlagS | kFlagPn)) != 0) {
        if (length < 4) {
            return Parse::Malformed;
        }
        if ((d[0] & kFlagS) != 0) {
            out.sequence = static_cast<std::uint16_t>((d[8] << 8) | d[9]);
        }
        if ((d[0] & kFlagE) != 0) {
            next = d[11];
        }
        offset = 12;
    }
    // 5.2.1: each extension header is a length octet (in 4-octet units), its content, and the
    // next extension header type in its last octet.
    while (next != 0) {
        if (offset >= out.end) {
            return Parse::Malformed;
        }
        const std::size_t ext_len = 4 * static_cast<std::size_t>(d[offset]);
        if (ext_len == 0 || offset + ext_len > out.end) {
            return Parse::Malformed;
        }
        if (next == kPduSessionContainer) {
            // TS 38.415 Figure 5.5.2.2-1: PDU Type in bits 7-4 of the first octet, QFI in bits
            // 5-0 of the second.
            const auto qfi = static_cast<std::uint8_t>(d[offset + 2] & 0x3F);
            if ((d[offset + 1] >> 4) == kUlPduSessionInformation) {
                out.qfi = qfi;
            } else if ((d[offset + 1] >> 4) == 0) { // DL PDU SESSION INFORMATION, 5.5.2.1
                out.dl_qfi = qfi;
            }
        } else if ((next & 0x80) != 0) {
            // Figure 5.2.1-2: bit 8 set means comprehension is required by the endpoint receiver
            // (10) or by every recipient (11). The PSA UPF is the endpoint receiver.
            return Parse::ComprehensionRequired;
        }
        next = d[offset + ext_len - 1];
        offset += ext_len;
    }
    out.payload_offset = offset;
    return Parse::Ok;
}

std::vector<std::uint8_t> echo_response(std::uint16_t sequence) {
    return {
        0x32, // version 1, PT 1, E 0, S 1, PN 0
        kEchoResponse,
        0x00,
        0x06, // Length: Sequence Number (2), N-PDU Number (1), next type (1), Recovery (2)
        0x00,
        0x00,
        0x00,
        0x00, // TEID all zeroes (5.1)
        static_cast<std::uint8_t>(sequence >> 8),
        static_cast<std::uint8_t>(sequence & 0xFF),
        0x00, // N-PDU Number, not interpreted
        0x00, // no extension header
        14,   // Recovery (Table 8.1-1, TV)
        0x00, // restart counter 0 (8.2)
    };
}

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
