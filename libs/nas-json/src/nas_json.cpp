#include "nas_json/nas_json.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>

#include "nas_messages.hpp"

namespace nas_json {

using nlohmann::json;

namespace {

using Bytes = std::span<const std::uint8_t>;

constexpr std::uint8_t kMobility = 0x7E; // extended protocol discriminators, TS 24.007 11.2.3.1.1A
constexpr std::uint8_t kSession = 0x2E;
constexpr std::string_view kSessionId = "PDU-session-ID";
constexpr std::string_view kTransaction = "PTI";
constexpr std::string_view kPayload = "Payload-container";
constexpr std::string_view kPayloadType = "Payload-container-type";
constexpr std::string_view kMessageContainer = "NAS-message-container";

// Challenges, keys, passwords (the options may carry PAP) and what the customer writes or sends.
constexpr std::array<std::string_view, 14> kSecret{"ABBA",
                                                   "AUN3-device-security-key",
                                                   "Authentication-",
                                                   "CIoT-small-data-container",
                                                   "Ciphering-key-data",
                                                   "EAP-message",
                                                   "EPS-NAS-message-container",
                                                   "Extended-protocol-configuration-options",
                                                   kMessageContainer,
                                                   kPayload,
                                                   "Relay-key-",
                                                   "SM-PDU-DN-request-container",
                                                   "SOR-transparent-container",
                                                   "Service-level-AA-container"};

bool secret(std::string_view name) {
    return std::ranges::any_of(kSecret, [&](std::string_view one) {
        return one.ends_with('-') ? name.starts_with(one) : name == one;
    });
}

std::string hex(Bytes bytes) {
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        std::array<char, 3> two{};
        std::snprintf(two.data(), two.size(), "%02x", static_cast<unsigned>(b));
        out += two.data();
    }
    return out;
}

constexpr std::string_view kSliceValue = "9.11.2.8";
constexpr std::string_view kSlicesValue = "9.11.3.37";
constexpr std::string_view kDnnValue = "9.11.2.1B";
constexpr std::string_view kAreaValue = "9.11.3.8";
constexpr std::string_view kRateValue = "9.11.4.14";

constexpr std::array<std::string_view, 2> kSlice{"sst", "sd"};
constexpr std::array<std::string_view, 3> kArea{"mcc", "mnc", "tac"};
constexpr std::array<std::string_view, 2> kRate{"uplink", "downlink"};

std::span<const std::string_view> members(std::string_view reference) {
    if (reference == kSliceValue || reference == kSlicesValue) {
        return kSlice;
    }
    if (reference == kAreaValue) {
        return kArea;
    }
    if (reference == kRateValue) {
        return kRate;
    }
    return {};
}

json slice(Bytes value) {
    if (value.empty()) {
        return {};
    }
    json out{{"sst", value[0]}};
    if (value.size() == 4 || value.size() == 5 || value.size() == 8) { // 9.11.2.8: with an SD
        out["sd"] = hex(value.subspan(1, 3));
    }
    return out;
}

std::string dnn(Bytes value) { // TS 23.003 9.1: labels with their lengths
    std::string out;
    while (!value.empty()) {
        const std::size_t length = value[0];
        if (length == 0 || length >= value.size()) {
            return {};
        }
        out += out.empty() ? "" : ".";
        for (const auto c : value.subspan(1, length)) {
            out += c > 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
        }
        value = value.subspan(length + 1);
    }
    return out;
}

json area(Bytes value) {
    if (value.size() != 6) {
        return {};
    }
    const auto digit = [](unsigned n) { return std::string(1, static_cast<char>('0' + n % 10)); };
    std::string mnc = digit(value[2] & 0x0fU) + digit(value[2] >> 4U);
    if ((value[1] >> 4U) != 0x0f) {
        mnc += digit(value[1] >> 4U);
    }
    return {{"mcc", digit(value[0] & 0x0fU) + digit(value[0] >> 4U) + digit(value[1] & 0x0fU)},
            {"mnc", mnc},
            {"tac", hex(value.subspan(3, 3))}};
}

json rate(Bytes value) {
    if (value.size() != 6) {
        return {};
    }
    const auto kbps = [](Bytes three) -> json {
        // Table 9.11.4.14.1: 1, 4, 16, 64 and 256 of kbit/s, Mbit/s and so on.
        if (three[0] == 0) {
            return {};
        }
        const unsigned unit = std::min<unsigned>(three[0], 25) - 1;
        auto out = static_cast<std::uint64_t>(three[1]) << 8U | three[2];
        out <<= 2 * (unit % 5);
        for (unsigned i = 0; i < unit / 5; ++i) {
            out *= 1000;
        }
        return out;
    };
    json out = json::object();
    if (auto down = kbps(value.first(3)); !down.is_null()) {
        out["downlink"] = std::move(down);
    }
    if (auto up = kbps(value.last(3)); !up.is_null()) {
        out["uplink"] = std::move(up);
    }
    return out;
}

json value_of(const Element& element, Bytes value) {
    if (element.reference == kSliceValue) {
        return slice(value);
    }
    if (element.reference == kSlicesValue) {
        return value.empty() || value[0] >= value.size() ? json()
                                                         : slice(value.subspan(1, value[0]));
    }
    if (element.reference == kDnnValue) {
        auto text = dnn(value);
        return text.empty() ? json() : json(std::move(text));
    }
    if (element.reference == kAreaValue) {
        return area(value);
    }
    if (element.reference == kRateValue) {
        return rate(value);
    }
    if (value.empty()) {
        return {};
    }
    return value.size() == 1 ? json(value[0]) : json(hex(value));
}

struct Read {
    Content content;
    std::uint8_t payload_type = 0;
    std::vector<std::uint8_t> payload;
    std::vector<std::uint8_t> container;
};

// A value whose length comes first, taken from `rest`.
std::optional<Bytes> with_length(Bytes& rest, bool two_octets) {
    const std::size_t before = two_octets ? 2 : 1;
    if (rest.size() < before) {
        return std::nullopt;
    }
    const std::size_t length =
        two_octets ? static_cast<std::size_t>(rest[0]) << 8U | rest[1] : rest[0];
    if (rest.size() < before + length) {
        return std::nullopt;
    }
    const auto value = rest.subspan(before, length);
    rest = rest.subspan(before + length);
    return value;
}

std::optional<Read> read(Bytes plain) {
    if (plain.size() < 3) {
        return std::nullopt;
    }
    const bool session = plain[0] == kSession;
    const std::size_t header = session ? 4 : 3;
    if (plain.size() < header || (!session && (plain[0] != kMobility || (plain[1] & 0x0fU) != 0))) {
        return std::nullopt;
    }
    const auto type = plain[header - 1];
    const auto known = kMessages.find(type);
    // The upper two bits of the type say of which protocol it is (tables 9.7.1 and 9.7.2).
    if (known == kMessages.end() || (type >> 6U == 3U) != session) {
        return std::nullopt;
    }
    Read out{{std::string(known->second.name), json::object()}, 0, {}, {}};
    if (session) {
        out.content.elements[std::string(kSessionId)] = plain[1];
        out.content.elements[std::string(kTransaction)] = plain[2];
    }
    const auto take = [&](const Element& element, Bytes value) {
        if (element.name == kPayload) {
            out.payload.assign(value.begin(), value.end());
        } else if (element.name == kMessageContainer) {
            out.container.assign(value.begin(), value.end());
        } else if (element.name == kPayloadType && !value.empty()) {
            out.payload_type = value[0];
        }
        const std::string name(element.name);
        if (secret(element.name) || out.content.elements.contains(name)) {
            return;
        }
        if (auto one = value_of(element, value); !one.is_null()) {
            out.content.elements[name] = std::move(one);
        }
    };

    auto rest = plain.subspan(header);
    const auto& elements = known->second.elements;
    auto at = elements.begin();
    // Those without an IEI come first, in this order. Of two halves the first is the lower one.
    bool upper = false;
    for (; at != elements.end() && at->iei == 0; ++at) {
        if (at->half) {
            if (rest.empty()) {
                return out;
            }
            const std::uint8_t value = upper ? rest[0] >> 4U : rest[0] & 0x0fU;
            if (!at->name.starts_with("Spare")) {
                take(*at, {&value, 1});
            }
            if (upper) {
                rest = rest.subspan(1);
            }
            upper = !upper;
            continue;
        }
        if (at->format == Format::V) {
            if (rest.size() < at->octets) {
                return out;
            }
            take(*at, rest.first(at->octets));
            rest = rest.subspan(at->octets);
            continue;
        }
        const auto value = with_length(rest, at->format == Format::LVE);
        if (!value.has_value()) {
            return out;
        }
        take(*at, *value);
    }
    // The others, each with its IEI, in any order. TS 24.007 11.2.4: one that is not known says by
    // its IEI how long it is.
    while (!rest.empty()) {
        const auto iei = rest[0];
        const auto element = std::find_if(at, elements.end(), [&](const Element& one) {
            return one.half ? (iei & 0xf0U) == one.iei : iei == one.iei;
        });
        const bool is_known = element != elements.end();
        if (is_known ? element->half : iei >= 0x80) {
            const std::uint8_t value = iei & 0x0fU;
            if (is_known) {
                take(*element, {&value, 1});
            }
            rest = rest.subspan(1);
            continue;
        }
        if (is_known && (element->format == Format::T || element->format == Format::TV)) {
            if (rest.size() < element->octets) {
                return out;
            }
            // One without a value says something by being there.
            const std::uint8_t there = 1;
            take(*element,
                 element->format == Format::T ? Bytes{&there, 1}
                                              : rest.subspan(1, element->octets - 1U));
            rest = rest.subspan(element->octets);
            continue;
        }
        rest = rest.subspan(1);
        const auto value =
            with_length(rest, is_known ? element->format == Format::TLVE : (iei >> 4U) == 7);
        if (!value.has_value()) {
            return out;
        }
        if (is_known) {
            take(*element, *value);
        }
    }
    return out;
}

constexpr std::uint8_t kN1Sm = 1; // 9.11.3.40: N1 SM information

} // namespace

