#pragma once

// ADR-0920: the IMS data channels of a session description. TS 26.114 V19.3.0 6.2.10.1 and
// 6.2.13.2: an "m=application ... webrtc-datachannel" media description names each stream in an
// "a=dcmap" line (RFC 8864). A stream ID below 1000 with subprotocol "http" is a bootstrap data
// channel, one from 1000 an application data channel, whose application "a=3gpp-req-app" names.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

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

// One media description for data channels (ADR-0925): any with SCTP in its protocol, whatever its
// format, so that none is overlooked.
struct DataMedia {
    std::size_t index = 0; // which "m=" line of the SDP, from 0
    std::set<Channel> channels;
    // Every stream is an IMS data channel, and there is one. If not, nobody can judge it.
    bool understood = false;
    std::optional<std::uint32_t> sctp_port;
    std::vector<std::string> fingerprints; // "SHA-256 AB:CD...", the session's if it has none
    std::string tls_id;
    std::string setup; // "active", "passive", "actpass"
};

// Those that are not refused (port 0).
std::vector<DataMedia> data_media(const std::string& sdp);

// The SDP with these media descriptions refused: port 0, by which RFC 3264 8.2 removes a stream,
// so the answer still has one description for each.
std::string without_media(const std::string& sdp, const std::set<std::size_t>& indexes);

} // namespace imsas
