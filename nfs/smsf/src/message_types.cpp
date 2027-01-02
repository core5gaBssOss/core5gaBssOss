#include "message_types.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

#include "sms_core/sms.hpp"

namespace smsf {

using nlohmann::json;

std::optional<SmsFacts> facts_of(std::span<const std::uint8_t> tpdu, bool submit) {
    // TS 23.040 9.2.2.2 SMS-SUBMIT: first octet, TP-MR, TP-DA, TP-PID, TP-DCS;
    // 9.2.2.1 SMS-DELIVER: first octet, TP-OA, TP-PID, TP-DCS.
    const std::size_t address_at = submit ? 2 : 1;
    if (tpdu.size() <= address_at) {
        return std::nullopt;
    }
    std::size_t consumed = 0;
    const auto address = sms_core::decode_tp_address(tpdu.subspan(address_at), consumed);
    if (!address || tpdu.size() < address_at + consumed + 2) {
        return std::nullopt;
    }
    SmsFacts out{.from_phone = submit,
                 .other_party = address->alphanumeric() ? std::string() : address->digits,
                 .protocol = tpdu[address_at + consumed]};
    const auto coding = tpdu[address_at + consumed + 1];
    // TS 23.038 clause 4: the groups 00xx and 01xx have a class when bit 4 is set, 1111 always.
    if (((coding & 0x80) == 0 && (coding & 0x10) != 0) || (coding & 0xF0) == 0xF0) {
        out.message_class = std::to_string(coding & 0x03);
    }
    return out;
}

MtOptions MessageType::delivery() const {
    return {.priority = priority,
            .repeats = repeats,
            .repeat_after = repeat_after,
            .report_within = report_within};
}

MessageTypes::MessageTypes(const std::vector<json>& rows) {
    for (const auto& row : rows) {
        const auto text = [&row](const char* name) -> std::optional<std::string> {
            const auto value = row.value(name, json());
            return value.is_string() && value != "" ? std::optional(value.get<std::string>())
                                                    : std::nullopt;
        };
        const auto number = [&row](const char* name) -> std::optional<std::int64_t> {
            const auto value = row.value(name, json());
            return value.is_number_integer() ? std::optional(value.get<std::int64_t>())
                                             : std::nullopt;
        };
        const auto seconds = [&number](const char* name) -> std::optional<std::chrono::seconds> {
            const auto value = number(name);
            return value ? std::optional(std::chrono::seconds(*value)) : std::nullopt;
        };
        MessageType type;
        type.name = row.at("name").get<std::string>();
        type.place = row.at("place").get<std::int64_t>();
        if (const auto direction = text("direction")) {
            type.from_phone = *direction == "from_phone";
        }
        type.number_begins = text("number_begins").value_or("");
        if (const auto protocol = number("protocol")) {
            type.protocol = static_cast<int>(*protocol);
        }
        type.message_class = text("message_class");
        type.refused = row.at("action") == "refuse";
        if (const auto cause = text("cause")) {
            type.cause = static_cast<std::uint8_t>(std::stoi(*cause));
        }
        const auto priority = text("priority").value_or("normal");
        type.priority = priority == "urgent" ? Priority::Urgent
                        : priority == "low"  ? Priority::Low
                                             : Priority::Normal;
        if (const auto most = number("per_second")) {
            type.per_second = static_cast<std::uint32_t>(*most);
        }
        if (const auto most = number("per_subscriber_minute")) {
            type.per_subscriber_minute = static_cast<std::uint32_t>(*most);
        }
        if (const auto repeats = number("repeats")) {
            type.repeats = static_cast<std::size_t>(*repeats);
        }
        type.repeat_after = seconds("repeat_after_seconds");
        type.report_within = seconds("report_within_seconds");
        types_.push_back(std::move(type));
    }
    std::ranges::sort(types_, {}, [](const MessageType& t) { return std::tie(t.place, t.name); });
}

const MessageType* MessageTypes::of(const SmsFacts& sms) const {
    const auto it = std::ranges::find_if(types_, [&sms](const MessageType& t) {
        return (!t.from_phone || *t.from_phone == sms.from_phone) &&
               sms.other_party.starts_with(t.number_begins) &&
               (!t.protocol || *t.protocol == sms.protocol) &&
               (!t.message_class || *t.message_class == sms.message_class);
    });
    return it == types_.end() ? nullptr : &*it;
}

bool MessageLimits::take(const MessageType& type, const std::string& supi, Clock::time_point now) {
    if (!type.per_second && !type.per_subscriber_minute) {
        return true;
    }
    const auto second =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    const std::scoped_lock lock(mutex_);
    if (std::exchange(second_, second) != second) {
        in_second_.clear();
    }
    if (std::exchange(minute_, second / 60) != second / 60) {
        in_minute_.clear();
    }
    const auto of_subscriber = type.name + '\n' + supi;
    if ((type.per_second && in_second_[type.name] >= *type.per_second) ||
        (type.per_subscriber_minute && in_minute_[of_subscriber] >= *type.per_subscriber_minute)) {
        return false;
    }
    if (type.per_second) {
        ++in_second_[type.name];
    }
    if (type.per_subscriber_minute) {
        ++in_minute_[of_subscriber];
    }
    return true;
}

} // namespace smsf
