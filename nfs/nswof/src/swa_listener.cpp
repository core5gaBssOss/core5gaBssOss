#include "swa_listener.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <openssl/x509v3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <deque>
#include <random>
#include <utility>

#include "diameter_core/dictionary.hpp"
#include "mns_core/live.hpp"

namespace nswof {
namespace {

namespace asio = boost::asio;
namespace dict = diameter_core::dictionary;
using asio::ip::tcp;
using TlsStream = asio::ssl::stream<tcp::socket>;

constexpr std::size_t kHeaderSize = 20;
constexpr std::size_t kLargestMessage = 64 * 1024;

std::shared_ptr<asio::ssl::context> context_of(const TlsFiles& files) {
    // TS 33.210 6.2: TLS 1.2 with forward secrecy and AEAD, or TLS 1.3; both sides show who they
    // are.
    auto out = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_server);
    out->use_certificate_chain_file(files.cert);
    out->use_private_key_file(files.key, asio::ssl::context::pem);
    out->load_verify_file(files.ca);
    out->set_verify_mode(asio::ssl::verify_peer | asio::ssl::verify_fail_if_no_peer_cert);
    if (SSL_CTX_set_min_proto_version(out->native_handle(), TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_cipher_list(out->native_handle(), "ECDHE+AESGCM") != 1) {
        throw std::runtime_error("no TLS 1.2");
    }
    SSL_CTX_set_options(out->native_handle(), SSL_OP_NO_RENEGOTIATION);
    return out;
}

} // namespace

struct SwaListener::Shared {
    Config config;
    mns::Live<std::vector<std::string>> peers{{}}; // those of the configuration, or newer
    Handler handler;
    std::shared_ptr<asio::ssl::context> tls;
    std::atomic<std::size_t> connections{0};
    std::atomic<std::uint32_t> next_id{std::random_device{}()};
};

namespace {

using SharedPtr = std::shared_ptr<SwaListener::Shared>;

// Everything here runs on the strand of the connection, apart from the handler.
template <typename Stream>
class Connection : public std::enable_shared_from_this<Connection<Stream>> {
public:
    Connection(SharedPtr shared, asio::any_io_executor pool, Stream stream)
        : shared_(std::move(shared)), pool_(std::move(pool)), stream_(std::move(stream)),
          timer_(stream_.get_executor()) {}
    ~Connection() { --shared_->connections; }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    asio::awaitable<void> run() {
        const auto self = this->shared_from_this();
        // A peer that does not get through the opening in time goes, too.
        asio::co_spawn(stream_.get_executor(), watch(self), asio::detached);
        try {
            if constexpr (std::is_same_v<Stream, TlsStream>) {
                co_await stream_.async_handshake(asio::ssl::stream_base::server,
                                                 asio::use_awaitable);
            }
            while (open_) {
                const auto message = co_await read();
                if (!message.has_value()) {
                    spdlog::warn("nswof: {} sent something that is not Diameter", name());
                    break;
                }
                heard_ = true;
                if (!take(*message)) {
                    break;
                }
            }
        } catch (const boost::system::system_error& e) {
            if (e.code() != asio::error::eof && e.code() != asio::error::operation_aborted) {
                spdlog::warn("nswof: the connection of {} ended: {}", name(), e.what());
            }
        }
        // What was answered last still goes out; watch() ends a peer that does not take it.
        if (outgoing_.empty()) {
            close();
        } else {
            closing_ = true;
        }
    }

private:
    std::string name() const { return peer_.empty() ? "a new peer" : peer_; }

    asio::awaitable<std::optional<Message>> read() {
        Bytes bytes(kHeaderSize);
        co_await asio::async_read(stream_, asio::buffer(bytes), asio::use_awaitable);
        const std::size_t length = static_cast<std::size_t>(bytes[1]) << 16 |
                                   static_cast<std::size_t>(bytes[2]) << 8 | bytes[3];
        if (bytes[0] != diameter_core::kDiameterVersion || length < kHeaderSize ||
            length > kLargestMessage || length % 4 != 0) {
            co_return std::nullopt;
        }
        bytes.resize(length);
        co_await asio::async_read(stream_,
                                  asio::buffer(&bytes[0] + kHeaderSize, length - kHeaderSize),
                                  asio::use_awaitable);
        co_return decode(bytes);
    }

