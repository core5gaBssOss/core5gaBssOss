#pragma once

#include <expected>
#include <map>
#include <string>
#include <vector>

#include "aiot/identity.hpp"

// The root keys KAIOT_root of the Ambient IoT devices, and what the ADM derives from them,
// TS 33.369 V19.4.0 5.2.2 (ADR-0979).

namespace adm {

class DeviceKeys {
public:
    // From the file {"<device identifier, Base64>": "<key, hexadecimal>"}. Or what is wrong with
    // it; the key itself is never in that text.
    static std::expected<DeviceKeys, std::string> read(const std::string& path);
    explicit DeviceKeys(std::map<aiot::Bytes, aiot::Bytes> keys) : keys_(std::move(keys)) {}

    std::size_t size() const { return keys_.size(); }
    const aiot::Bytes* key_of(const aiot::Bytes& device) const;
    // The devices that the filter chooses, or all.
    std::vector<aiot::Bytes> devices(const std::vector<aiot::FilterElement>* filter) const;

private:
    std::map<aiot::Bytes, aiot::Bytes> keys_;
};

} // namespace adm
