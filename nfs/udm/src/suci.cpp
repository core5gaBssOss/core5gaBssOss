#include "suci.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <stdexcept>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/suci.hpp"
#include "tbcd_core/tbcd.hpp"

namespace udm {

namespace {

bool all_digits(const std::string& text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace

SuciOpener::SuciOpener(const nlohmann::json& settings, const std::string& certs_dir)
    : accept_null_scheme_(settings.value("accept_null_scheme", true)) {
    for (const auto& one : settings.value("keys", nlohmann::json::array())) {
        const int id = one.at("id").get<int>();
        const auto profile = one.at("profile").get<std::string>();
        const auto path = std::filesystem::path(certs_dir) /
                          one.at("private_key_file").get<std::string>(); // absolute: stays
        std::ifstream file(path);
        std::string text;
        file >> text;
        const auto key = aka_crypto::from_hex<32>(text);
        if (id < 0 || id > 255 || (profile != "A" && profile != "B")) {
            throw std::runtime_error("suci.keys: an id is 0 to 255 and a profile is A or B");
        }
        if (!key) {
            throw std::runtime_error("suci.keys: " + path.string() + " has not 64 hex digits");
        }
        if (!keys_.emplace(std::pair{id, profile.front()}, *key).second) {
            throw std::runtime_error("suci.keys: two keys of one profile have the same id");
        }
    }
}

std::optional<std::string> SuciOpener::open(const std::string& supi_or_suci) const {
    if (!supi_or_suci.starts_with("suci-")) {
        return supi_or_suci;
    }
    // TS 29.571 SupiOrSuci: "suci-0-<mcc>-<mnc>-..." for an IMSI, "suci-1-<realm>-..." for a NAI,
    // whose realm may have hyphens itself; then routing indicator, scheme, key ID, scheme output.
    static const std::regex form("suci-(?:0-([0-9]{3})-([0-9]{2,3})|1-([^@]+?))-([0-9]{1,4})-"
                                 "([0-9A-F])-([0-9]{1,3})-([^@]*)");
    std::smatch part;
    if (supi_or_suci.size() > 1024 || !std::regex_match(supi_or_suci, part, form)) {
        return std::nullopt;
    }
    const bool imsi = part[1].matched;
    const auto scheme = part.str(5);
    const auto output = part.str(7);
    // TS 23.003 2.2B: the username of a NAI may be empty (anonymous).
    const auto supi = [&](const std::string& user) -> std::optional<std::string> {
        if (!imsi) {
            return "nai-" + user + "@" + part.str(3);
        }
        const auto digits = part.str(1) + part.str(2) + user;
        return all_digits(user) && digits.size() <= 15 ? std::optional("imsi-" + digits)
                                                       : std::nullopt;
    };
    if (scheme == "0") {
        // TS 29.503 annex C (ADR-0912): the MSIN as digits.
        return accept_null_scheme_ ? supi(output) : std::nullopt;
    }
    const char profile = scheme == "1" ? 'A' : scheme == "2" ? 'B' : 0;
    const auto key = keys_.find({std::stoi(part.str(6)), profile});
    const auto octets = aka_crypto::from_hex(output);
    if (key == keys_.end() || !octets) {
        return std::nullopt;
    }
    const auto plain = profile == 'A' ? aka_crypto::deconceal_profile_a(*octets, key->second)
                                      : aka_crypto::deconceal_profile_b(*octets, key->second);
    if (!plain) {
        return std::nullopt;
    }
    return supi(imsi ? tbcd_core::decode_tbcd(*plain) : std::string(plain->begin(), plain->end()));
}

} // namespace udm
