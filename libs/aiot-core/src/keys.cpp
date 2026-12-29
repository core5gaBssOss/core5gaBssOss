#include "aiot/keys.hpp"

#include <algorithm>
#include <stdexcept>

namespace aiot {

namespace {

// The `N` least significant octets of the KDF's output.
template <std::size_t N>
std::array<std::uint8_t, N>
derive(const Bytes& key, std::uint8_t function, const std::vector<Bytes>& parameters) {
    const auto all = aka_crypto::generic_kdf(key, function, parameters);
    std::array<std::uint8_t, N> out{};
    std::copy(all.end() - N, all.end(), out.begin());
    return out;
}

const Bytes& checked(const Bytes& root_key) {
    if (root_key.size() < 16) {
        throw std::invalid_argument("the root key of an AIoT device has at least 128 bits");
    }
    return root_key;
}

Bytes octets(std::span<const std::uint8_t> from) {
    return {from.begin(), from.end()};
}

} // namespace

Res response(const Bytes& root_key,
             const Rand& rand_n,
             const Rand& rand_d,
             std::span<const std::uint8_t> device_id) {
    return derive<8>(checked(root_key), 0x8F, {octets(rand_n), octets(rand_d), octets(device_id)});
}

Kaiotf session_key(const Bytes& root_key, const Rand& rand_n, const Rand& rand_d) {
    return derive<16>(checked(root_key), 0x90, {octets(rand_n), octets(rand_d)});
}

TId temporary_id(const Bytes& root_key, std::span<const std::uint8_t> from, const Rand& rand_n) {
    return derive<16>(checked(root_key), 0x92, {octets(from), octets(rand_n)});
}

CommandKeys command_keys(const Kaiotf& key) {
    const auto root = octets(key);
    CommandKeys out;
    static_cast<std::array<std::uint8_t, 16>&>(out.encryption) = derive<16>(root, 0x91, {{0x01}});
    static_cast<std::array<std::uint8_t, 16>&>(out.integrity) = derive<16>(root, 0x91, {{0x02}});
    return out;
}

} // namespace aiot
