#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "non3gpp_gateway/ipsec.hpp"
#include "non3gpp_gateway/n2_messages.hpp"

// N3 on one side, GRE in IPsec on the other (TS 24.502 8.3.2, TS 29.281, TS 38.415).
namespace non3gpp {

struct Path { // of one PDU session
    std::uint8_t pdu_session = 0;
    std::uint32_t phone = 0; // its inner address
    Tunnel uplink;           // of the UPF
    std::uint64_t flows = 0; // a bit for each QFI
};

class UserPlane {
public:
    virtual ~UserPlane() = default;
    // Our tunnel is the downlink TEID; a second call with it changes the path.
    virtual void set(std::uint32_t teid, const Path& path) = 0;
    virtual void remove(std::uint32_t teid) = 0;
};

struct UserPlaneCounters {
    std::atomic<std::uint64_t> uplink_packets{0}, uplink_octets{0}, downlink_packets{0},
        downlink_octets{0}, dropped{0};
};

// `gre_type`: puts the EtherType of the packet in the GRE header, where TS 24.502 9.3.3 wants zero
// and wants the receiver not to look. A phone on the GRE of the Linux kernel drops a zero.
// Two threads, one for each direction. Needs CAP_NET_RAW, and the addresses of `network` in place.
std::unique_ptr<UserPlane> socket_user_plane(std::uint32_t n3_address,
                                             const InnerNetwork& network,
                                             int receive_buffer_kilobytes,
                                             bool gre_type,
                                             UserPlaneCounters& counters);

// The octets in front of a packet, for tests too.
inline constexpr std::size_t kUplinkHeader = 16;
std::array<std::uint8_t, kUplinkHeader>
uplink_header(std::uint32_t teid, std::uint8_t qfi, std::size_t payload);

} // namespace non3gpp
