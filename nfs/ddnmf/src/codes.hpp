#pragma once

// ProSe application IDs and codes (TS 23.003 V19.8.0 24.2, 24.3), and the discovery message that
// one phone sends to others over PC5 (TS 24.554 V19.6.0 table 10.2.1.1).

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ddnmf {

struct Plmn {
    int mcc = 0;
    int mnc = 0;
    bool operator==(const Plmn&) const = default;
};

// TS 23.003 24.2: "mcc345.mnc012.ProSeApp.Food.Restaurants.Italian".
struct ApplicationId {
    enum class Scope : std::uint8_t { Global, Country, Plmn };
    Scope scope = Scope::Plmn;
    Plmn plmn;         // mnc only with Scope::Plmn, mcc not with Scope::Global
    bool wild = false; // a label of the name is "*"
};
// Nothing: it is not one.
std::optional<ApplicationId> parse_application_id(std::string_view id);

// 184 bits: 4 bits scope, N and E; MCC and MNC with 10 bits each; and the temporary identity of 160
// bits, whose parts are this network's own (24.3.3): 96 bits for the application, 48 for who
// announces, 16 for the version of the metadata.
using Code = std::array<std::uint8_t, 23>;
using Secret = std::array<std::uint8_t, 32>;
using DiscoveryKey = std::array<std::uint8_t, 16>; // 128 bits, TS 33.303 6.1.3.3.1 step 4

// What make_code() works with, from the one key that the NF has.
Secret code_secret(const Secret& key);

// The part for the application follows from its ID and `secret`, so that it stays the same.
Code make_code(const Plmn& plmn,
               const std::string& application_id,
               const Secret& secret,
               std::span<const std::uint8_t, 6> announcer,
               std::uint16_t metadata_index);
Code with_metadata_index(Code code, std::uint16_t metadata_index);
std::uint16_t metadata_index_of(const Code& code);
// What a phone has to compare to find every announcer of an application.
Code application_mask();
Code metadata_index_mask();
std::optional<Plmn> plmn_of(const Code& code);

// The UTC-based counter (TS 24.554 11.2.5): the 32 lowest bits of the seconds since 1900.
std::uint32_t utc_counter(std::int64_t unix_seconds);

struct DiscoveryMessage {
    std::uint8_t counter_bits = 0; // the 4 lowest of the UTC-based counter
    std::array<std::uint8_t, 4> mic{};
    Code code{};
};
// Of an open announcement; anything else is nothing.
std::optional<DiscoveryMessage> parse_discovery_message(std::span<const std::uint8_t> message);

// TS 33.503 V19.3.0 A.6, over the message with its MIC set to zero.
std::optional<std::array<std::uint8_t, 4>>
mic_of(const DiscoveryKey& key, std::uint32_t counter, std::span<const std::uint8_t> message);

} // namespace ddnmf
