#include "aka_crypto/key_ring.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "aka_crypto/hex.hpp"

namespace aka_crypto {

KeyRing KeyRing::from_file(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("cannot read the key file " + path);
    }
    KeyRing ring;
    std::string line;
    for (int number = 1; std::getline(file, line); ++number) {
        std::istringstream words(line);
        std::string id;
        std::string hex;
        std::string more;
        if (!(words >> id)) {
            continue;
        }
        words >> hex;
        const auto key = from_hex<32>(hex);
        const bool known =
            std::ranges::any_of(ring.keys_, [&](const auto& one) { return one.first == id; });
        if (!key || known || words >> more) {
            throw std::runtime_error(path + ", line " + std::to_string(number) +
                                     ": expected a new id and 64 hex digits");
        }
        ring.keys_.emplace_back(id, *key);
    }
    if (ring.keys_.empty()) {
        throw std::runtime_error("no key in " + path);
    }
    return ring;
}

std::optional<std::string> KeyRing::seal(std::string_view plain, std::string_view context) const {
    const std::vector<std::uint8_t> octets(plain.begin(), plain.end());
    const auto sealed = aes256gcm_seal(keys_.front().second, octets, context);
    return sealed ? std::optional(to_hex(*sealed)) : std::nullopt;
}

std::optional<std::string>
KeyRing::open(std::string_view id, const std::string& sealed_hex, std::string_view context) const {
    const auto key = std::ranges::find_if(keys_, [&](const auto& one) { return one.first == id; });
    const auto sealed = from_hex(sealed_hex);
    if (key == keys_.end() || !sealed) {
        return std::nullopt;
    }
    const auto plain = aes256gcm_open(key->second, *sealed, context);
    return plain ? std::optional(std::string(plain->begin(), plain->end())) : std::nullopt;
}

} // namespace aka_crypto
