#pragma once

// The other way round from PhoneListener: an application of the operator sends a document to a
// device that has registered with it (ADR-0996). The device listens for HTTP/1.1 in TLS 1.3; the
// key of its SIM, which both sides have from that registration, proves each to the other.

#include <chrono>
#include <cstddef>
#include <string>
#include <tl/expected.hpp>

#include "app_keys/key_source.hpp"

namespace app_keys {

class PhoneCaller {
public:
    struct Config {
        std::string name_space; // of the PSK identity, as in PhoneListener::Keys
        std::string media_type;
        unsigned short port = 0;           // at the device
        std::chrono::milliseconds timeout; // of the whole exchange
        std::size_t largest_body = std::size_t{64} * 1024;
    };
    explicit PhoneCaller(Config config);

    enum class Method { Post, Put };
    // To `phone.address`; the document of its 200, empty when that has none. Blocks; several at a
    // time.
    [[nodiscard]] tl::expected<std::string, std::string> post(const PhoneContext& phone,
                                                              const std::string& document,
                                                              Method method = Method::Post) const;

private:
    const Config config_;
};

} // namespace app_keys
