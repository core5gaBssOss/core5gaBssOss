#pragma once

#include <boost/asio/thread_pool.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "slice_logins.hpp"

namespace nssaaf {

// RFC 5176 3.5.
enum ErrorCause : std::uint32_t {
    kMissingAttribute = 402,
    kAdministrativelyProhibited = 501,
    kResourcesUnavailable = 506
};

// An AAA server takes an authorization back: Disconnect-Request, TS 29.561 16.2.2.
class Withdrawals {
public:
    // Returns the error for the AAA server, nothing when it has worked.
    using Withdraw = std::function<std::optional<std::uint32_t>(const std::string& gpsi,
                                                                const radius::SliceId& slice)>;

    // Listens from here on; throws when the port cannot be used.
    Withdrawals(const std::string& bind_address,
                std::uint16_t port,
                std::vector<SliceAaa> slices,
                Withdraw withdraw);
    ~Withdrawals();
    Withdrawals(const Withdrawals&) = delete;
    Withdrawals& operator=(const Withdrawals&) = delete;

private:
    struct Seen {
        std::chrono::steady_clock::time_point at;
        radius::Bytes answer; // empty while it is worked on
    };
    struct Known {
        radius::DisconnectRequest request;
        radius::Bytes secret;
        std::vector<radius::SliceId> slices; // of the server that sent it
    };

    void listen(const std::stop_token& stop);
    std::optional<Known> known(const std::string& sender, radius::View datagram) const;
    std::optional<std::uint32_t> answer(const Known& known) const;

    const std::vector<SliceAaa> slices_;
    const Withdraw withdraw_;
    int fd_ = -1;
    std::mutex mutex_;
    std::map<std::string, Seen> seen_; // by sender and authenticator
    boost::asio::thread_pool workers_{4};
    std::jthread listener_;
};

} // namespace nssaaf
