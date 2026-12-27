#include "pdu.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string_view>

namespace mmsc {
namespace {

constexpr std::uint8_t kLengthQuote = 31;        // WAP-230-WSP 8.4.2.2
constexpr std::uint8_t kQuote = 127;             // 8.4.2.1
constexpr std::uint8_t kPresentOrAbsolute = 128; // Address-present-token, Absolute-token
constexpr std::uint8_t kInsertOrRelative = 129;  // Insert-address-token, Relative-token
constexpr std::uint8_t kVersion13 = 0x80 | 1U << 4U | 3U;
constexpr std::uint8_t kUtf8 = 0x80 | 106; // IANA MIBenum, Short-integer
constexpr std::uint8_t kUsAscii = 0x80 | 3;

// Reads one field value after another; every reader fails past the end.
class Reader {
public:
    explicit Reader(const Bytes& octets, std::size_t at = 0) : octets_(octets), at_(at) {}

    std::size_t at() const { return at_; }
    bool done() const { return at_ >= octets_.size(); }
    std::optional<std::uint8_t> peek() const {
        return done() ? std::nullopt : std::optional(octets_[at_]);
    }
    std::optional<std::uint8_t> octet() {
        const auto value = peek();
        at_ += value ? 1U : 0U;
        return value;
    }
    // Value-length or the Short-length of a Long-integer.
    std::optional<std::size_t> length() {
        const auto first = octet();
        if (!first || *first > kLengthQuote) {
            return std::nullopt;
        }
        if (*first < kLengthQuote) {
            return *first;
        }
        std::size_t value = 0;
        for (int i = 0; i < 5; ++i) { // Uintvar-integer: at most 5 octets
            const auto next = octet();
            if (!next) {
                return std::nullopt;
            }
            value = value << 7U | (*next & 0x7FU);
            if ((*next & 0x80U) == 0) {
                return value;
            }
        }
        return std::nullopt;
    }
    std::optional<std::string> text() {
        if (peek() == kQuote) {
            ++at_;
        }
        const auto from =
            octets_.begin() + static_cast<std::ptrdiff_t>(std::min(at_, octets_.size()));
        const auto end = std::find(from, octets_.end(), std::uint8_t{0});
        if (end == octets_.end()) {
            return std::nullopt;
        }
        at_ = static_cast<std::size_t>(end - octets_.begin()) + 1;
        return std::string(from, end);
    }
    std::optional<std::uint64_t> long_integer() {
        const auto size = octet();
        if (!size || *size == 0 || *size > 8 || octets_.size() - at_ < *size) {
            return std::nullopt;
        }
        std::uint64_t value = 0;
        for (int i = 0; i < *size; ++i) {
            value = value << 8U | octets_[at_++];
        }
        return value;
    }
    std::optional<std::string> encoded_string() {
        const auto first = peek();
        if (!first) {
            return std::nullopt;
        }
        if (*first > kLengthQuote) {
            return text();
        }
        if (!length()) {
            return std::nullopt;
        }
        const auto charset = octet();
        if (charset != kUtf8 && charset != kUsAscii) {
            return std::nullopt;
        }
        return text();
    }
    // The whole of the next value, whatever it is (8.4.1.2: the first octet tells its length).
    std::optional<Bytes> value() {
        const std::size_t from = at_;
        const auto first = peek();
        if (!first) {
            return std::nullopt;
        }
        if (*first >= 128) {
            ++at_;
        } else if (*first > kLengthQuote) {
            if (!text()) {
                return std::nullopt;
            }
        } else {
            const auto size = length();
            if (!size || octets_.size() - at_ < *size) {
                return std::nullopt;
            }
            at_ += *size;
        }
        return Bytes(octets_.begin() + static_cast<std::ptrdiff_t>(from),
                     octets_.begin() + static_cast<std::ptrdiff_t>(at_));
    }

private:
    const Bytes& octets_;
    std::size_t at_;
};

void put_text(Bytes& out, std::string_view text) {
    if (!text.empty() && static_cast<std::uint8_t>(text.front()) >= 128) {
        out.push_back(kQuote);
    }
    // An end-of-string inside the text would make the rest of it the next field.
    std::copy_if(text.begin(), text.end(), std::back_inserter(out), [](char c) { return c != 0; });
    out.push_back(0);
}

Bytes with_length(const Bytes& value) {
    Bytes out;
    if (value.size() < kLengthQuote) {
        out.push_back(static_cast<std::uint8_t>(value.size()));
    } else {
        out.push_back(kLengthQuote);
        Bytes size;
        for (std::size_t left = value.size(); size.empty() || left != 0; left >>= 7U) {
            size.push_back(static_cast<std::uint8_t>((left & 0x7FU) | (size.empty() ? 0U : 0x80U)));
        }
        out.insert(out.end(), size.rbegin(), size.rend());
    }
    out.insert(out.end(), value.begin(), value.end());
    return out;
}

Bytes long_integer_value(std::uint64_t value) {
    Bytes digits;
    do {
        digits.insert(digits.begin(), static_cast<std::uint8_t>(value & 0xFFU));
        value >>= 8U;
    } while (value != 0);
    digits.insert(digits.begin(), static_cast<std::uint8_t>(digits.size()));
    return digits;
}

Bytes string_value(const std::string& utf8) {
    Bytes out;
    if (std::all_of(
            utf8.begin(), utf8.end(), [](char c) { return static_cast<std::uint8_t>(c) < 128; }) &&
        (utf8.empty() || static_cast<std::uint8_t>(utf8.front()) >= 32)) {
        put_text(out, utf8);
        return out;
    }
    Bytes inner{kUtf8};
    put_text(inner, utf8);
    return with_length(inner);
}

// WAP-230-WSP table 40, those that a multimedia message has at its top level.
std::string well_known_media(std::uint8_t number) {
    switch (number) {
        case 0x03:
            return "text/plain";
        case 0x1D:
            return "image/gif";
        case 0x1E:
            return "image/jpeg";
        case 0x20:
            return "image/png";
        case 0x23:
            return "application/vnd.wap.multipart.mixed";
        case 0x26:
            return "application/vnd.wap.multipart.alternative";
        case 0x33:
            return "application/vnd.wap.multipart.related";
        default:
            return "";
    }
}

} // namespace

std::string content_class_name(std::uint8_t value) {
    static constexpr std::string_view kNames[] = {"text",
                                                  "image-basic",
                                                  "image-rich",
                                                  "video-basic",
                                                  "video-rich",
                                                  "megapixel",
                                                  "content-basic",
                                                  "content-rich"};
    return value >= 128 && value < 128 + std::size(kNames) ? std::string(kNames[value - 128]) : "";
}

std::string message_class_name(std::uint8_t value) {
    static constexpr std::string_view kNames[] = {
        "Personal", "Advertisement", "Informational", "Auto"};
    return value >= 128 && value < 128 + std::size(kNames) ? std::string(kNames[value - 128]) : "";
}

Pdu::Pdu(MessageType type) {
    set_octet(FieldName::kMessageType, static_cast<std::uint8_t>(type));
    set_octet(FieldName::kMmsVersion, kVersion13);
}

std::optional<Pdu> Pdu::decode(const Bytes& octets) {
    Pdu pdu;
    Reader in(octets);
    while (!in.done()) {
        Field field;
        if (*in.peek() >= 128) {
            field.name = static_cast<std::uint8_t>(*in.octet() & 0x7FU);
        } else {
            const auto name = in.text();
            if (!name || name->empty()) {
                return std::nullopt;
            }
            field.extension = *name;
        }
        auto value = in.value();
        if (!value) {
            return std::nullopt;
        }
        field.value = std::move(*value);
        const bool last = field.name == static_cast<std::uint8_t>(FieldName::kContentType);
        pdu.fields_.push_back(std::move(field));
        if (last) { // chapter 7: the content follows it
            pdu.content_.assign(octets.begin() + static_cast<std::ptrdiff_t>(in.at()),
                                octets.end());
            break;
        }
    }
    if (pdu.fields_.empty() ||
        pdu.fields_.front().name != static_cast<std::uint8_t>(FieldName::kMessageType) ||
        pdu.type() < 128) {
        return std::nullopt;
    }
    return pdu;
}

Bytes Pdu::encode() const {
    Bytes out;
    const auto put = [&out](const Field& field) {
        if (field.name != 0) {
            out.push_back(static_cast<std::uint8_t>(field.name | 0x80U));
        } else {
            put_text(out, field.extension);
        }
        out.insert(out.end(), field.value.begin(), field.value.end());
    };
    const auto rank = [](const Field& field) {
        switch (static_cast<FieldName>(field.name)) {
            case FieldName::kMessageType:
                return 0;
            case FieldName::kTransactionId:
                return 1;
            case FieldName::kMmsVersion:
                return 2;
            case FieldName::kContentType:
                return 4;
            default:
                return 3;
        }
    };
    for (int place = 0; place <= 4; ++place) {
        for (const auto& field : fields_) {
            if (rank(field) == place) {
                put(field);
            }
        }
    }
    out.insert(out.end(), content_.begin(), content_.end());
    return out;
}

std::uint8_t Pdu::version_major() const {
    return static_cast<std::uint8_t>(octet(FieldName::kMmsVersion).value_or(0) >> 4U & 7U);
}

const Bytes* Pdu::raw(FieldName name) const {
    const auto it = std::find_if(fields_.begin(), fields_.end(), [name](const Field& field) {
        return field.name == static_cast<std::uint8_t>(name);
    });
    return it == fields_.end() ? nullptr : &it->value;
}

std::optional<std::uint8_t> Pdu::octet(FieldName name) const {
    const auto* value = raw(name);
    return value != nullptr && value->size() == 1 && value->front() >= 128
               ? std::optional(value->front())
               : std::nullopt;
}

std::optional<std::string> Pdu::text(FieldName name) const {
    const auto* value = raw(name);
    if (value == nullptr || value->front() <= kLengthQuote || value->front() >= 128) {
        return std::nullopt;
    }
    return Reader(*value).text();
}

std::optional<std::uint64_t> Pdu::long_integer(FieldName name) const {
    const auto* value = raw(name);
    return value == nullptr ? std::nullopt : Reader(*value).long_integer();
}

std::optional<std::string> Pdu::string(FieldName name) const {
    const auto* value = raw(name);
    return value == nullptr || value->front() >= 128 ? std::nullopt
                                                     : Reader(*value).encoded_string();
}

std::vector<std::string> Pdu::strings(FieldName name) const {
    std::vector<std::string> out;
    for (const auto& field : fields_) {
        if (field.name == static_cast<std::uint8_t>(name) && field.value.front() < 128) {
            if (auto value = Reader(field.value).encoded_string()) {
                out.push_back(std::move(*value));
            }
        }
    }
    return out;
}

std::optional<std::string> Pdu::from() const {
    const auto* value = raw(FieldName::kFrom);
    if (value == nullptr) {
        return std::nullopt;
    }
    Reader in(*value);
    if (!in.length()) {
        return std::nullopt;
    }
    const auto token = in.octet();
    if (token == kInsertOrRelative) {
        return "";
    }
    return token == kPresentOrAbsolute ? in.encoded_string() : std::nullopt;
}

std::optional<std::uint64_t> Pdu::time(FieldName name, std::uint64_t now) const {
    const auto* value = raw(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    Reader in(*value);
    if (!in.length()) {
        return std::nullopt;
    }
    const auto token = in.octet();
    const auto seconds = in.long_integer();
    if (!seconds || (token != kPresentOrAbsolute && token != kInsertOrRelative)) {
        return std::nullopt;
    }
    if (token == kPresentOrAbsolute) {
        return seconds;
    }
    return *seconds > UINT64_MAX - now ? UINT64_MAX : now + *seconds;
}

std::string Pdu::content_type() const {
    const auto* value = raw(FieldName::kContentType);
    if (value == nullptr) {
        return "";
    }
    Reader in(*value);
    if (*in.peek() <= kLengthQuote && !in.length()) { // Content-general-form
        return "";
    }
    const auto first = in.peek();
    if (!first) {
        return "";
    }
    if (*first >= 128) {
        return well_known_media(static_cast<std::uint8_t>(*first & 0x7FU));
    }
    return *first > kLengthQuote ? in.text().value_or("") : "";
}

void Pdu::remove(FieldName name) {
    std::erase_if(fields_, [name](const Field& field) {
        return field.name == static_cast<std::uint8_t>(name);
    });
}

Pdu& Pdu::set(FieldName name, Bytes value) {
    remove(name);
    fields_.push_back({static_cast<std::uint8_t>(name), "", std::move(value)});
    return *this;
}

Pdu& Pdu::set_octet(FieldName name, std::uint8_t value) {
    return set(name, {value});
}

Pdu& Pdu::set_text(FieldName name, const std::string& value) {
    Bytes out;
    put_text(out, value);
    return set(name, std::move(out));
}

Pdu& Pdu::set_long_integer(FieldName name, std::uint64_t value) {
    return set(name, long_integer_value(value));
}

Pdu& Pdu::set_string(FieldName name, const std::string& utf8) {
    return set(name, string_value(utf8));
}

Pdu& Pdu::set_from(const std::string& address) {
    Bytes inner{kPresentOrAbsolute};
    const auto value = string_value(address);
    inner.insert(inner.end(), value.begin(), value.end());
    return set(FieldName::kFrom, with_length(inner));
}

Pdu& Pdu::set_relative_time(FieldName name, std::uint64_t seconds) {
    Bytes inner{kInsertOrRelative};
    const auto value = long_integer_value(seconds);
    inner.insert(inner.end(), value.begin(), value.end());
    return set(name, with_length(inner));
}

Pdu& Pdu::copy(const Pdu& other, FieldName name) {
    remove(name);
    std::copy_if(
        other.fields_.begin(),
        other.fields_.end(),
        std::back_inserter(fields_),
        [name](const Field& field) { return field.name == static_cast<std::uint8_t>(name); });
    return *this;
}

Pdu& Pdu::set_content_of(const Pdu& other) {
    if (const auto* type = other.raw(FieldName::kContentType)) {
        set(FieldName::kContentType, *type);
        content_ = other.content_;
    }
    return *this;
}

std::optional<std::string> phone_number(const std::string& address) {
    static constexpr std::string_view kType = "/TYPE=PLMN";
    if (!address.ends_with(kType)) {
        return std::nullopt;
    }
    std::string out;
    for (const char c : std::string_view(address).substr(0, address.size() - kType.size())) {
        if (std::isdigit(static_cast<unsigned char>(c)) != 0 || (c == '+' && out.empty())) {
            out.push_back(c);
        } else if (c != '-' && c != '.') { // written-sep
            return std::nullopt;
        }
    }
    return out.empty() || out == "+" ? std::nullopt : std::optional(out);
}

} // namespace mmsc
