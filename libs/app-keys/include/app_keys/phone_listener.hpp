#pragma once

// An application of the operator for phones: HTTP/1.1 POST in TLS 1.3 with a key from the SIM on
// both sides, from AKMA (TS 33.535 B.1.3.2.2) or GBA (TS 33.222 5.4.0.2). There is no certificate:
// without a key there is no connection. It was the 5G DDNMF's (PC3a, ADR-0928); the UAE server has
// it too (U1-AE, ADR-0973).

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/thread_pool.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "app_keys/key_source.hpp"

namespace app_keys {

class PhoneListener {
public:
    // The key of one PSK identity: "<name space>;<A-KID or B-TID>" (TS 24.109 5.3). Blocks.
    using Keys = std::function<std::optional<PhoneContext>(const std::string& name_space,
                                                           const std::string& id)>;
    struct Reply {
        int status = 200;
        std::string body; // of the media type below, if any
    };
    // The answer to a document of the phone that TLS has shown. Blocks; several at a time.
    using Handler = std::function<Reply(const PhoneContext& phone, const std::string& document)>;
    struct Config {
        std::string name;       // in the log
        std::string media_type; // of requests and answers
        std::string address;
        unsigned short port = 0;
        std::size_t threads = 8; // each may wait for other NFs during a request
        std::size_t most_connections = 1000;
        std::size_t largest_body = std::size_t{64} * 1024;
        std::chrono::seconds idle{15};
        bool put = false; // takes PUT too
    };

    // Listens from here on; throws boost::system::system_error when it cannot.
    PhoneListener(Config config, Keys keys, Handler handler);
    ~PhoneListener();
    PhoneListener(const PhoneListener&) = delete;
    PhoneListener& operator=(const PhoneListener&) = delete;

    [[nodiscard]] unsigned short port() const { return port_; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
    unsigned short port_ = 0;
};

} // namespace app_keys
