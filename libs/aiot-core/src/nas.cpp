#include "aiot/nas.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "aka_crypto/nas_security.hpp"

namespace aiot::nas {

namespace {

// 7.2.2.
enum Type : std::uint8_t {
    kInventoryReport = 1,
    kReadCommand = 2,
    kReadComplete = 3,
    kReadReject = 4,
    kWriteCommand = 5,
    kWriteComplete = 6,
    kWriteReject = 7,
    kDisableCommand = 8,
    kDisableComplete = 9,
    kStatus = 10,
};
// 7.2.3.
constexpr std::uint8_t kUnprotected = 0;
constexpr std::uint8_t kNea0 = 1;
constexpr std::uint8_t kNea2 = 2;

constexpr std::uint8_t kDeviceIdIei = 0x11;
constexpr std::uint8_t kTIdIei = 0x10;
constexpr std::uint8_t kInformationIei = 0x80; // "8-", 7.2.13

constexpr std::size_t kMacEnd = 5; // the security header and the message authentication code

template <class... Ts> struct Overloaded : Ts... {
    using Ts::operator()...;
};

void append(Bytes& out, const auto& octets) {
    out.insert(out.end(), octets.begin(), octets.end());
}
void append_t_id(Bytes& out, const std::optional<TId>& t_id) {
    if (t_id.has_value()) {
        out.push_back(kTIdIei);
        append(out, *t_id);
    }
}
void append_updated(Bytes& out, std::optional<bool> updated) {
    if (updated.has_value()) {
        out.push_back(kInformationIei | (*updated ? 1U : 0U));
    }
}
void append_offset(Bytes& out, std::uint16_t offset) {
    out.push_back(static_cast<std::uint8_t>(offset >> 8U));
    out.push_back(static_cast<std::uint8_t>(offset & 0xFFU));
}
void append_data(Bytes& out, const Bytes& data) {
    if (data.empty() || data.size() > kMostData) {
        throw std::invalid_argument("AIoT data has 1 to 84 octets");
    }
    out.push_back(static_cast<std::uint8_t>(data.size()));
    append(out, data);
}

Bytes plain(const Protected& message) {
    Bytes out;
    std::visit(Overloaded{
                   [&](const ReadCommand& m) {
                       if (m.length == 0 || m.length > kMostData) {
                           throw std::invalid_argument("1 to 84 octets can be read");
                       }
                       out.push_back(kReadCommand);
                       append_offset(out, m.offset);
                       out.push_back(m.length);
                       append_t_id(out, m.t_id);
                   },
                   [&](const ReadComplete& m) {
                       out.push_back(kReadComplete);
                       append_data(out, m.data);
                       append_updated(out, m.t_id_updated);
                   },
                   [&](const ReadReject& m) {
                       out = {kReadReject, std::to_underlying(m.cause)};
                       append_updated(out, m.t_id_updated);
                   },
                   [&](const WriteCommand& m) {
                       out.push_back(kWriteCommand);
                       append_offset(out, m.offset);
                       append_data(out, m.data);
                       append_t_id(out, m.t_id);
                   },
                   [&](const WriteComplete& m) {
                       out.push_back(kWriteComplete);
                       append_updated(out, m.t_id_updated);
                   },
                   [&](const WriteReject& m) {
                       out = {kWriteReject, std::to_underlying(m.cause)};
                       append_updated(out, m.t_id_updated);
                   },
                   [&](const DisableCommand&) { out.push_back(kDisableCommand); },
                   [&](const DisableComplete&) { out.push_back(kDisableComplete); },
                   [&](const Status& m) { out = {kStatus, std::to_underlying(m.cause)}; },
               },
               message);
    return out;
}

// 4.2.3: over octets 1 and 6 to n.
std::uint32_t mac(std::uint8_t header, const Bytes& rest, const CommandKeys& keys, Direction way) {
    Bytes covered{header};
    append(covered, rest);
    return aka_crypto::nia2_mac(keys.integrity, 0, 0, std::to_underlying(way), covered);
}
Bytes ciphered(const Bytes& octets, const CommandKeys& keys, Direction way) {
    return aka_crypto::nea2_apply(keys.encryption, 0, 0, std::to_underlying(way), octets);
}

Cause cause_of(std::uint8_t value) {
    switch (static_cast<Cause>(value)) {
        case Cause::InvalidParameters:
        case Cause::LowEnergy:
        case Cause::TIdUpdateFailure:
        case Cause::InvalidMandatoryInformation:
        case Cause::MessageTypeNotImplemented:
            return static_cast<Cause>(value);
        default:
            return Cause::Unspecified;
    }
}

// What a message has after its type. `ok` turns false when it is too short.
class Rest {
public:
    explicit Rest(std::span<const std::uint8_t> octets) : left_(octets) {}

