#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ngap_core/warning.hpp" // Plmn, Tai, Cell

// The broadcast session procedures of NGAP, TS 38.413 8.17 and 9.2.16 (ADR-1096). The MB-SMF writes
// and reads the transfers, the AMF the messages around them (TS 23.247 7.3.1 to 7.3.3).
namespace ngap::broadcast {

using Bytes = std::vector<std::uint8_t>;
using warning::Cell;
using warning::Plmn;
using warning::Tai;

// ProcedureCode, also of the answers.
inline constexpr long kModification = 66;
inline constexpr long kRelease = 67;
inline constexpr long kSetup = 68;
inline constexpr long kReleaseRequired = 75;

struct SessionId {
    Plmn plmn;
    std::uint32_t service = 0;          // MBS Service ID, 24 bits
    std::optional<std::uint64_t> nid{}; // 44 bits, of a private network
    bool operator==(const SessionId&) const = default;
};
struct Area {
    std::optional<std::uint16_t> session{}; // Area Session ID of a location dependent session
    std::vector<Tai> tais{};
    std::vector<Cell> cells{};
    bool operator==(const Area&) const = default;
};
struct Slice {
    std::uint8_t sst = 0;
    std::optional<std::uint32_t> sd{}; // 24 bits
    bool operator==(const Slice&) const = default;
};

// --- what the MB-SMF and the base station tell each other ---

struct QosFlow {
    std::uint8_t id = 1; // QFI, up to 63
    std::uint8_t five_qi = 9;
    std::uint8_t priority = 15; // of allocation and retention, 1 to 15
    bool may_preempt = false;
    bool preemptable = true;
    std::uint64_t most = 0; // bit/s, both only of a guaranteed bit rate flow
    std::uint64_t guaranteed = 0;
    std::optional<std::uint16_t> window_ms{}; // averaging window
    bool operator==(const QosFlow&) const = default;
};
// IP addresses have 4 or 16 octets.
struct Multicast { // where the user plane sends to many base stations at once
    std::optional<std::uint16_t> session{};
    Bytes group, source;
    std::uint32_t teid = 0;
    bool operator==(const Multicast&) const = default;
};
struct Tunnel { // of one base station
    std::optional<std::uint16_t> session{};
    Bytes address;
    std::uint32_t teid = 0;
    bool operator==(const Tunnel&) const = default;
};
// MBSSessionSetupOrModRequestTransfer
struct Wanted {
    std::vector<QosFlow> flows;
    std::vector<Multicast> multicast{}; // one, or one for each area
    std::vector<std::uint32_t> frequency_areas{};
    bool operator==(const Wanted&) const = default;
};
// Empty when a value cannot be coded.
Bytes encode(const Wanted& transfer);
std::optional<Wanted> read_wanted(const Bytes& transfer);
// MBSSessionSetupOrModResponseTransfer; no tunnel: the base station uses multicast.
Bytes encode_tunnels(const std::vector<Tunnel>& tunnels);
std::optional<std::vector<Tunnel>> read_tunnels(const Bytes& transfer);

// --- the messages ---

enum class Kind { Request, Done, Failed };
struct Message {
    long procedure = 0;
    Kind kind = Kind::Request;
    SessionId session{};
    std::optional<Slice> slice{};      // of a setup request
    std::vector<Area> areas{};         // of a setup request, may be in a modification request
    Bytes transfer{};                  // as above; empty: none
    std::optional<long> radio_cause{}; // CauseRadioNetwork: read from a failure or a release
    bool operator==(const Message&) const = default;
};
Bytes encode(const Message& message);
std::optional<Message> read(const Bytes& pdu);

} // namespace ngap::broadcast
