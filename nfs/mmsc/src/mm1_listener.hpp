#pragma once

// MM1 for phones over HTTP/1.1 (OMA-TS-MMS_CTR-V1_3-20110913-A 8.2): a PDU in a POST, answered by a
// PDU in the response, and a GET of a message's location. Without TLS, as phones have it
// configured: "http://...". Who a phone is follows from its address on this connection.

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/thread_pool.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "service.hpp"

namespace mmsc {

class Mm1Listener {
public:
    struct Config {
        std::string address;
        unsigned short port = 0;
        std::size_t threads = 8; // each waits for the BSF, the UDM and the CHF during a request
        std::size_t most_connections = 1000;
        std::size_t largest_body = 0;
        std::chrono::seconds idle{15};
    };

    // Listens from here on; throws boost::system::system_error when it cannot.
    Mm1Listener(Config config, Service& service);
    ~Mm1Listener();
    Mm1Listener(const Mm1Listener&) = delete;
    Mm1Listener& operator=(const Mm1Listener&) = delete;

    [[nodiscard]] unsigned short port() const { return port_; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
    unsigned short port_ = 0;
};

} // namespace mmsc
