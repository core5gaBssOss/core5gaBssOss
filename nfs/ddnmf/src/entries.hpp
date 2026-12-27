#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "aka_crypto/aead.hpp"
#include "codes.hpp"
#include "nf_config/state_map.hpp"

namespace ddnmf {

// The discovery entries in the contexts of the phones (TS 24.554 6.2.2.3, 6.2.4.3). They are in
// `state` too, encrypted: they have the discovery keys (TS 33.117 4.2.3.2.3).
class Entries {
public:
    using Clock = std::chrono::system_clock;

    struct Entry {
        std::string supi;
        std::uint32_t id = 0; // 1 to 65535, of this phone
        bool announces = false;
        std::string application_id;
        std::string os_app_id;
        Code code{}; // who announces, and the version of the metadata: only of an announcement
        DiscoveryKey key{};
        std::string metadata;
        Clock::time_point code_until; // T5060: until then the phone may announce it
        Clock::time_point until;      // T5061, T5065: until then the entry is here
    };

    // Throws when `state` cannot be read.
    Entries(nf_config::StateMap& state, const aka_crypto::Aes256Key& kek, std::size_t most_per_ue);

    std::optional<Entry> get(const std::string& supi, std::uint32_t id) const;
    // With `entry.id` 0 a new one. Nothing: the phone has too many.
    std::optional<Entry> put(Entry entry);
    void remove(const std::string& supi, std::uint32_t id);
    // The announcement of this code, whatever its version of the metadata.
    std::optional<Entry> announcement_of(const Code& code) const;
    bool announced(const std::string& application_id) const;
    // Forgets those whose time is over.
    void expire();

private:
    using Key = std::pair<std::string, std::uint32_t>;
    static std::string name_of(const Key& key);
    void drop(std::map<Key, Entry>::iterator it);

    nf_config::StateMap& state_;
    const aka_crypto::Aes256Key kek_;
    const std::size_t most_per_ue_;
    mutable std::mutex mutex_;
    std::map<Key, Entry> entries_;
    std::map<Code, Key> by_code_; // the code with metadata index 0
};

} // namespace ddnmf
