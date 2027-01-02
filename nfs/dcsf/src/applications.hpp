#pragma once

// ADR-1105: MDC1, where the bootstrap data channel of a phone ends (TS 23.228 V19.8.0 AC.2.2.1 and
// AC.7.1): a phone asks for "/" and gets the applications that its user may have, then it asks for
// one of them. HTTP/1.1 in TLS; the MF knows this server by its fingerprint, and the server knows
// the phone by the path, which has 122 random bits and is made for one session. MDC1 is not
// specified further (NOTE 3 of AC.2.1).
//
// The applications are in a repository of the operator (DCAR), by their ID below one address. Its
// interface, DC4, is not specified by 3GPP either: here it is a GET over HTTPS.

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/thread_pool.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "data_channel/certificate.hpp"
#include "rights.hpp"

namespace dcsf {

class Applications {
public:
    struct Page {
        int status = 200;
        std::string type = "text/html; charset=utf-8";
        std::string body;
    };
    struct Needs {
        std::function<std::optional<Rights>(const std::string& user)> rights; // may block
        std::function<Page(const std::string& application)> fetch;            // may block
    };
    struct Config {
        std::string address;
        std::uint16_t port = 0; // 0: a free one
        std::size_t most_sessions = 0;
        std::chrono::seconds longest{0}; // a path ends after it, whatever happens
    };

    // Listens from here on; throws std::exception when it cannot.
    Applications(Config config, Needs needs);
    ~Applications();
    Applications(const Applications&) = delete;
    Applications& operator=(const Applications&) = delete;

    std::uint16_t port() const { return port_; }
    const std::string& fingerprint() const { return certificate_.fingerprint(); }
    // The path of this user in this session: the root of the phone's channel.
    std::string open(const std::string& session, const std::string& user);
    void close(const std::string& session);

    Page answer(const std::string& method, const std::string& target); // one request

private:
    struct Shared;
    struct Visitor {
        std::string session;
        std::string user;
        std::chrono::steady_clock::time_point until;
    };
    Config config_;
    Needs needs_;
    data_channel::Certificate certificate_;
    std::mutex mutex_;
    std::map<std::string, Visitor> visitors_; // by the first part of the path
    std::uint16_t port_ = 0;
    boost::asio::ssl::context tls_;
    std::shared_ptr<Shared> shared_;
    boost::asio::thread_pool pool_;
};

} // namespace dcsf
