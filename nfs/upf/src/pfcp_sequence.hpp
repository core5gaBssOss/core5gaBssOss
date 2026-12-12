// UPF: allocation of the PFCP header Sequence Number for the messages the UPF originates
// (Session Report Request). TS 29.244 7.2.2.2/7.2.2.3: the Sequence Number is 3 octets, so the
// counter wraps within 1..0xFFFFFF; libs/pfcp-core encode_header writes only the low 24 bits, and
// an unwrapped 32-bit counter would leave the value it compares against (the one in the response)
// out of step with the encoded one after 2^24 requests. Same rule as the SMF's PfcpPeer (ADR-0758);
// this one is ADR-0759.
#pragma once

#include <atomic>
#include <cstdint>

namespace upf {

inline constexpr std::uint32_t kMaxPfcpSequenceNumber = 0xFFFFFF;

// Returns the next Sequence Number and advances `counter`, wrapping from 0xFFFFFF back to 1.
// A `counter` outside 1..0xFFFFFF is treated as 1. Safe to call from several threads.
inline std::uint32_t allocate_pfcp_sequence_number(std::atomic<std::uint32_t>& counter) {
    std::uint32_t current = counter.load();
    std::uint32_t value = 0;
    std::uint32_t next = 0;
    do {
        value = (current == 0 || current > kMaxPfcpSequenceNumber) ? 1 : current;
        next = value >= kMaxPfcpSequenceNumber ? 1 : value + 1;
    } while (!counter.compare_exchange_weak(current, next));
    return value;
}

} // namespace upf
