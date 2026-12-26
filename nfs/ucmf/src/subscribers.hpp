#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "nf_config/state_map.hpp"

namespace ucmf {

// Who hears of changes of the dictionary (TS 29.673 V19.2.0 5.2.2.4 to 5.2.2.6).
class Subscribers {
public:
    using Clock = std::chrono::system_clock;

    // Throws when `state` cannot be read.
    Subscribers(sbi_core::http2::Client& client, nf_config::StateMap& state, std::size_t most);

    // Nothing when there are too many.
    std::optional<std::string> add(const std::string& uri, Clock::time_point expires);
    bool remove(const std::string& id);
    // One UcmfNotification to each, or only to `id`. Does not wait; a consumer that does not
    // answer is asked a few times.
    void notify(const nlohmann::json& notification, const std::string& id = {});

private:
    struct Subscription {
        std::string uri;
        Clock::time_point expires;
    };
    void send(const std::string& id, const std::string& uri, const std::string& body);

    sbi_core::http2::Client& client_;
    nf_config::StateMap& state_;
    std::size_t most_;
    std::mutex mutex_;
    std::map<std::string, Subscription> all_;
    sbi_core::BoundedWorker worker_{10000}; // last: ends before what it uses
};

} // namespace ucmf
