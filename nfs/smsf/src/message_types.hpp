#pragma once

// ADR-1113: the operator's table of SMS message types (the business table smsf.message_type,
// edited on the console): which SMS are allowed, how urgent they are, how many are taken, and how
// often one is sent to a phone that does not answer.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "mt_sms.hpp"

namespace smsf {

// What an SMS-SUBMIT or SMS-DELIVER says about itself.
struct SmsFacts {
    bool from_phone = false;
    std::string other_party; // digits; empty: a name instead of a number
    std::uint8_t protocol = 0;
    std::string message_class = "none"; // TS 23.038 clause 4: "0" to "3"
};
// nullopt: the TPDU is too short to have TP-PID and TP-DCS.
std::optional<SmsFacts> facts_of(std::span<const std::uint8_t> tpdu, bool submit);

struct MessageType {
    std::string name;
    std::int64_t place = 0;
    std::optional<bool> from_phone;
    std::string number_begins;
    std::optional<int> protocol;
    std::optional<std::string> message_class;
    bool refused = false;
    std::uint8_t cause = 21; // TS 24.011 8.2.5.4: short message transfer rejected
    Priority priority = Priority::Normal;
    std::optional<std::uint32_t> per_second;
    std::optional<std::uint32_t> per_subscriber_minute;
    MtOptions delivery() const; // priority, repeats and times
    std::optional<std::size_t> repeats;
    std::optional<std::chrono::seconds> repeat_after;
    std::optional<std::chrono::seconds> report_within;
};

class MessageTypes {
public:
    // Throws when a row does not have what the table declares.
    explicit MessageTypes(const std::vector<nlohmann::json>& rows = {});

    // nullptr: no type fits.
    const MessageType* of(const SmsFacts& sms) const;
    std::size_t size() const { return types_.size(); }

private:
    std::vector<MessageType> types_; // by place, then name
};

// How many of each type came. Counts for whole seconds and minutes, of this SMSF alone.
class MessageLimits {
public:
    using Clock = std::chrono::steady_clock;

    // Counts the SMS; false: there were too many already.
    bool
    take(const MessageType& type, const std::string& supi, Clock::time_point now = Clock::now());

private:
    std::mutex mutex_;
    std::int64_t second_ = -1;
    std::int64_t minute_ = -1;
    std::unordered_map<std::string, std::uint32_t> in_second_; // by type
    std::unordered_map<std::string, std::uint32_t> in_minute_; // by type and subscriber
};

} // namespace smsf
