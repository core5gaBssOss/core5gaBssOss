#pragma once

// Gets objects from the servers of content providers (reference point Nmb8, pull). Only from hosts
// that the operator named: an application names the address, so without this it could make the
// MBSTF ask any server inside the network.

#include "sbi_core/http2_client.hpp"

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "distribution.hpp"

namespace mbstf {

struct ContentRules {
    std::vector<std::string> hosts; // a name, "*.name" for those below it, or "*" for all
    std::size_t most_octets = 0;
};

// Whether `url` is https at one of these hosts, without a user name in it.
bool may_fetch(const ContentRules& rules, const std::string& url);

class ContentSource {
public:
    ContentSource(sbi_core::http2::Client& client, ContentRules rules);
    void set(ContentRules rules);
    std::optional<Fetched> get(const std::string& url);

private:
    sbi_core::http2::Client& client_;
    std::mutex mutex_;
    ContentRules rules_;
};

} // namespace mbstf
