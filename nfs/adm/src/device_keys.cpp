#include "device_keys.hpp"

#include <nlohmann/json.hpp>

#include <fstream>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace adm {

std::expected<DeviceKeys, std::string> DeviceKeys::read(const std::string& path) {
    std::ifstream in(path);
    if (!in) {
        return std::unexpected("it cannot be opened: " + path);
    }
    const auto all = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
    if (!all.is_object()) {
        return std::unexpected("it is no JSON object: " + path);
    }
    std::map<aiot::Bytes, aiot::Bytes> keys;
    for (const auto& [name, value] : all.items()) {
        const auto device = aka_crypto::eap::base64_decode(name);
        if (!device.has_value()) {
            return std::unexpected("no Base64: " + name);
        }
        if (const auto layout = aiot::parse_device_id(*device); !layout.has_value()) {
            return std::unexpected(name + ": " + layout.error());
        }
        const auto key = value.is_string() ? aka_crypto::from_hex(value.get<std::string>())
                                           : std::optional<aiot::Bytes>{};
        if (!key.has_value() || key->size() < 16) {
            return std::unexpected(name + ": its key does not have 32 or more hexadecimal digits");
        }
        keys.emplace(*device, *key);
    }
    return DeviceKeys(std::move(keys));
}

const aiot::Bytes* DeviceKeys::key_of(const aiot::Bytes& device) const {
    const auto it = keys_.find(device);
    return it == keys_.end() ? nullptr : &it->second;
}

std::vector<aiot::Bytes> DeviceKeys::devices(const std::vector<aiot::FilterElement>* filter) const {
    std::vector<aiot::Bytes> out;
    for (const auto& [device, key] : keys_) {
        if (filter == nullptr || aiot::matches(*filter, device)) {
            out.push_back(device);
        }
    }
    return out;
}

} // namespace adm