    bool ok = true;
    std::uint8_t octet() {
        const auto one = take(1);
        return one.empty() ? std::uint8_t{0} : one.front();
    }
    std::uint16_t offset() {
        const unsigned high = octet();
        return static_cast<std::uint16_t>(high << 8U | octet());
    }
    Bytes data() {
        const std::size_t length = octet();
        if (length == 0 || length > kMostData) {
            ok = false;
        }
        const auto all = take(length);
        return {all.begin(), all.end()};
    }

    struct Optional {
        std::optional<TId> t_id;
        std::optional<bool> updated;
        std::optional<Bytes> device_id;
    };
    // The first of each counts; what is not known is passed over (6.5), by the coding of TS 24.007
    // 11.2.4: one octet when bit 8 of the IEI is set, a length otherwise.
    Optional optional() {
        Optional out;
        while (ok && !left_.empty()) {
            const auto iei = left_.front();
            left_ = left_.subspan(1);
            if ((iei & 0x80U) != 0) {
                if ((iei & 0xF0U) == kInformationIei && !out.updated.has_value()) {
                    out.updated = (iei & 1U) != 0;
                }
                continue;
            }
            const std::size_t length = iei == kTIdIei  ? TId{}.size()
                                       : left_.empty() ? 1
                                                       : left_.front() + std::size_t{1};
            if (left_.size() < length) {
                break; // syntactically incorrect: as if it was not there (6.6.2)
            }
            const auto value = left_.first(length);
            left_ = left_.subspan(length);
            if (iei == kTIdIei && !out.t_id.has_value()) {
                std::ranges::copy(value, out.t_id.emplace().begin());
            } else if (iei == kDeviceIdIei && length > 1 && !out.device_id.has_value()) {
                out.device_id.emplace(value.begin() + 1, value.end());
            }
        }
        return out;
    }
    template <std::size_t N> std::array<std::uint8_t, N> fixed() {
        std::array<std::uint8_t, N> out{};
        std::ranges::copy(take(N), out.begin());
        return out;
    }

private:
    std::span<const std::uint8_t> take(std::size_t count) {
        if (left_.size() < count) {
            ok = false;
            left_ = {};
            return {};
        }
        const auto out = left_.first(count);
        left_ = left_.subspan(count);
        return out;
    }
    std::span<const std::uint8_t> left_;
};

std::optional<Protected> message_of(std::uint8_t type, Rest& rest) {
    switch (type) {
        case kReadCommand: {
            ReadCommand out{.offset = rest.offset(), .length = rest.octet(), .t_id = {}};
            rest.ok = rest.ok && out.length > 0 && out.length <= kMostData;
            out.t_id = rest.optional().t_id;
            return out;
        }
        case kReadComplete: {
            ReadComplete out{.data = rest.data(), .t_id_updated = {}};
            out.t_id_updated = rest.optional().updated;
            return out;
        }
        case kReadReject: {
            ReadReject out{.cause = cause_of(rest.octet()), .t_id_updated = {}};
            out.t_id_updated = rest.optional().updated;
            return out;
        }
        case kWriteCommand: {
            WriteCommand out{.offset = rest.offset(), .data = rest.data(), .t_id = {}};
            out.t_id = rest.optional().t_id;
            return out;
        }
        case kWriteComplete:
            return WriteComplete{.t_id_updated = rest.optional().updated};
        case kWriteReject: {
            WriteReject out{.cause = cause_of(rest.octet()), .t_id_updated = {}};
            out.t_id_updated = rest.optional().updated;
            return out;
        }
        case kDisableCommand:
            return DisableCommand{};
        case kDisableComplete:
            return DisableComplete{};
        case kStatus:
            return Status{.cause = cause_of(rest.octet())};
        default:
            return std::nullopt;
    }
}

// A message type that is not defined for this direction is not defined at all (6.3, note).
bool goes(std::uint8_t type, Direction way) {
    const bool to_device = type == kReadCommand || type == kWriteCommand || type == kDisableCommand;
    return to_device == (way == Direction::ToDevice);
}

} // namespace

Bytes encode(const InventoryReport& report) {
    Bytes out{kUnprotected, kInventoryReport};
    append(out, report.rand_d);
    append(out, report.res);
    if (report.device_id.has_value()) {
        out.push_back(kDeviceIdIei);
        out.push_back(static_cast<std::uint8_t>(report.device_id->size()));
        append(out, *report.device_id);
    }
    return out;
}

std::expected<InventoryReport, std::string> decode_report(const Bytes& octets) {
    if (octets.size() < 2 || octets[0] != kUnprotected || octets[1] != kInventoryReport) {
        return std::unexpected("no INVENTORY REPORT");
    }
    Rest rest(std::span<const std::uint8_t>{octets}.subspan(2));
    InventoryReport out;
    out.rand_d = rest.fixed<16>();
    out.res = rest.fixed<8>();
    if (!rest.ok) {
        return std::unexpected("the INVENTORY REPORT is too short");
    }
    out.device_id = rest.optional().device_id;
    return out;
}

Bytes protect(const Protected& message, const CommandKeys& keys, bool cipher, Direction direction) {
    auto rest = plain(message);
    if (cipher) {
        rest = ciphered(rest, keys, direction);
    }
    const std::uint8_t header = cipher ? kNea2 : kNea0;
    const auto code = mac(header, rest, keys, direction);
    Bytes out{header};
    for (const unsigned shift : {24U, 16U, 8U, 0U}) {
        out.push_back(static_cast<std::uint8_t>(code >> shift & 0xFFU));
    }
    append(out, rest);
    return out;
}

std::expected<Unprotected, NotTaken>
unprotect(const Bytes& octets, const CommandKeys& keys, Direction direction) {
    if (octets.size() <= kMacEnd) {
        return std::unexpected(NotTaken{.why = "too short", .cause = {}});
    }
    const auto header = octets.front();
    if (header != kNea0 && header != kNea2) {
        return std::unexpected(NotTaken{.why = "not protected as it must be", .cause = {}});
    }
    Bytes rest(octets.begin() + kMacEnd, octets.end());
    std::uint32_t received = 0;
    for (std::size_t i = 1; i < kMacEnd; ++i) {
        received = received << 8U | octets[i];
    }
    if (received != mac(header, rest, keys, direction)) {
        return std::unexpected(NotTaken{.why = "the integrity check failed", .cause = {}});
    }
    const bool cipher = header == kNea2;
    if (cipher) {
        rest = ciphered(rest, keys, direction);
    }
    const auto type = rest.front();
    Rest after(std::span<const std::uint8_t>{rest}.subspan(1));
    auto message = goes(type, direction) ? message_of(type, after) : std::nullopt;
    if (!message.has_value()) {
        return std::unexpected(NotTaken{.why = "a message type that is not known",
                                        .cause = Cause::MessageTypeNotImplemented,
                                        .type = type,
                                        .ciphered = cipher});
    }
    if (!after.ok) {
        return std::unexpected(NotTaken{.why = "mandatory information is wrong",
                                        .cause = Cause::InvalidMandatoryInformation,
                                        .type = type,
                                        .ciphered = cipher});
    }
    return Unprotected{.message = std::move(*message), .ciphered = cipher};
}

} // namespace aiot::nas
