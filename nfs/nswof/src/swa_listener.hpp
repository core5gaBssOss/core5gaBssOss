#pragma once

// ADR-0912: the Diameter server for WLAN access networks and AAA proxies (SWa'). RFC 6733 over TCP,
// with TLS from the first octet (13.1) unless switched off. Only configured peers get past the
// CAPABILITIES-EXCHANGE.

#include <boost/asio/ssl/context.hpp>
#include <boost/asio/thread_pool.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "swa.hpp"

namespace nswof {

struct TlsFiles {
    std::string cert;
    std::string key;
    std::string ca;
};

class SwaListener {
public:
    struct Config {
        std::string address;
        unsigned short port = 0;
        Identity self;
        std::vector<std::string> peers; // Origin-Host; with TLS also a name in its certificate
        std::optional<TlsFiles> tls;
        std::chrono::milliseconds watchdog{30'000}; // Tw of RFC 3539 3.4.1
        std::size_t threads = 16;                   // each waits for the AUSF during a request
        std::size_t most_connections = 200;
        std::size_t most_requests = 64; // of one connection at the same time
    };
    using Handler = std::function<EapAnswer(const std::string& peer, const EapRequest&)>;

    // Listens from here on; throws boost::system::system_error when it cannot.
    SwaListener(Config config, Handler handler);
    ~SwaListener();
    SwaListener(const SwaListener&) = delete;
    SwaListener& operator=(const SwaListener&) = delete;

    // Who may connect from now on. A connection that is open stays.
    void allow(std::vector<std::string> peers);

    [[nodiscard]] unsigned short port() const { return port_; }
    [[nodiscard]] std::size_t connections() const;

    struct Shared;

private:
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
    unsigned short port_ = 0;
};

} // namespace nswof
