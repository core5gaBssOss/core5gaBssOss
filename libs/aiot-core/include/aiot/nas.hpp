#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <variant>

#include "aiot/keys.hpp"

// The AIoT NAS protocol between an Ambient IoT device and the AIOTF, TS 24.369 V19.3.0 clause 7
// (ADR-0979).

namespace aiot::nas {

// 7.2.9. A value that is not listed is read as Unspecified.
enum class Cause : std::uint8_t {
    InvalidParameters = 1,
    LowEnergy = 3,
    TIdUpdateFailure = 4,
    InvalidMandatoryInformation = 96,
    MessageTypeNotImplemented = 97,
    Unspecified = 111,
};

inline constexpr std::size_t kMostData = 84; // octets, 7.2.4 and 7.2.5

struct InventoryReport { // 7.1.2, the only one that is not protected
    Rand rand_d{};
    Res res{};
    std::optional<Bytes> device_id; // without privacy protection
};
struct ReadCommand { // 7.1.3
    std::uint16_t offset = 0;
    std::uint8_t length = 1;
    std::optional<TId> t_id;
};
struct ReadComplete { // 7.1.4
    Bytes data;
    std::optional<bool> t_id_updated;
};
struct ReadReject { // 7.1.5
    Cause cause = Cause::Unspecified;
    std::optional<bool> t_id_updated;
};
struct WriteCommand { // 7.1.6
    std::uint16_t offset = 0;
    Bytes data;
    std::optional<TId> t_id;
};
struct WriteComplete { // 7.1.7
    std::optional<bool> t_id_updated;
};
struct WriteReject { // 7.1.8
    Cause cause = Cause::Unspecified;
    std::optional<bool> t_id_updated;
};
struct DisableCommand {};  // 7.1.9
struct DisableComplete {}; // 7.1.10
struct Status {            // 7.1.11
    Cause cause = Cause::Unspecified;
};

// The T-ID reallocation (7.1.12 to 7.1.14) is not here: it is for T-IDs of the stored type.
using Protected = std::variant<ReadCommand,
                               ReadComplete,
                               ReadReject,
                               WriteCommand,
                               WriteComplete,
                               WriteReject,
                               DisableCommand,
                               DisableComplete,
                               Status>;

enum class Direction : std::uint8_t { FromDevice = 0, ToDevice = 1 }; // TS 33.369 5.3.3

Bytes encode(const InventoryReport& report);
std::expected<InventoryReport, std::string> decode_report(const Bytes& octets);

// 7.1.1.2, 4.2.3, 4.2.4: ciphered with 128-NEA2 or not (NEA0), then integrity protected with
// 128-NIA2. Throws std::invalid_argument for data that is empty or longer than kMostData.
Bytes protect(const Protected& message, const CommandKeys& keys, bool cipher, Direction direction);

struct Unprotected {
    Protected message;
    bool ciphered = false;
};
// Why a message was not taken. One whose message authentication code is wrong is to be discarded,
// as is one that is too short or has another security header; to the others a device answers with
// `cause` (6.3, 6.4), and `type` says to what.
struct NotTaken {
    std::string why;
    std::optional<Cause> cause;
    std::uint8_t type = 0;
    bool ciphered = false;
};
std::expected<Unprotected, NotTaken>
unprotect(const Bytes& octets, const CommandKeys& keys, Direction direction);

} // namespace aiot::nas
