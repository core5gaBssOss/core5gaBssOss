#pragma once

// The HTTP side of a data channel (ADR-1104): TS 23.228 V19.8.0 AC.6, "HTTP Proxy". HTTP runs in
// the channel itself, without TCP (TS 26.114 6.2.10.1). This end gives it to a server over TCP or
// TLS: the DCSF over MDC1, or an application over MDC2.

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl/context.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "data_channel/engine.hpp"

namespace mf {

// The requests of a phone on the way to the server. With a root, "/" of the phone is that address:
// the MF puts it in front of each path, and names its host (TS 29.176 table 6.1.6.2.5-1,
// replaceHttpUrl).
class RequestRewriter {
public:
    // `root`: an http or https URI; empty: nothing is changed. Throws std::invalid_argument.
    explicit RequestRewriter(const std::string& root);
    // What goes to the server now. The error: this is not an HTTP request that it can pass on.
    tl::expected<std::string, std::string> feed(const std::string& data);

private:
    tl::expected<std::string, std::string> rewrite(const std::string& head);
    std::string path_, host_; // of the root
    std::string head_;        // not complete yet
    std::uint64_t body_ = 0;  // octets that still belong to the request before
};

class HttpLines {
public:
    using Id = std::uint64_t;
    struct Target {
        data_channel::Address at;
        std::vector<std::string> fingerprints; // for TLS; empty: TCP
        std::string root;
    };
    struct Callbacks {
        std::function<void(std::string)> answer; // what the server says, in order
        std::function<bool()> has_room;          // false: wait with more
    };

    explicit HttpLines(const data_channel::Certificate& certificate);
    ~HttpLines();
    HttpLines(const HttpLines&) = delete;
    HttpLines& operator=(const HttpLines&) = delete;

    Id open(Target target, Callbacks callbacks);
    void change(Id id, Target target); // from the next connection on
    void send(Id id, std::string data);
    void close(Id id);

private:
    struct Line;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_;
    boost::asio::ssl::context tls_;
    std::map<Id, std::shared_ptr<Line>> lines_; // of the thread alone
    std::atomic<Id> next_{1};
    std::thread thread_;
};

} // namespace mf
