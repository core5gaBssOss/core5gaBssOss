#pragma once

// ADR-0841: the IMS-GWF's Diameter connection to the CHF over TCP (RFC 6733): capabilities
// exchange, device watchdog, and Credit-Control requests answered in any order by hop-by-hop id.
//
// DISCLOSED, not built: one peer (no Diameter routing, no DRA, no failover peer); no TLS/DTLS or
// SCTP; an Abort-Session-Request or Re-Auth-Request from the CHF is answered 3001
// COMMAND_UNSUPPORTED instead of acted on.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "ro.hpp"

namespace imsgwf {

// What asks the CHF for a call's units and waits for the answer: Diameter Ro below, Nchf
// (nchf_client.hpp), or a test.
class Ro {
public:
    virtual ~Ro() = default;
    // nullopt: no answer in time, or no connection.
    virtual std::optional<ChargingAnswer> charge(const ChargingRequest& request) = 0;
};

class RoClient : public Ro {
public:
    struct Config {
        std::string host;
        std::uint16_t port = 3868;
        Peer self;
        std::chrono::milliseconds answer_within{2000}; // RFC 4006 Tx
        std::chrono::seconds watchdog{30};             // RFC 3539 Tw
    };
    explicit RoClient(Config config);
    ~RoClient() override;
    RoClient(const RoClient&) = delete;
    RoClient& operator=(const RoClient&) = delete;

    std::optional<ChargingAnswer> charge(const ChargingRequest& request) override;
    bool connected() const;

private:
    void run(const std::stop_token& stop);
    bool write(const Message& message);
    int open_socket() const;

    Config config_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    int fd_ = -1; // under mutex_
    bool up_ = false;
    std::uint32_t next_id_;
    std::map<std::uint32_t, std::optional<Message>> waiting_; // by hop-by-hop id
    std::mutex write_mutex_;
    std::jthread thread_;
};

} // namespace imsgwf
