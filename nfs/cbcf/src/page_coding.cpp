#include "page_coding.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>

namespace cbcf {

namespace {

constexpr std::size_t kPageOctets = 82;
constexpr std::size_t kPageSeptets = 93;
constexpr std::size_t kMostPages = 15;
constexpr std::uint8_t kCr = 0x0d;
constexpr std::uint8_t kEscape = 0x1b;

// TS 23.038 6.2.1. The place of a character is its code; 0x1b is the escape.
constexpr std::u16string_view kAlphabet =
    u"@£$¥èéùìòÇ\nØø\rÅåΔ_ΦΓΛΩΠΨΣΘΞ\uffffÆæßÉ !\"#¤%&'()*+,-./0123456789:;<=>?"
    u"¡ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÑÜ§¿abcdefghijklmnopqrstuvwxyzäöñüà";
static_assert(kAlphabet.size() == 128);
struct Extended {
    char16_t character;
    std::uint8_t code;
};
// 6.2.1.1
constexpr std::array<Extended, 9> kExtension{{{u'^', 0x14},
                                              {u'{', 0x28},
                                              {u'}', 0x29},
                                              {u'\\', 0x2f},
                                              {u'[', 0x3c},
                                              {u'~', 0x3d},
                                              {u']', 0x3e},
                                              {u'|', 0x40},
                                              {u'€', 0x65}}};

// 5: coding group 0000 by its bits 3 to 0.
constexpr std::array<std::string_view, 15> kLanguages{
    "de", "en", "it", "fr", "es", "nl", "sv", "da", "pt", "fi", "no", "el", "tr", "hu", "pl"};

// nullopt: not UTF-8, or a character that UCS2 does not have.
std::optional<std::u16string> ucs2_of(std::string_view text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i]);
        const std::size_t length = first < 0x80              ? 1
                                   : (first & 0xe0U) == 0xc0 ? 2
                                   : (first & 0xf0U) == 0xe0 ? 3
                                                             : 0;
        if (length == 0 || i + length > text.size()) {
            return std::nullopt;
        }
        std::uint32_t code = length == 1 ? first : first & (0xffU >> (length + 1));
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xc0U) != 0x80) {
                return std::nullopt;
            }
            code = (code << 6U) | (next & 0x3fU);
        }
        const bool too_long = (length == 2 && code < 0x80) || (length == 3 && code < 0x800);
        if (too_long || (code >= 0xd800 && code <= 0xdfff)) {
            return std::nullopt;
        }
        out.push_back(static_cast<char16_t>(code));
        i += length;
    }
    return out;
}

// The one or two septets of a character; empty when the alphabet does not have it.
std::vector<std::uint8_t> septets_of(char16_t character) {
    if (const auto at = kAlphabet.find(character);
        at != std::u16string_view::npos && at != kEscape) {
        return {static_cast<std::uint8_t>(at)};
    }
    const auto* const it = std::ranges::find(kExtension, character, &Extended::character);
    return it == kExtension.end() ? std::vector<std::uint8_t>{}
                                  : std::vector<std::uint8_t>{kEscape, it->code};
}

// 6.1.2.2
std::vector<std::uint8_t> packed(const std::vector<std::uint8_t>& septets) {
    std::vector<std::uint8_t> out((septets.size() * 7 + 7) / 8, 0);
    for (std::size_t i = 0; i < septets.size() * 7; ++i) {
        if (((septets[i / 7] >> (i % 7)) & 1U) != 0) {
            out[i / 8] = static_cast<std::uint8_t>(out[i / 8] | (1U << (i % 8)));
        }
    }
    return out;
}

void add_page(std::vector<std::uint8_t>& contents, const std::vector<std::uint8_t>& page) {
    contents.insert(contents.end(), page.begin(), page.end());
    contents.resize(contents.size() + kPageOctets - page.size(), 0);
    contents.push_back(static_cast<std::uint8_t>(page.size()));
    ++contents.front();
}

} // namespace

tl::expected<Pages, std::string> pages_of(std::string_view text, const std::string& language) {
    const auto letter = [](unsigned char c) { return std::islower(c) != 0; };
    if (!language.empty() && (language.size() != 2 || !std::ranges::all_of(language, letter))) {
        return tl::make_unexpected("the language is not two small letters of ISO 639");
    }
    const auto characters = ucs2_of(text);
    if (!characters.has_value()) {
        return tl::make_unexpected("the text has a character that UCS2 does not have");
    }
    if (characters->empty()) {
        return tl::make_unexpected("the text is empty");
    }
    Pages out;
    out.contents.push_back(0); // the number of pages

    if (std::ranges::none_of(*characters, [](char16_t c) { return septets_of(c).empty(); })) {
        std::vector<std::uint8_t> prefix;
        if (language.empty()) {
            out.coding = 0x0f;
        } else if (const auto* const known = std::ranges::find(kLanguages, language);
                   known != kLanguages.end()) {
            out.coding = static_cast<std::uint8_t>(known - kLanguages.begin());
        } else {
            out.coding = 0x10;
            prefix = {static_cast<std::uint8_t>(language[0]),
                      static_cast<std::uint8_t>(language[1]),
                      kCr};
        }
        auto page = prefix;
        const auto finish = [&] {
            if (page.size() % 8 == 7) { // else the padding would read as an "@", 6.1.2.3.1
                page.push_back(kCr);
            }
            add_page(out.contents, packed(page));
            page = prefix;
        };
        for (const auto c : *characters) {
            const auto next = septets_of(c);
            if (page.size() + next.size() > kPageSeptets) {
                finish();
            }
            page.insert(page.end(), next.begin(), next.end());
        }
        finish();
    } else {
        std::vector<std::uint8_t> prefix;
        out.coding = 0x48; // general data coding, UCS2, no message class
        if (!language.empty()) {
            out.coding = 0x11;
            prefix = packed(
                {static_cast<std::uint8_t>(language[0]), static_cast<std::uint8_t>(language[1])});
        }
        auto page = prefix;
        for (const auto c : *characters) {
            if (page.size() + 2 > kPageOctets) {
                add_page(out.contents, page);
                page = prefix;
            }
            page.push_back(static_cast<std::uint8_t>(c >> 8U));
            page.push_back(static_cast<std::uint8_t>(c & 0xffU));
        }
        add_page(out.contents, page);
    }
    if (out.contents.front() > kMostPages) {
        return tl::make_unexpected("the text needs more than 15 pages");
    }
    return out;
}

} // namespace cbcf
