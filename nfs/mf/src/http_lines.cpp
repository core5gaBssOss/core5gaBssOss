#include "http_lines.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/write.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <deque>
#include <stdexcept>
#include <string_view>

namespace mf {
namespace {

using boost::asio::ip::tcp;
using namespace std::chrono_literals;
using Error = boost::system::error_code;

constexpr std::size_t kLongestHead = 16384;
constexpr std::size_t kMostWaiting = 1048576;
constexpr auto kLongestConnect = 5s;

bool same(std::string_view a, std::string_view b) { // a header name
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}
std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

RequestRewriter::RequestRewriter(const std::string& root) {
    if (root.empty()) {
        return;
    }
    const auto scheme = root.find("://");
    const auto bad = std::ranges::any_of(
        root, [](unsigned char c) { return c <= ' ' || c >= 0x7f || c == '?' || c == '#'; });
    if (bad || (root.substr(0, scheme) != "https" && root.substr(0, scheme) != "http")) {
        throw std::invalid_argument("it is not an http or https address");
    }
    const auto rest = root.substr(scheme + 3);
    const auto slash = rest.find('/');
    host_ = rest.substr(0, slash);
    path_ = slash == std::string::npos ? "" : rest.substr(slash);
    while (path_.ends_with('/')) {
        path_.pop_back();
    }
    if (host_.empty()) {
        throw std::invalid_argument("it has no host");
    }
}

tl::expected<std::string, std::string> RequestRewriter::feed(const std::string& data) {
    std::string out;
    std::string_view rest = data;
    while (!rest.empty()) {
        if (body_ > 0) {
            const auto some = std::min<std::uint64_t>(body_, rest.size());
            out += rest.substr(0, some);
            rest.remove_prefix(some);
            body_ -= some;
            continue;
        }
        const auto before = head_.size();
        head_ += rest.substr(0, kLongestHead + 4 - std::min(before, kLongestHead));
        const auto end = head_.find("\r\n\r\n", before < 3 ? 0 : before - 3);
        if (end == std::string::npos) {
            if (head_.size() >= kLongestHead) {
                return tl::unexpected("the head of a request is too long");
            }
            break; // the rest comes with the next message
        }
        rest.remove_prefix(end + 4 - before);
        auto head = rewrite(head_.substr(0, end));
        if (!head.has_value()) {
            return head;
        }
        out += *head;
        head_.clear();
    }
    return out;
}

tl::expected<std::string, std::string> RequestRewriter::rewrite(const std::string& head) {
    const auto wrong = [](const char* why) { return tl::unexpected(std::string(why)); };
    const auto line_end = head.find("\r\n");
    const std::string line = head.substr(0, line_end);
    const auto first = line.find(' ');
    const auto second = line.find(' ', first == std::string::npos ? first : first + 1);
    if (second == std::string::npos || line.find(' ', second + 1) != std::string::npos ||
        !line.substr(second + 1).starts_with("HTTP/1.")) {
        return wrong("it is not an HTTP/1 request");
    }
    auto target = line.substr(first + 1, second - first - 1);
    if (const auto scheme = target.find("://");
        scheme != std::string::npos && scheme < target.find('/')) { // absolute form
        const auto slash = target.find('/', scheme + 3);
        target = slash == std::string::npos ? "/" : target.substr(slash);
    }
    if (!target.starts_with('/')) {
        return wrong("its address is not a path");
    }
    // A phone must not get out of its root.
    const auto path = target.substr(0, target.find('?'));
    if (!host_.empty() && (path.contains("/../") || path.ends_with("/..") || path.contains('\\') ||
                           path.contains("%2e") || path.contains("%2E") || path.contains("%2f") ||
                           path.contains("%2F") || path.contains("%5c") || path.contains("%5C"))) {
        return wrong("its address leaves the root");
    }
    std::string out = line.substr(0, first + 1) + path_ + target + line.substr(second) + "\r\n";
    bool has_length = false;
    body_ = 0;
    for (auto at = line_end; at != std::string::npos;) {
        const auto from = at + 2;
        at = head.find("\r\n", from);
        const auto one = head.substr(from, at == std::string::npos ? at : at - from);
        const auto colon = one.find(':');
        if (colon == std::string::npos || colon == 0 || one.find_first_of(" \t") < colon ||
            one.find_first_of("\r\n") != std::string::npos) {
            return wrong("a header is broken");
        }
        const auto name = std::string_view(one).substr(0, colon);
        const auto value = trimmed(std::string_view(one).substr(colon + 1));
        if (same(name, "transfer-encoding") || same(name, "upgrade")) {
            return wrong("only requests with a known length are passed on");
        }
        if (same(name, "content-length")) {
            const auto [last, error] =
                std::from_chars(value.data(), value.data() + value.size(), body_);
            if (has_length || error != std::errc() || last != value.data() + value.size()) {
                return wrong("its length is broken");
            }
            has_length = true;
        }
        if (same(name, "host") && !host_.empty()) {
            continue;
        }
        out += one + "\r\n";
    }
    if (!host_.empty()) {
        out += "Host: " + host_ + "\r\n";
    }
    return out + "\r\n";
}

// One TCP or TLS connection, made with the first request and again after its end.
struct HttpLines::Line : std::enable_shared_from_this<HttpLines::Line> {
    using Tls = boost::asio::ssl::stream<tcp::socket>;
    Line(boost::asio::io_context& ioc, boost::asio::ssl::context& tls, Target t, Callbacks c)
        : ioc_(ioc), tls_(tls), target(std::move(t)), callbacks(std::move(c)),
          rewriter(target.root), timer(ioc) {}

