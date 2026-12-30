#include "text.hpp"

namespace smsc {

namespace {

// The code of an ASCII character; those that are not named here have the same in both.
std::optional<std::uint8_t> septet_of(char c) {
    switch (c) {
        case '@':
            return 0x00;
        case '$':
            return 0x02;
        case '_':
            return 0x11;
        case '\n':
        case '\r':
            return static_cast<std::uint8_t>(c);
        case '[':
        case '\\':
        case ']':
        case '^':
        case '`':
        case '{':
        case '|':
        case '}':
        case '~':
            return std::nullopt; // of the extension table
        default:
            return c >= 0x20 && c < 0x7f ? std::optional(static_cast<std::uint8_t>(c))
                                         : std::nullopt;
    }
}
char ascii_of(std::uint8_t septet) {
    switch (septet) {
        case 0x00:
            return '@';
        case 0x02:
            return '$';
        case 0x11:
            return '_';
        default: {
            const auto c = static_cast<char>(septet);
            return septet_of(c) == septet ? c : '?';
        }
    }
}

} // namespace

std::optional<Text> encode_text(const std::string& text) {
    if (text.empty() || text.size() > 160) {
        return std::nullopt;
    }
    Text out;
    out.septets = static_cast<std::uint8_t>(text.size());
    out.user_data.assign((text.size() * 7 + 7) / 8, 0);
    std::size_t bit = 0;
    for (const char c : text) {
        const auto septet = septet_of(c);
        if (!septet.has_value()) {
            return std::nullopt;
        }
        for (int i = 0; i < 7; ++i, ++bit) {
            if (((*septet >> i) & 1) != 0) {
                out.user_data[bit / 8] |= static_cast<std::uint8_t>(1U << (bit % 8));
            }
        }
    }
    return out;
}

std::optional<std::string> read_text(const Submit& submit) {
    if (submit.user_data_header) {
        return std::nullopt;
    }
    std::string out;
    const auto& data = submit.user_data;
    if (submit.data_coding_scheme == 0x00) {
        for (std::size_t n = 0; n < submit.user_data_length && (n * 7 + 6) / 8 < data.size(); ++n) {
            std::uint8_t septet = 0;
            for (std::size_t i = 0; i < 7; ++i) {
                const auto bit = n * 7 + i;
                septet |= static_cast<std::uint8_t>(((data[bit / 8] >> (bit % 8)) & 1U) << i);
            }
            out += ascii_of(septet);
        }
        return out;
    }
    if (submit.data_coding_scheme == 0x08) { // UCS2, the high octet first
        for (std::size_t i = 0; i + 1 < data.size(); i += 2) {
            out += data[i] == 0 && data[i + 1] < 0x80 ? static_cast<char>(data[i + 1]) : '?';
        }
        return out;
    }
    return std::nullopt;
}

} // namespace smsc
