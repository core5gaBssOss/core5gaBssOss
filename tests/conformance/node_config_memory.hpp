#pragma once

// The store of node-config in memory, for tests.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <unistd.h>

#include "../../bss/node-config/src/nodes.hpp"

namespace node_config_test {

class Memory final : public node_config::KeyValueStore {
public:
    std::optional<node_config::Entry> get(const std::string& key) override {
        const auto it = data.find(key);
        return it == data.end() ? std::nullopt : std::optional{it->second};
    }
    std::map<std::string, node_config::Entry> list(const std::string& prefix) override {
        std::map<std::string, node_config::Entry> out;
        for (const auto& [key, entry] : data) {
            if (key.starts_with(prefix)) {
                out.emplace(key, entry);
            }
        }
        return out;
    }
    bool put_if(const std::string& key, const std::string& value, std::int64_t revision) override {
        const auto now = get(key);
        if ((now ? now->revision : 0) != revision) {
            return false;
        }
        put(key, value);
        return true;
    }
    void put(const std::string& key, const std::string& value) override {
        data[key] = {value, ++last};
    }
    void remove(const std::string& key) override { data.erase(key); }

    std::map<std::string, node_config::Entry> data;
    std::int64_t last = 0;
};

inline aka_crypto::KeyRing test_ring() {
    const auto path =
        std::filesystem::temp_directory_path() / ("settings-keys-" + std::to_string(::getpid()));
    std::ofstream(path) << "1 " << std::string(64, '7') << "\n";
    auto ring = aka_crypto::KeyRing::from_file(path.string());
    std::filesystem::remove(path);
    return ring;
}

} // namespace node_config_test
