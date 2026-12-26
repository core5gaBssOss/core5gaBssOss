#pragma once

// ADR-0913: the sockets of the EASDF: phones ask over UDP and TCP (RFC 1035 4.2, RFC 7766), and it
// asks DNS servers.

#include <boost/asio/io_context.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dns.hpp"

namespace easdf {

struct DnsServerAddress {
    Bytes address;
    unsigned short port = 53;
};

class DnsServer {
public:
    struct Config {
        std::vector<std::string> listen; // addresses for the phones
        unsigned short port = 53;
        std::vector<DnsServerAddress> servers;   // when a rule names none
        unsigned short server_port = 53;         // of those that a rule names
        std::chrono::milliseconds timeout{1500}; // of one server
        std::size_t most_questions = 20'000;     // at the same time
        std::size_t most_connections = 1'000;
        std::chrono::seconds idle{10}; // of a TCP connection
    };
    using Reply = std::function<void(const Bytes&)>;
    using Query = std::function<void(const Bytes& from, const Bytes& packet, Reply)>;
    using Answered = std::function<void(const std::optional<Bytes>&, const Bytes& server)>;

    // Listens from here on; throws boost::system::system_error when it cannot.
    DnsServer(boost::asio::io_context& ioc, Config config, Query query);
    ~DnsServer();
    DnsServer(const DnsServer&) = delete;
    DnsServer& operator=(const DnsServer&) = delete;

    [[nodiscard]] unsigned short port() const;

    // Asks one server after the other until one answers. An empty list: those of the settings.
    void ask(const std::vector<Bytes>& servers, const Bytes& query, Answered answered);

    struct Shared;

private:
    std::shared_ptr<Shared> shared_;
};

} // namespace easdf
