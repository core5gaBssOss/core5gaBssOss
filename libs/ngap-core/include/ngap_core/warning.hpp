#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// The warning message transmission procedures of NGAP, TS 38.413 V19.4.0 8.9 and 9.2.8 (ADR-0910).
// The CBCF writes the requests and reads what gNBs answer, the AMF passes both on (TS 23.041 9A).
namespace ngap::warning {

// 9.4.7 of TS 38.413, also the ngapMessageType of TS 29.518.
inline constexpr long kPwsCancel = 32;
inline constexpr long kPwsFailure = 33;
inline constexpr long kPwsRestart = 34;
inline constexpr long kWriteReplace = 51;

struct Plmn {
    std::string mcc;
    std::string mnc; // two or three digits
    bool operator==(const Plmn&) const = default;
};
struct Tai {
    Plmn plmn;
    std::uint32_t tac = 0; // 24 bits
    bool operator==(const Tai&) const = default;
};
struct Cell {
    Plmn plmn;
    std::uint64_t id = 0; // 36 bits
    bool operator==(const Cell&) const = default;
};
struct EmergencyArea {
    std::uint32_t id = 0; // 24 bits
    bool operator==(const EmergencyArea&) const = default;
};
// 9.3.1.37 Warning Area List; nothing is all cells of the gNB.
using Area =
    std::variant<std::monostate, std::vector<Tai>, std::vector<Cell>, std::vector<EmergencyArea>>;

struct WriteReplace {
    std::uint16_t message_id = 0;
    std::uint16_t serial = 0;
    Area area;
    std::uint32_t repetition_seconds = 0;     // up to 131071
    std::uint16_t broadcasts = 0;             // 0: until it is cancelled
    std::optional<std::uint16_t> etws_type{}; // TS 23.041 9.3.24
    std::optional<std::uint8_t> coding{};     // with `contents`
    std::vector<std::uint8_t> contents{};     // TS 23.041 9.3.51
    bool concurrent = false;
};
// Empty when a value cannot be coded.
std::vector<std::uint8_t> encode(const WriteReplace& request);
std::vector<std::uint8_t>
encode_cancel(std::uint16_t message_id, std::uint16_t serial, const Area& area);

struct GnbId {
    Plmn plmn;
    std::uint32_t value = 0;
    int bits = 0; // 22 to 32
    bool operator==(const GnbId&) const = default;
};

// Any of the six messages.
struct Message {
    long procedure = 0;
    bool request = false;
    std::uint16_t message_id = 0; // not of a restart or a failure
    std::uint16_t serial = 0;
    // The Broadcast Completed or Cancelled Area List was there, and its NR cells.
    bool has_area_list = false;
    std::vector<Cell> cells;  // of a restart or a failure: those it is about
    std::optional<GnbId> gnb; // of a restart or a failure
};
std::optional<Message> read(const std::vector<std::uint8_t>& pdu);

} // namespace ngap::warning
