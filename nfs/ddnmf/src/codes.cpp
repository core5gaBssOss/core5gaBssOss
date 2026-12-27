#include "codes.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace ddnmf {
namespace {

constexpr std::size_t kMicAt = 2; // after the message type and the counter's octet
constexpr std::size_t kMicSize = 4;
constexpr std::size_t kCodeAt = kMicAt + kMicSize;
constexpr std::size_t kSmallest = kCodeAt + std::tuple_size_v<Code>;
constexpr std::uint8_t kMetadataIei = 0x7A;
// Table 11.2.1.1: open discovery, announcement, model A.
constexpr std::uint8_t kOpenAnnouncement = 0b01'0000'01;
constexpr std::size_t kIndexAt = std::tuple_size_v<Code> - 2;

std::optional<std::array<std::uint8_t, 32>> hmac(std::span<const std::uint8_t> key,
                                                 std::span<const std::uint8_t> data) {
    std::array<std::uint8_t, 32> out{};
    unsigned int size = 0;
    if (HMAC(EVP_sha256(),
             key.data(),
             static_cast<int>(key.size()),
             data.data(),
             data.size(),
             out.data(),
             &size) == nullptr ||
        size != out.size()) {
        return std::nullopt;
    }
    return out;
}

// "mcc" or "mnc" and three digits, or "*" where `any` may be.
std::optional<std::optional<int>> network_part(std::string_view label, std::string_view name) {
    if (!label.starts_with(name)) {
        return std::nullopt;
    }
    label.remove_prefix(name.size());
    if (label == "*") {
        return std::optional<int>();
    }
    if (label.size() != 3 || label.find_first_not_of("0123456789") != std::string_view::npos) {
        return std::nullopt;
    }
    return (label[0] - '0') * 100 + (label[1] - '0') * 10 + (label[2] - '0');
}

} // namespace

std::optional<ApplicationId> parse_application_id(std::string_view id) {
    std::vector<std::string_view> labels;
    while (true) {
        const auto dot = id.find('.');
        labels.push_back(id.substr(0, dot));
        if (labels.back().empty()) {
            return std::nullopt;
        }
        if (dot == std::string_view::npos) {
            break;
        }
        id.remove_prefix(dot + 1);
    }
    if (labels.size() < 3 || labels[2] != "ProSeApp") {
        return std::nullopt;
    }
    const auto mcc = network_part(labels[0], "mcc");
    const auto mnc = network_part(labels[1], "mnc");
    if (!mcc || !mnc || (!mcc->has_value() && mnc->has_value())) {
        return std::nullopt;
    }
    using Scope = ApplicationId::Scope;
    return ApplicationId{.scope = !mcc->has_value()   ? Scope::Global
                                  : !mnc->has_value() ? Scope::Country
                                                      : Scope::Plmn,
                         .plmn = {.mcc = mcc->value_or(0), .mnc = mnc->value_or(0)},
                         .wild = std::ranges::find(labels.begin() + 3, labels.end(), "*") !=
                                 labels.end()};
}

Secret code_secret(const Secret& key) {
    constexpr std::string_view kLabel = "ProSe application codes";
    const auto out =
        hmac(key, std::span(reinterpret_cast<const std::uint8_t*>(kLabel.data()), kLabel.size()));
    if (!out) {
        throw std::runtime_error("HMAC-SHA-256 failed");
    }
    return *out;
}

