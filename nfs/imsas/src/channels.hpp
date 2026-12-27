#pragma once

// ADR-0920: the IMS data channels of a session description. TS 26.114 V19.3.0 6.2.10.1 and
// 6.2.13.2: an "m=application ... webrtc-datachannel" media description names each stream in an
// "a=dcmap" line (RFC 8864). A stream ID below 1000 with subprotocol "http" is a bootstrap data
// channel, one from 1000 an application data channel, whose application "a=3gpp-req-app" names.

#include <compare>
#include <cstdint>
#include <set>
#include <string>

namespace imsas {

struct Channel {
    std::uint32_t stream = 0;
    bool bootstrap = false;
    // Which bootstrap channel of the same number: "sender", "receiver" (a=3gpp-bdc-used-by).
    std::string used_by;
    std::string application; // of an application data channel; empty: not named
    auto operator<=>(const Channel&) const = default;
};

// The channels an SDP answer accepts. A media description with port 0 is refused.
std::set<Channel> channels_of(const std::string& sdp);

} // namespace imsas
