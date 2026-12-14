#include "capif_logic.hpp"

#include <openssl/crypto.h>

#include <array>
#include <cctype>
#include <cstdint>

namespace capif {

namespace {

// The value of one hex character, or -1.
int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    const char l = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (l >= 'a' && l <= 'f') {
        return l - 'a' + 10;
    }
    return -1;
}

} // namespace

bool has_feature(const std::string& supported_features, unsigned n) {
    if (n == 0) {
        return false;
    }
    // TS 29.571 SupportedFeatures: the last character holds features 1-4, the one before 5-8, ...
    const std::size_t from_end = (n - 1) / 4;
    if (from_end >= supported_features.size()) {
        return false;
    }
    const int v = hex_value(supported_features[supported_features.size() - 1 - from_end]);
    return v >= 0 && ((v >> ((n - 1) % 4)) & 1) == 1;
}

std::string negotiate_features(const std::optional<std::string>& requested,
                               unsigned long supported) {
    unsigned long common = 0;
    if (requested.has_value()) {
        for (char c : *requested) {
            if (hex_value(c) < 0) {
                return "0";
            }
        }
        for (unsigned n = 1; n <= 8 * sizeof(unsigned long); ++n) {
            if (((supported >> (n - 1)) & 1UL) == 1UL && has_feature(*requested, n)) {
                common |= 1UL << (n - 1);
            }
        }
    }
    static constexpr std::array<char, 16> kDigits{
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    if (common == 0) {
        return "0";
    }
    std::string out;
    while (common != 0) {
        out.insert(out.begin(), kDigits[common & 0xFUL]);
        common >>= 4;
    }
    return out;
}

std::vector<sbi_gen::OnboardingCriteria>
unmet_criteria(const std::vector<sbi_gen::OnboardingCriteria>& criteria,
               const std::set<std::string>& supported) {
    std::vector<sbi_gen::OnboardingCriteria> unmet;
    for (const auto& c : criteria) {
        for (const auto& m : c.secMethods) {
            if (!supported.contains(m.value)) {
                unmet.push_back(c);
                break;
            }
        }
    }
    return unmet;
}

bool constant_time_equal(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

} // namespace capif