Code make_code(const Plmn& plmn,
               const std::string& application_id,
               const Secret& secret,
               std::span<const std::uint8_t, 6> announcer,
               std::uint16_t metadata_index) {
    const auto digest = hmac(secret,
                             std::span(reinterpret_cast<const std::uint8_t*>(application_id.data()),
                                       application_id.size()));
    if (!digest) {
        throw std::runtime_error("HMAC-SHA-256 failed");
    }
    // Scope "11" (PLMN-specific), N = 0, E = 1.
    const auto network = (std::uint32_t{0b1101} << 20U) |
                         (static_cast<std::uint32_t>(plmn.mcc) << 10U) |
                         static_cast<std::uint32_t>(plmn.mnc);
    Code out{};
    out[0] = static_cast<std::uint8_t>(network >> 16U);
    out[1] = static_cast<std::uint8_t>(network >> 8U);
    out[2] = static_cast<std::uint8_t>(network);
    std::copy_n(digest->begin(), 12, out.begin() + 3);
    std::ranges::copy(announcer, out.begin() + 15);
    return with_metadata_index(out, metadata_index);
}

Code with_metadata_index(Code code, std::uint16_t metadata_index) {
    code[kIndexAt] = static_cast<std::uint8_t>(metadata_index >> 8U);
    code[kIndexAt + 1] = static_cast<std::uint8_t>(metadata_index);
    return code;
}

std::uint16_t metadata_index_of(const Code& code) {
    return static_cast<std::uint16_t>((code[kIndexAt] << 8U) | code[kIndexAt + 1]);
}

Code application_mask() {
    Code out{};
    std::fill_n(out.begin(), 15, std::uint8_t{0xFF});
    return out;
}

Code metadata_index_mask() {
    return with_metadata_index({}, 0xFFFF);
}

std::optional<Plmn> plmn_of(const Code& code) {
    if ((code[0] & 0x10U) == 0) {
        return std::nullopt; // the E bit: no MCC and MNC in it
    }
    const auto network = (static_cast<std::uint32_t>(code[0]) << 16U) |
                         (static_cast<std::uint32_t>(code[1]) << 8U) | code[2];
    return Plmn{.mcc = static_cast<int>((network >> 10U) & 0x3FFU),
                .mnc = static_cast<int>(network & 0x3FFU)};
}

std::uint32_t utc_counter(std::int64_t unix_seconds) {
    constexpr std::int64_t kFrom1900 = 2'208'988'800; // to 1970
    return static_cast<std::uint32_t>(unix_seconds + kFrom1900);
}

std::optional<DiscoveryMessage> parse_discovery_message(std::span<const std::uint8_t> message) {
    if (message.size() < kSmallest || message[0] != kOpenAnnouncement) {
        return std::nullopt;
    }
    if (message.size() > kSmallest) { // the optional metadata, TLV-E
        const auto rest = message.subspan(kSmallest);
        if (rest.size() < 4 || rest[0] != kMetadataIei ||
            rest.size() != 3U + ((static_cast<std::size_t>(rest[1]) << 8U) | rest[2])) {
            return std::nullopt;
        }
    }
    DiscoveryMessage out;
    out.counter_bits = message[1] & 0x0FU;
    std::copy_n(message.begin() + kMicAt, kMicSize, out.mic.begin());
    std::copy_n(message.begin() + kCodeAt, out.code.size(), out.code.begin());
    return out;
}

std::optional<std::array<std::uint8_t, 4>>
mic_of(const DiscoveryKey& key, std::uint32_t counter, std::span<const std::uint8_t> message) {
    if (message.size() < kCodeAt || message.size() > 0xFFFF) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> s{0x89,
                                static_cast<std::uint8_t>(counter >> 24U),
                                static_cast<std::uint8_t>(counter >> 16U),
                                static_cast<std::uint8_t>(counter >> 8U),
                                static_cast<std::uint8_t>(counter),
                                0x00,
                                0x04};
    const auto at = s.size();
    s.insert(s.end(), message.begin(), message.end());
    std::fill_n(s.begin() + static_cast<std::ptrdiff_t>(at + kMicAt), kMicSize, std::uint8_t{0});
    s.push_back(static_cast<std::uint8_t>(message.size() >> 8U));
    s.push_back(static_cast<std::uint8_t>(message.size()));
    const auto full = hmac(key, s);
    if (!full) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 4> out{};
    std::copy(full->end() - 4, full->end(), out.begin());
    return out;
}

} // namespace ddnmf
