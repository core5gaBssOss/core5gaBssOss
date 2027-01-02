#pragma once

// The information elements of multicast and broadcast sessions over N4mb, TS 29.244 V19.6.0
// 5.34.2, and the GTP-U header of their data (ADR-1097). IPv4 only: what has an IPv6 address is
// not read.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pfcp_core/ie.hpp"

namespace pfcp_core::mbs {

using Ipv4 = std::array<std::uint8_t, 4>;
using Octets = std::vector<std::uint8_t>;

// Octets 3 to 8 of figure 10.5.154 of TS 24.008. `service_id`: 6 hexadecimal digits. Nothing when
// one of them is not as it has to be.
std::optional<std::array<std::uint8_t, 6>>
tmgi_octets(const std::string& service_id, const std::string& mcc, const std::string& mnc);

struct Ssm { // source specific multicast
    Ipv4 source{};
    Ipv4 destination{};
    bool operator==(const Ssm&) const = default;
};

struct SessionId { // 8.2.206, without the NID
    std::optional<std::array<std::uint8_t, 6>> tmgi;
    std::optional<Ssm> ssm;
    bool operator==(const SessionId&) const = default;
};

struct LocalIngressTunnel { // 8.2.209
    bool choose = false;    // the UP function takes one; then there is nothing else
    std::uint16_t port = 0;
    Ipv4 address{};
    bool operator==(const LocalIngressTunnel&) const = default;
};

struct Control {       // MBS Session N4mb Control Information, table 7.5.2.1-4
    SessionId session; // mandatory
    std::optional<std::uint16_t> area_session;
    bool join = false;    // JMBSSM
    bool restore = false; // MBS RESTI
    bool operator==(const Control&) const = default;
};
Octets encode(const Control& control);
std::optional<Control> decode_control(const Octets& value);

Octets encode(const LocalIngressTunnel& tunnel);
std::optional<LocalIngressTunnel> decode_local_ingress_tunnel(const Octets& value);

// IP Multicast Addressing Info, table 7.5.2.2-4, of one group and its source.
Octets encode(const Ssm& ssm);

struct Station { // one place that the data goes to: Add MBS Unicast Parameters, table 7.5.2.3-6
    std::uint16_t id = 0;
    std::uint32_t teid = 0;
    Ipv4 address{};
    bool operator==(const Station&) const = default;
};
Octets encode(const Station& station);
std::optional<Station> decode_station(const Octets& value);
Octets encode_remove_station(std::uint16_t id);
std::optional<std::uint16_t> decode_remove_station(const Octets& value);

// 8.2.26 with MBSU alone: forward and replicate to the stations.
Octets encode_apply_action_unicast();
bool is_apply_action_unicast(const Octets& value);

// 8.2.174 with IQFISN alone: number the packets of the flow.
Octets encode_insert_sequence_numbers();
bool inserts_sequence_numbers(const Octets& value);

// The header of a G-PDU with a DL PDU SESSION INFORMATION (TS 38.415 V19.2.0 5.5.2.1), for a T-PDU
// of `tpdu_octets`. The TEID is in octets 4 to 7.
inline constexpr std::size_t kGpduHeader = 20;
Octets gpdu_header(std::uint32_t teid,
                   std::uint8_t qfi,
                   std::optional<std::uint32_t> sequence_number, // DL MBS QFI Sequence Number
                   std::size_t tpdu_octets);

} // namespace pfcp_core::mbs
