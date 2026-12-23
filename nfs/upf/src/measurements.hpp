#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "uplink.hpp"

// ADR-0654: the UPF's TS 28.552 V19.9.0 user-plane measurements, counted by the datapath threads
// and read by the OpenTelemetry callbacks in main.cpp. Header-only and free of I/O, so the counting
// rules are unit-testable without CAP_NET_ADMIN, a TUN device or a socket.
//
//   5.4.1.1 GTP.InDataPktN3UPF   "Reception by the UPF of a GTP-U data PDU on the N3 interface"
//   5.4.1.2 GTP.OutDataPktN3UPF  "Transmission by the UPF of a GTP-U data PDU ... to the (R)AN"
//   5.4.1.3 GTP.InDataOctN3UPF   octets of those incoming GTP data packets
//   5.4.1.4 GTP.OutDataOctN3UPF  octets of those outgoing GTP data packets
//   5.4.2.1 IP.N6IncLinkUsage    PDU-layer incoming link usage of N6 (RFC 5136 link usage)
//   5.4.2.2 IP.N6OutLinkUsage    PDU-layer outgoing link usage of N6
//
// Octets of a GTP data packet are the GTP-U message: the GTP-U header (with any optional fields
// and extension headers) plus the T-PDU, without the UDP and IP headers. TS 28.552 does not say
// which layers the octets include; this choice is disclosed in ADR-0654. N6 link usage is exported
// as cumulative octet counters (the IP packets written to and read from the N6-facing TUN device);
// a link usage over a granularity period is their rate, which the metrics backend computes.
namespace upf::meas {

struct Snapshot {
    std::uint64_t n3_in_pkts = 0;
    std::uint64_t n3_in_octets = 0;
    std::uint64_t n3_out_pkts = 0;
    std::uint64_t n3_out_octets = 0;
    std::uint64_t n6_in_octets = 0;
    std::uint64_t n6_out_octets = 0;
    std::uint64_t dl_buffered_pkts = 0; // ADR-0863, from downlink::RuleTable
    std::uint64_t dl_buffer_discarded_pkts = 0;
    std::uint64_t n3_rx_dropped_pkts = 0; // ADR-0866: lost in the N3 socket's receive buffer
};

// TS 28.552 5.4.1.1 a): GTP data PDUs "accepted and processed by the GTP-U protocol entity". A
// G-PDU that parsed counts whether or not it was then forwarded (an unknown TEID, a closed gate, an
// empty T-PDU are the UPF's decisions about an accepted PDU). A datagram that is not GTP-U, is
// malformed, carries a comprehension-required extension header the UPF does not support, or is a
// signalling message (Echo, Error Indication, End Marker) is not a data PDU and does not count.
inline bool counts_as_n3_data_pdu(uplink::Outcome outcome) {
    switch (outcome) {
        case uplink::Outcome::Forwarded:
        case uplink::Outcome::UnknownTeid:
        case uplink::Outcome::GateClosed:
        case uplink::Outcome::Empty:
            return true;
        case uplink::Outcome::EchoRequest:
        case uplink::Outcome::NotGtpU:
        case uplink::Outcome::Malformed:
        case uplink::Outcome::ComprehensionRequired:
        case uplink::Outcome::NotGpdu:
            return false;
    }
    return false;
}

class Counters {
public:
    void n3_received(std::size_t gtpu_octets) {
        n3_in_pkts_.fetch_add(1, std::memory_order_relaxed);
        n3_in_octets_.fetch_add(gtpu_octets, std::memory_order_relaxed);
    }
    void n3_sent(std::size_t gtpu_octets) {
        n3_out_pkts_.fetch_add(1, std::memory_order_relaxed);
        n3_out_octets_.fetch_add(gtpu_octets, std::memory_order_relaxed);
    }
    void n6_received(std::size_t ip_octets) {
        n6_in_octets_.fetch_add(ip_octets, std::memory_order_relaxed);
    }
    void n6_sent(std::size_t ip_octets) {
        n6_out_octets_.fetch_add(ip_octets, std::memory_order_relaxed);
    }
    Snapshot snapshot() const {
        Snapshot s;
        s.n3_in_pkts = n3_in_pkts_.load(std::memory_order_relaxed);
        s.n3_in_octets = n3_in_octets_.load(std::memory_order_relaxed);
        s.n3_out_pkts = n3_out_pkts_.load(std::memory_order_relaxed);
        s.n3_out_octets = n3_out_octets_.load(std::memory_order_relaxed);
        s.n6_in_octets = n6_in_octets_.load(std::memory_order_relaxed);
        s.n6_out_octets = n6_out_octets_.load(std::memory_order_relaxed);
        return s;
    }

private:
    std::atomic<std::uint64_t> n3_in_pkts_{0};
    std::atomic<std::uint64_t> n3_in_octets_{0};
    std::atomic<std::uint64_t> n3_out_pkts_{0};
    std::atomic<std::uint64_t> n3_out_octets_{0};
    std::atomic<std::uint64_t> n6_in_octets_{0};
    std::atomic<std::uint64_t> n6_out_octets_{0};
};

} // namespace upf::meas
