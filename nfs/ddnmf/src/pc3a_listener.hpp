#pragma once

// PC3a for phones: HTTP/1.1 in TLS 1.3 with a key from the SIM on both sides (TS 24.554 6.1.1,
// TS 33.503 5.2.3.4 and 5.2.3.5). The key comes from AKMA (TS 33.535 B.1.3.2.2) or GBA (TS 33.222
// 5.4.0.2). There is no certificate: without a key there is no connection.

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/thread_pool.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "service.hpp"

namespace ddnmf {

struct PhoneKey {
    std::array<std::uint8_t, 32> key{}; // the KAF, or the Ks_NAF
    std::string supi;
    std::chrono::system_clock::time_point until;
};

class Pc3aListener {
public:
    // The key of one PSK identity: "<name space>;<A-KID or B-TID>" (TS 24.109 5.3). Blocks.
    using Keys = std::function<std::optional<PhoneKey>(const std::string& name_space,
                                                       const std::string& id)>;
    struct Config {
        std::string address;
        unsigned short port = 0;
        std::size_t threads = 8; // each waits for the AAnF, the UDM and the CHF during a request
        std::size_t most_connections = 1000;
        std::size_t largest_body = std::size_t{64} * 1024;
        std::chrono::seconds idle{15};
    };

    // Listens from here on; throws boost::system::system_error when it cannot.
    Pc3aListener(Config config, Keys keys, Service& service);
    ~Pc3aListener();
    Pc3aListener(const Pc3aListener&) = delete;
    Pc3aListener& operator=(const Pc3aListener&) = delete;

    [[nodiscard]] unsigned short port() const { return port_; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
    unsigned short port_ = 0;
};

} // namespace ddnmf