    // RFC 3539 3.4.1: silence gets a DEVICE-WATCHDOG-REQUEST, silence after it the end.
    static asio::awaitable<void> watch(std::shared_ptr<Connection> self) {
        while (self->open_) {
            boost::system::error_code stopped;
            self->timer_.expires_after(self->shared_->config.watchdog);
            co_await self->timer_.async_wait(asio::redirect_error(asio::use_awaitable, stopped));
            if (!self->open_) {
                break;
            }
            if (self->heard_) {
                self->heard_ = false;
                self->asked_ = false;
            } else if (self->peer_.empty() || self->asked_ || self->closing_) {
                spdlog::warn("nswof: {} is silent, its connection is closed", self->name());
                self->close();
            } else {
                self->asked_ = true;
                const auto id = self->shared_->next_id++;
                self->send(watchdog_request(self->shared_->config.self, id, id));
            }
        }
    }

    bool certificate_has(const std::string& host) {
        if constexpr (std::is_same_v<Stream, TlsStream>) {
            const std::unique_ptr<X509, decltype(&X509_free)> cert(
                SSL_get1_peer_certificate(stream_.native_handle()), X509_free);
            return cert != nullptr &&
                   X509_check_host(cert.get(), host.data(), host.size(), 0, nullptr) == 1;
        } else {
            return !host.empty(); // no TLS: the network between has to be safe
        }
    }

    // False: the connection ends.
    bool take(const Message& message) {
        const auto& self = shared_->config.self;
        const auto command = message.header.command_code;
        if (peer_.empty()) {
            if (!message.is_request() || command != dict::Command::kCapabilitiesExchange) {
                spdlog::warn("nswof: a peer did not begin with a CAPABILITIES-EXCHANGE");
                return false;
            }
            const auto host = message.text(dict::Avp::kOriginHost);
            const auto peers = shared_->peers.now();
            if (std::ranges::find(*peers, host) == peers->end() || !certificate_has(host)) {
                spdlog::warn("nswof: '{}' is not a known peer, or its certificate is not its own",
                             host.substr(0, 255));
                send(capabilities_answer(message, self, result::kUnknownPeer));
                return false;
            }
            if (!has_our_application(message)) {
                send(capabilities_answer(message, self, result::kNoCommonApplication));
                return false;
            }
            peer_ = host;
            spdlog::info("nswof: {} is connected", peer_);
            send(capabilities_answer(message, self, result::kSuccess));
            return true;
        }
        if (!message.is_request()) {
            return true; // to our watchdog
        }
        switch (command) {
            case dict::Command::kDeviceWatchdog:
                send(answer_to(message, self, result::kSuccess));
                return true;
            case dict::Command::kDisconnectPeer:
                send(answer_to(message, self, result::kSuccess));
                return false;
            case kEapCommand:
                if (message.header.application_id != kSwaApplication) {
                    send(answer_to(message, self, result::kApplicationUnsupported));
                } else {
                    login(message);
                }
                return true;
            default:
                send(answer_to(message, self, result::kCommandUnsupported));
                return true;
        }
    }

    void login(const Message& message) {
        const auto& self = shared_->config.self;
        Unusable why;
        auto request = eap_request_of(message, why);
        if (!request.has_value()) {
            send(why.missing_avp != 0 ? missing_avp(message, self, why.missing_avp)
                                      : answer_to(message, self, why.result));
            return;
        }
        if (requests_ >= shared_->config.most_requests) {
            send(answer_to(message, self, result::kTooBusy));
            return;
        }
        ++requests_;
        asio::post(pool_, [me = this->shared_from_this(), message, request = std::move(*request)] {
            EapAnswer answer;
            try {
                answer = me->shared_->handler(me->peer_, request);
            } catch (const std::exception& e) {
                spdlog::error("nswof: a login failed: {}", e.what());
            }
            auto out = eap_answer(message, me->shared_->config.self, answer);
            asio::post(me->stream_.get_executor(), [me, out = std::move(out)] {
                --me->requests_;
                me->send(out);
            });
        });
    }