std::vector<Content> messages(const std::vector<std::uint8_t>& plain) {
    std::vector<Content> out;
    auto outer = read(plain);
    if (!outer.has_value()) {
        return out;
    }
    out.push_back(std::move(outer->content));
    if (outer->payload_type == kN1Sm) {
        if (auto inner = read(outer->payload)) {
            out.push_back(std::move(inner->content));
        }
    }
    if (auto inner = read(outer->container)) {
        out.push_back(std::move(inner->content));
    }
    return out;
}

bool has_ciphered_part(const std::vector<std::uint8_t>& plain) {
    const auto outer = read(plain);
    return outer.has_value() && !outer->container.empty() && !read(outer->container).has_value();
}

std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer) {
    const auto known = std::ranges::find_if(
        kMessages, [&](const auto& one) { return one.second.name == message; });
    if (known == kMessages.end()) {
        return "NAS has no message " + message;
    }
    std::vector<std::string> path;
    for (json::json_pointer rest(json_pointer); !rest.empty(); rest.pop_back()) {
        path.insert(path.begin(), rest.back());
    }
    const auto& first = path.front();
    if (known->first >> 6U == 3U && (first == kSessionId || first == kTransaction)) {
        return path.size() == 1 ? std::nullopt : std::optional(first + " has no members");
    }
    const auto element = std::ranges::find_if(
        known->second.elements, [&](const Element& one) { return one.name == first; });
    if (element == known->second.elements.end() || first.starts_with("Spare")) {
        return message + " has no " + first;
    }
    if (secret(first)) {
        return first + " is kept secret or is a message of its own";
    }
    const auto parts = members(element->reference);
    if (path.size() == 1 && (parts.empty() || parts.data() == kSlice.data())) {
        return std::nullopt; // a slice has a value of its own: its name
    }
    if (path.size() == 2 && std::ranges::find(parts, path[1]) != parts.end()) {
        return std::nullopt;
    }
    if (parts.empty()) {
        return first + " has no members";
    }
    std::string all;
    for (const auto part : parts) {
        all += (all.empty() ? "" : ", ") + std::string(part);
    }
    return first + " has " + all;
}

json parameters() {
    json types = json::object();
    json messages = json::object();
    for (const auto& [number, message] : kMessages) {
        auto& type = types[std::string(message.name)] = json::object();
        if (number >> 6U == 3U) {
            type[std::string(kSessionId)] = nullptr;
            type[std::string(kTransaction)] = nullptr;
        }
        for (const auto& element : message.elements) {
            if (secret(element.name) || element.name.starts_with("Spare")) {
                continue;
            }
            const auto parts = members(element.reference);
            type[std::string(element.name)] = parts.empty() ? json() : json(element.reference);
            for (const auto part : parts) {
                types[std::string(element.reference)][std::string(part)] = nullptr;
            }
        }
        if (!type.empty()) {
            messages[std::string(message.name)] = message.name;
        }
    }
    return {{"messages", messages}, {"types", types}};
}

} // namespace nas_json
