#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace sealdd {

// Carries the data of the connections between the phones (SEALDD-UU) and the application servers
// (SEALDD-S), TS 23.433 9.2.2.2. Each connection has a port of its own here, so that what comes to
// it belongs to one flow of one phone, and a socket of its own to the application server.
class Relay {
public:
    struct Settings {
        std::string address; // where the phones reach it: an IP address
        std::uint16_t first_port = 0, last_port = 0;
        std::size_t threads = 2;
        std::size_t most_tcp = 8; // TCP connections of one flow
    };
    struct Ends {
        bool tcp = false;
        std::string phone;  // its IP address; nobody else gets in
        std::string server; // an IP address or a name
        std::uint16_t port = 0;
        std::uint16_t phone_port = 0; // the port here, if it is free; 0: any
    };
    struct Limits { // bit/s; 0: none
        std::uint64_t up = 0, down = 0;
        bool operator==(const Limits&) const = default;
    };
    struct Opened {
        std::uint16_t phone_port = 0;  // where the phone sends to
        std::string server_address;    // where the application server sees it come from
        std::uint16_t server_port = 0; // 0: each TCP connection has another
    };
    struct Count {
        std::uint64_t up = 0, down = 0; // octets that went through
        std::uint64_t dropped = 0;      // datagrams over the limit
    };

    explicit Relay(const Settings& settings); // throws std::runtime_error
    ~Relay();
    Relay(const Relay&) = delete;
    Relay& operator=(const Relay&) = delete;

    tl::expected<Opened, std::string>
    open(const std::string& id, const Ends& ends, const Limits& limits);
    void limit(const std::string& id, const Limits& limits);
    void close(const std::string& id);
    std::optional<Count> count(const std::string& id) const;

private:
    struct Shared;
    std::unique_ptr<Shared> shared_;
};

} // namespace sealdd
