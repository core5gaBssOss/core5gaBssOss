#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ngap_core/warning.hpp" // Plmn, GnbId

// The Ambient IoT procedures of NGAP, TS 38.413 V19.4.0 8.20, 9.2.19 and 9.3.6 (ADR-0980). The
// AIOTF writes and reads the transfers, the AMF puts them into messages and takes them out, and
// does not look into them.
namespace ngap::aiot {

using Bytes = std::vector<std::uint8_t>;
using warning::GnbId;
using warning::Plmn;

enum class Kind : std::uint8_t {
    InventoryRequest,
    InventoryResponse,
    InventoryFailure,
    InventoryReport,
    CommandRequest,
    CommandResponse,
    CommandFailure,
    SessionReleaseCommand,
    SessionReleaseComplete,
    SessionReleaseRequest,
};
// ProcedureCode of 9.4.7, also the ngapMessageType of TS 29.518.
long procedure_of(Kind kind);
// AiotMessageType of TS29518_Namf_AIoT.yaml, with its "INVENTORY_REPONSE".
const char* name_of(Kind kind);
std::optional<Kind> kind_of(const std::string& name);

// 9.3.1.2 Cause: the group (Cause_PR of the generated code) and the value in it.
struct Cause {
    enum Group { kRadioNetwork = 1, kTransport, kNas, kProtocol, kMisc };
    int group = kMisc;
    long value = 0;
    bool operator==(const Cause&) const = default;
};

struct Message {
    Kind kind{};
    std::string aiotf; // its NfInstanceId
    std::uint16_t correlation = 0;
    std::optional<std::uint32_t> device{}; // RAN A-IoT Device NGAP ID, of the three of a command
    std::optional<Cause> cause{};          // of the two failures
    Bytes transfer;
    bool operator==(const Message&) const = default;
};
// Empty when it cannot be coded.
Bytes encode(const Message& message);
std::optional<Message> read(const Bytes& pdu);

// 9.3.3.73. `count` bits from the left.
struct Identification {
    enum Whom { kSingle, kGroup, kAll } whom = kAll;
    Bytes octets{};
    std::size_t count = 0;
    bool operator==(const Identification&) const = default;
};
struct Reader {
    GnbId gnb;
    std::uint16_t index = 1;
    bool operator==(const Reader&) const = default;
};
struct Area {
    Plmn plmn;
    std::uint32_t code = 0; // 24 bits
    bool operator==(const Area&) const = default;
};

// 9.3.6.1
struct InventoryRequest {
    std::uint16_t correlation = 0;
    Identification whom;
    std::vector<Reader> readers;
    std::vector<Area> areas;
    std::uint16_t report_octets = 1;              // Expected D2R Message Size
    std::optional<std::uint16_t> devices{};       // about how many
    std::optional<std::uint16_t> tenth_seconds{}; // Time Interval, 1 to 256
    bool command_follows = false;
    Bytes rand_n; // 16 octets
    bool operator==(const InventoryRequest&) const = default;
};
// 9.3.6.4
struct InventoryReport {
    struct Device {
        Bytes nas;
        std::optional<std::uint32_t> id{};
        bool operator==(const Device&) const = default;
    };
    struct OfReader {
        std::uint16_t index = 1;
        std::vector<Device> devices;
        bool operator==(const OfReader&) const = default;
    };
    std::uint16_t correlation = 0;
    GnbId gnb;
    std::vector<OfReader> readers;
    bool complete = false;
    bool operator==(const InventoryReport&) const = default;
};
// 9.3.6.5
struct CommandRequest {
    std::uint16_t correlation = 0;
    std::uint32_t device = 0;
    Bytes nas;
    std::uint16_t response_octets = 1; // Estimate of Expected D2R Message Size
    bool operator==(const CommandRequest&) const = default;
};
// 9.3.6.6
struct CommandResponse {
    std::uint16_t correlation = 0;
    std::uint32_t device = 0;
    Bytes nas;
    bool operator==(const CommandResponse&) const = default;
};
// 9.3.6.2 and 9.3.6.9: an answer that only says yes.
struct Done {
    std::uint16_t correlation = 0;
    bool operator==(const Done&) const = default;
};
// 9.3.6.3, 9.3.6.7 (with `device`), 9.3.6.8 and 9.3.6.10
struct Because {
    std::uint16_t correlation = 0;
    std::optional<std::uint32_t> device{};
    Cause cause;
    bool operator==(const Because&) const = default;
};
using Transfer =
    std::variant<InventoryRequest, InventoryReport, CommandRequest, CommandResponse, Done, Because>;

// The transfer of a message of this kind. Empty when `transfer` is not one of it, or has a value
// that cannot be coded.
Bytes encode_transfer(Kind kind, const Transfer& transfer);
std::optional<Transfer> read_transfer(Kind kind, const Bytes& octets);

} // namespace ngap::aiot
