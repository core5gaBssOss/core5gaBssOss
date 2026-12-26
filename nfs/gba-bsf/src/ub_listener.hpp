#pragma once

// ADR-0911: the listener for UEs on Ub. It is HTTP/1.1 without TLS, as TS 24.109 4.1 and annex A
// have it (port 80): the challenge proves the network, the answer the UE, and no key is sent.

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/thread_pool.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "bootstrapping.hpp"

namespace gba_bsf {

class UbListener {
public:
    struct Config {
        std::string address;
        unsigned short port = 0;
        std::size_t threads = 8; // each waits for the HSS or the UDM during a request
        std::size_t most_connections = 1000;
        std::chrono::seconds idle{15};
    };
    using Handler = std::function<UbResponse(const UbRequest&)>;

    // Listens from here on; throws boost::system::system_error when it cannot.
    UbListener(Config config, Handler handler);
    ~UbListener();
    UbListener(const UbListener&) = delete;
    UbListener& operator=(const UbListener&) = delete;

    [[nodiscard]] unsigned short port() const { return port_; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
    unsigned short port_ = 0;
};

} // namespace gba_bsf