    bool secure() const { return !target.fingerprints.empty(); }

    void send(std::string data) {
        if (closed) {
            return;
        }
        auto ready = rewriter.feed(data);
        if (!ready.has_value()) {
            refuse(ready.error());
            return;
        }
        if (ready->empty()) {
            return;
        }
        waiting_octets += ready->size();
        if (waiting_octets > kMostWaiting) {
            refuse("the server is too slow");
            return;
        }
        waiting.push_back(std::move(*ready));
        if (stream == nullptr) {
            connect();
        } else if (up && waiting.size() == 1) {
            write();
        }
    }

    void refuse(const std::string& why) {
        spdlog::info("mf: a request on a data channel is refused: {}", why);
        drop();
        callbacks.answer("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
    }
    void drop() {
        ++run;
        stream.reset();
        up = false;
        waiting.clear();
        waiting_octets = 0;
        rewriter = RequestRewriter(target.root);
        timer.cancel();
    }
    void fail(std::uint64_t of, const std::string& why) {
        if (of != run) {
            return; // of an older connection
        }
        const bool open = !waiting.empty() || !up;
        drop();
        if (open && !closed) {
            spdlog::warn("mf: {}:{}: {}", target.at.ip, target.at.port, why);
            callbacks.answer("HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n");
        }
    }

    void connect() {
        stream = std::make_shared<Tls>(ioc_, tls_);
        Error error;
        const auto ip = boost::asio::ip::make_address_v4(target.at.ip, error);
        timer.expires_after(kLongestConnect);
        timer.async_wait([self = shared_from_this(), of = run](const Error& stopped) {
            if (!stopped && !self->up) {
                self->fail(of, "it does not answer");
            }
        });
        stream->next_layer().async_connect(
            {ip, target.at.port},
            [self = shared_from_this(), s = stream, of = run](const Error& no) {
                if (of != self->run) {
                    return;
                }
                if (no) {
                    self->fail(of, no.message());
                } else if (!self->secure()) {
                    self->begin();
                } else {
                    s->async_handshake(Tls::client, [self, s, of](const Error& bad) {
                        if (of != self->run) {
                            return;
                        }
                        if (bad || !data_channel::is_known(s->native_handle(),
                                                           self->target.fingerprints)) {
                            self->fail(of, bad ? bad.message() : "it has another certificate");
                        } else {
                            self->begin();
                        }
                    });
                }
            });
    }
    void begin() {
        up = true;
        timer.cancel();
        write();
        read();
    }
    void write() {
        if (waiting.empty()) {
            return;
        }
        const auto done = [self = shared_from_this(), s = stream, of = run](const Error& no,
                                                                            std::size_t) {
            if (of != self->run) {
                return;
            }
            if (no) {
                self->fail(of, no.message());
                return;
            }
            self->waiting_octets -= self->waiting.front().size();
            self->waiting.pop_front();
            self->write();
        };
        // Of the line, and kept until it is written.
        auto text = std::make_shared<std::string>(waiting.front());
        const auto hold = [done, text](const Error& no, std::size_t n) { done(no, n); };
        if (secure()) {
            boost::asio::async_write(*stream, boost::asio::buffer(*text), hold);
        } else {
            boost::asio::async_write(stream->next_layer(), boost::asio::buffer(*text), hold);
        }
    }
    void read() {
        if (!callbacks.has_room()) {
            timer.expires_after(10ms);
            timer.async_wait([self = shared_from_this(), of = run](const Error& stopped) {
                if (!stopped && of == self->run) {
                    self->read();
                }
            });
            return;
        }
        const auto got = [self = shared_from_this(), s = stream, of = run](const Error& no,
                                                                           std::size_t length) {
            if (of != self->run) {
                return;
            }
            if (length > 0) {
                self->callbacks.answer(std::string(self->buffer.data(), length));
            }
            if (no) {
                self->fail(of, no.message());
            } else {
                self->read();
            }
        };
        if (secure()) {
            stream->async_read_some(boost::asio::buffer(buffer), got);
        } else {
            stream->next_layer().async_read_some(boost::asio::buffer(buffer), got);
        }
    }

    boost::asio::io_context& ioc_;
    boost::asio::ssl::context& tls_;
    Target target;
    Callbacks callbacks;
    RequestRewriter rewriter;
    boost::asio::steady_timer timer;
    std::shared_ptr<Tls> stream;
    std::uint64_t run = 0; // which connection
    bool up = false;
    bool closed = false;
    std::deque<std::string> waiting;
    std::size_t waiting_octets = 0;
    std::array<char, 16384> buffer{};
};

HttpLines::HttpLines(const data_channel::Certificate& certificate)
    : guard_(boost::asio::make_work_guard(ioc_)), tls_(boost::asio::ssl::context::tls_client) {
    SSL_CTX_set_min_proto_version(tls_.native_handle(), TLS1_2_VERSION);
    certificate.use_in(tls_.native_handle());
    // Who the server is, its fingerprint says: see connect().
    tls_.set_verify_mode(boost::asio::ssl::verify_none);
    thread_ = std::thread([this] { ioc_.run(); });
}

HttpLines::~HttpLines() {
    ioc_.stop();
    thread_.join();
}

HttpLines::Id HttpLines::open(Target target, Callbacks callbacks) {
    const auto id = next_++;
    auto line = std::make_shared<Line>(ioc_, tls_, std::move(target), std::move(callbacks));
    boost::asio::post(ioc_, [this, id, line] { lines_.emplace(id, line); });
    return id;
}

void HttpLines::change(Id id, Target target) {
    const RequestRewriter good(target.root); // throws here, not in the thread
    boost::asio::post(ioc_, [this, id, target = std::move(target)]() mutable {
        if (const auto it = lines_.find(id); it != lines_.end()) {
            it->second->target = std::move(target);
            it->second->drop();
        }
    });
}

void HttpLines::send(Id id, std::string data) {
    boost::asio::post(ioc_, [this, id, data = std::move(data)]() mutable {
        if (const auto it = lines_.find(id); it != lines_.end()) {
            it->second->send(std::move(data));
        }
    });
}

void HttpLines::close(Id id) {
    boost::asio::post(ioc_, [this, id] {
        if (const auto it = lines_.find(id); it != lines_.end()) {
            it->second->closed = true;
            it->second->drop();
            lines_.erase(it);
        }
    });
}

} // namespace mf
