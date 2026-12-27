#pragma once

// The XML of PC3a (TS 24.554 V19.6.0 10.5.3), as far as open direct discovery needs it.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "codes.hpp"

namespace ddnmf {

inline constexpr const char* kMediaType = "application/vnd.3gpp-prose-pc3a+xml"; // 10.5.2

// Table 11.4.2.8.1.
enum class Cause : std::uint8_t {
    InvalidApplication = 1,
    UnknownApplicationId = 2,
    UeAuthorizationFailure = 3,
    UnknownCode = 4,
    InvalidMic = 5,
    InvalidCounter = 6,
    InvalidMessageFormat = 7,
    ScopeViolation = 8,
    UnknownEntry = 10,
    NoExtension = 12, // application-controlled extension
    NoValidCode = 17,
};

enum class Command : std::uint8_t { Announce = 1, Monitor = 2, MetadataUpdate = 5 }; // 11.4.2.2

struct DiscoveryRequest { // DiscReq-info
    std::int64_t transaction = 0;
    int command = 0;
    std::string application_id; // the ProSe application ID
    std::string os_id;          // 32 hexadecimal digits, small
    std::string os_app_id;
    std::uint32_t entry = 0;
    std::optional<std::int64_t> timer; // minutes; 0: stop
    std::optional<std::string> metadata;
    std::optional<Plmn> announcing_plmn;
    std::optional<int> extension; // the ACE enabled indicator
};

struct MatchReport { // MatchRep-info
    std::int64_t transaction = 0;
    std::vector<std::uint8_t> message; // the discovery message as it was heard
    Plmn monitored_plmn;
    std::optional<Plmn> visited_plmn;
    std::uint32_t counter = 0;
    bool metadata = false;
};

// A transaction that is refused, with its number.
struct Unreadable {
    std::int64_t transaction = 0;
    bool restricted = false; // restricted discovery, which this DDNMF does not serve
};

struct Request {
    bool match_report = false; // MATCH_REPORT, else DISCOVERY_REQUEST
    std::vector<std::variant<DiscoveryRequest, MatchReport, Unreadable>> transactions;
};
// Nothing: not a message of PC3a that this DDNMF knows.
std::optional<Request> parse_request(const std::string& document);

struct AnnounceAnswer { // response-announce
    std::int64_t transaction = 0;
    std::uint32_t entry = 0;
    struct Granted {
        Code code{};
        std::int64_t minutes = 0; // T5060
        DiscoveryKey key{};
        std::optional<int> extension;
    };
    std::optional<Granted> granted; // none: the entry is removed
};
struct MonitorAnswer { // response-monitor
    std::int64_t transaction = 0;
    std::uint32_t entry = 0;
    struct Granted {
        Code code{};
        Code mask{};
        std::int64_t minutes = 0; // T5064
        std::optional<int> extension;
    };
    std::optional<Granted> granted;
};
struct MatchAnswer { // match-ack
    std::int64_t transaction = 0;
    std::string application_id;
    std::int64_t minutes = 0;            // T5072
    std::int64_t refresh_minutes = 0;    // T5074
    std::optional<std::string> metadata; // with its index mask
};
struct Reject { // response-reject, match-reject
    std::int64_t transaction = 0;
    Cause cause = Cause::InvalidMessageFormat;
};
using Answer = std::variant<AnnounceAnswer, MonitorAnswer, MatchAnswer, Reject>;

// The DISCOVERY_RESPONSE or the MATCH_REPORT_ACK.
std::string write_response(bool match_report,
                           const std::vector<Answer>& answers,
                           std::int64_t unix_seconds,
                           int max_offset);

} // namespace ddnmf