    void send(const Message& message) {
        if (!open_ || closing_) {
            return;
        }
        outgoing_.push_back(encode(message));
        if (outgoing_.size() == 1) {
            asio::co_spawn(stream_.get_executor(), write(this->shared_from_this()), asio::detached);
        }
    }

    static asio::awaitable<void> write(std::shared_ptr<Connection> self) {
        while (self->open_ && !self->outgoing_.empty()) {
            boost::system::error_code failed;
            co_await asio::async_write(self->stream_,
                                       asio::buffer(self->outgoing_.front()),
                                       asio::redirect_error(asio::use_awaitable, failed));
            self->outgoing_.pop_front();
            if (failed) {
                self->close();
            }
        }
        if (self->closing_) {
            self->close();
        }
    }

    void close() {
        open_ = false;
        boost::system::error_code ignored;
        stream_.lowest_layer().shutdown(tcp::socket::shutdown_both, ignored);
        stream_.lowest_layer().close(ignored);
        timer_.cancel();
    }

    const SharedPtr shared_;
    const asio::any_io_executor pool_;
    Stream stream_;
    asio::steady_timer timer_;
    std::string peer_; // set once, before the first login
    std::deque<Bytes> outgoing_;
    std::size_t requests_ = 0;
    bool open_ = true;
    bool closing_ = false;
    bool heard_ = false;
    bool asked_ = false;
};

template <typename Stream>
void start(const SharedPtr& shared, const asio::any_io_executor& pool, Stream stream) {
    const auto on = stream.get_executor();
    auto connection = std::make_shared<Connection<Stream>>(shared, pool, std::move(stream));
    asio::co_spawn(
        on,
        [](std::shared_ptr<Connection<Stream>> it) -> asio::awaitable<void> {
            co_await it->run();
        }(std::move(connection)),
        asio::detached);
}

asio::awaitable<void> accept(SharedPtr shared, tcp::acceptor acceptor) {
    const auto pool = co_await asio::this_coro::executor;
    while (acceptor.is_open()) {
        boost::system::error_code failed;
        tcp::socket socket = co_await acceptor.async_accept(
            asio::make_strand(pool), asio::redirect_error(asio::use_awaitable, failed));
        if (failed) {
            // Out of descriptors, for one: wait, do not spin.
            asio::steady_timer pause(pool, std::chrono::milliseconds(100));
            co_await pause.async_wait(asio::redirect_error(asio::use_awaitable, failed));
            continue;
        }
        if (++shared->connections > shared->config.most_connections) {
            --shared->connections;
            continue; // the socket closes
        }
        socket.set_option(tcp::no_delay(true), failed);
        if (shared->tls) {
            start(shared, pool, TlsStream(std::move(socket), *shared->tls));
        } else {
            start(shared, pool, std::move(socket));
        }
    }
}

} // namespace

SwaListener::SwaListener(Config config, Handler handler)
    : shared_(std::make_shared<Shared>()), pool_(config.threads) {
    shared_->peers.set(config.peers);
    shared_->config = std::move(config);
    shared_->handler = std::move(handler);
    if (shared_->config.tls.has_value()) {
        shared_->tls = context_of(*shared_->config.tls);
    }
    tcp::acceptor acceptor(
        pool_,
        tcp::endpoint(asio::ip::make_address(shared_->config.address), shared_->config.port));
    port_ = acceptor.local_endpoint().port();
    asio::co_spawn(pool_, accept(shared_, std::move(acceptor)), asio::detached);
}

SwaListener::~SwaListener() {
    pool_.stop();
    pool_.join();
}

std::size_t SwaListener::connections() const {
    return shared_->connections;
}

void SwaListener::allow(std::vector<std::string> peers) {
    shared_->peers.set(std::move(peers));
}

} // namespace nswof
