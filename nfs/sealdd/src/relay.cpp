#include "relay.hpp"

#include <boost/asio.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace sealdd {

namespace asio = boost::asio;
using asio::ip::tcp;
using asio::ip::udp;
using Error = boost::system::error_code;
using Strand = asio::strand<asio::io_context::executor_type>;
using Steady = std::chrono::steady_clock;

namespace {

// A limit in bit/s with room for a quarter of a second, at least for one large datagram.
class Bucket {
public:
    void rate(std::uint64_t bits) {
        bytes_ = static_cast<double>(bits) / 8;
        left_ = std::min(left_, room());
    }
    // How long to wait until `size` may go; zero: now, and it is taken.
    std::chrono::nanoseconds take(std::size_t size) {
        if (bytes_ <= 0) {
            return {};
        }
        const auto now = Steady::now();
        left_ =
            std::min(room(), left_ + bytes_ * std::chrono::duration<double>(now - last_).count());
        last_ = now;
        const auto need = static_cast<double>(size);
        if (left_ >= need) {
            left_ -= need;
            return {};
        }
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::duration<double>((need - left_) / bytes_)) +
               std::chrono::microseconds(100);
    }

private:
    [[nodiscard]] double room() const { return std::max(bytes_ / 4, 65536.0); }
    double bytes_ = 0;
    double left_ = 65536;
    Steady::time_point last_ = Steady::now();
};

class Flow : public std::enable_shared_from_this<Flow> {
public:
    virtual ~Flow() = default;
    Flow(asio::io_context& io, Relay::Ends ends)
        : strand_(asio::make_strand(io)), ends_(std::move(ends)) {}
    virtual void start() = 0;
    virtual void stop() = 0; // on the strand

    void begin() {
        asio::dispatch(strand_, [self = shared_from_this()] { self->start(); });
    }
    void limit(const Relay::Limits& limits) {
        asio::dispatch(strand_, [self = shared_from_this(), limits] {
            self->up_.rate(limits.up);
            self->down_.rate(limits.down);
        });
    }
    void end() {
        asio::dispatch(strand_, [self = shared_from_this()] { self->stop(); });
    }
    [[nodiscard]] Relay::Count count() const {
        return {.up = up_octets_, .down = down_octets_, .dropped = dropped_};
    }

protected:
    Strand strand_;
    const Relay::Ends ends_;
    Bucket up_, down_;
    std::atomic<std::uint64_t> up_octets_{0}, down_octets_{0}, dropped_{0};
};

class UdpFlow : public Flow {
public:
    UdpFlow(asio::io_context& io, Relay::Ends ends, udp::socket phone, udp::socket server)
        : Flow(io, std::move(ends)), phone_(std::move(phone)), server_(std::move(server)),
          address_(asio::ip::make_address(ends_.phone)) {}
    void start() override {
        from_phone();
        from_server();
    }
    void stop() override {
        Error ignored;
        phone_.close(ignored);
        server_.close(ignored);
    }

private:
    std::shared_ptr<UdpFlow> self() {
        return std::static_pointer_cast<UdpFlow>(shared_from_this());
    }

    void from_phone() {
        phone_.async_receive_from(
            asio::buffer(up_data_),
            sender_,
            asio::bind_executor(strand_, [self = self()](const Error& error, std::size_t size) {
                if (!self->phone_.is_open() || error == asio::error::operation_aborted) {
                    return;
                }
                if (!error && self->sender_.address() == self->address_) {
                    self->at_ = self->sender_; // its port may change
                    self->pass(self->up_, size, self->up_octets_, [&](Error& failed) {
                        self->server_.send(asio::buffer(self->up_data_, size), 0, failed);
                    });
                }
                self->from_phone();
            }));
    }
    void from_server() {
        server_.async_receive(
            asio::buffer(down_data_),
            asio::bind_executor(strand_, [self = self()](const Error& error, std::size_t size) {
                if (!self->server_.is_open() || error == asio::error::operation_aborted) {
                    return;
                }
                // Before its first datagram nobody knows the port of the phone.
                if (!error && self->at_.port() != 0) {
                    self->pass(self->down_, size, self->down_octets_, [&](Error& failed) {
                        self->phone_.send_to(
                            asio::buffer(self->down_data_, size), self->at_, 0, failed);
                    });
                }
                self->from_server();
            }));
    }
    template <typename Send>
    void pass(Bucket& bucket, std::size_t size, std::atomic<std::uint64_t>& octets, Send send) {
        if (bucket.take(size) > std::chrono::nanoseconds::zero()) {
            ++dropped_;
            return;
        }
        Error failed; // a full socket buffer, or an ICMP error of an earlier datagram
        send(failed);
        if (failed) {
            ++dropped_;
        } else {
            octets += size;
        }
    }

    udp::socket phone_, server_;
    const asio::ip::address address_;
    udp::endpoint sender_, at_;
    std::array<std::uint8_t, 65536> up_data_{}, down_data_{};
};

class TcpFlow : public Flow {
public:
    TcpFlow(asio::io_context& io, Relay::Ends ends, tcp::acceptor acceptor, std::size_t most)
        : Flow(io, std::move(ends)), acceptor_(std::move(acceptor)), resolver_(strand_),
          address_(asio::ip::make_address(ends_.phone)), most_(most) {}
    void start() override { accept(); }
    void stop() override {
        Error ignored;
        acceptor_.close(ignored);
        resolver_.cancel();
        for (const auto& pair : pairs_) {
            if (const auto open = pair.lock()) {
                open->close();
            }
        }
    }

private:
    struct Pair {
        explicit Pair(const Strand& strand)
            : phone(strand), server(strand), up_wait(strand), down_wait(strand) {}
        void close() {
            Error ignored;
            phone.close(ignored);
            server.close(ignored);
            up_wait.cancel();
            down_wait.cancel();
        }
        tcp::socket phone, server;
        asio::steady_timer up_wait, down_wait;
        std::array<std::uint8_t, 16384> up{}, down{};
        int ended = 0;
    };
    std::shared_ptr<TcpFlow> self() {
        return std::static_pointer_cast<TcpFlow>(shared_from_this());
    }

    void accept() {
        const auto pair = std::make_shared<Pair>(strand_);
        acceptor_.async_accept(
            pair->phone, asio::bind_executor(strand_, [self = self(), pair](const Error& error) {
                if (!self->acceptor_.is_open() || error == asio::error::operation_aborted) {
                    return;
                }
                if (!error) {
                    self->connect(pair);
                }
                self->accept();
            }));
    }
    void connect(const std::shared_ptr<Pair>& pair) {
        std::erase_if(pairs_, [](const auto& old) { return old.expired(); });
        Error unknown;
        const auto from = pair->phone.remote_endpoint(unknown);
        if (unknown || from.address() != address_ || pairs_.size() >= most_) {
            pair->close();
            return;
        }
        pairs_.push_back(pair);
        resolver_.async_resolve(
            ends_.server,
            std::to_string(ends_.port),
            [self = self(), pair](const Error& error, const tcp::resolver::results_type& found) {
                if (error || !pair->phone.is_open()) {
                    pair->close();
                    return;
                }
                asio::async_connect(
                    pair->server, found, [self, pair](const Error& failed, const tcp::endpoint&) {
                        if (failed || !pair->phone.is_open()) {
                            pair->close();
                            return;
                        }
                        self->copy(pair, true);
                        self->copy(pair, false);
                    });
            });
    }
    void copy(const std::shared_ptr<Pair>& pair, bool up) {
        auto& from = up ? pair->phone : pair->server;
        from.async_read_some(
            asio::buffer(up ? pair->up : pair->down),
            [self = self(), pair, up](const Error& error, std::size_t size) {
                if (error) {
                    Error ignored; // one direction may end before the other
                    (up ? pair->server : pair->phone).shutdown(tcp::socket::shutdown_send, ignored);
                    if (error != asio::error::eof || ++pair->ended == 2) {
                        pair->close();
                    }
                    return;
                }
                self->write(pair, up, size);
            });
    }
    void write(const std::shared_ptr<Pair>& pair, bool up, std::size_t size) {
        if (const auto wait = (up ? up_ : down_).take(size);
            wait > std::chrono::nanoseconds::zero()) {
            auto& timer = up ? pair->up_wait : pair->down_wait;
            timer.expires_after(wait);
            timer.async_wait([self = self(), pair, up, size](const Error& error) {
                if (!error) {
                    self->write(pair, up, size);
                }
            });
            return;
        }
        asio::async_write(up ? pair->server : pair->phone,
                          asio::buffer(up ? pair->up : pair->down, size),
                          [self = self(), pair, up, size](const Error& error, std::size_t) {
                              if (error) {
                                  pair->close();
                                  return;
                              }
                              (up ? self->up_octets_ : self->down_octets_) += size;
                              self->copy(pair, up);
                          });
    }

    tcp::acceptor acceptor_;
    tcp::resolver resolver_;
    const asio::ip::address address_;
    const std::size_t most_;
    std::vector<std::weak_ptr<Pair>> pairs_;
};

} // namespace

struct Relay::Shared {
    Settings settings;
    asio::io_context io;
    asio::executor_work_guard<asio::io_context::executor_type> busy = asio::make_work_guard(io);
    mutable std::mutex mutex;
    std::map<std::string, std::pair<std::shared_ptr<Flow>, std::uint16_t>> flows; // and its port
    std::uint16_t next = 0;
    std::vector<std::jthread> threads;
};

Relay::Relay(const Settings& settings) : shared_(std::make_unique<Shared>()) {
    Error wrong;
    asio::ip::make_address(settings.address, wrong);
    if (wrong || settings.first_port == 0 || settings.last_port < settings.first_port) {
        throw std::runtime_error("the relay needs an IP address and a range of ports");
    }
    shared_->settings = settings;
    shared_->next = settings.first_port;
    for (std::size_t i = 0; i < std::max<std::size_t>(settings.threads, 1); ++i) {
        shared_->threads.emplace_back([this] { shared_->io.run(); });
    }
}

Relay::~Relay() {
    shared_->io.stop();
    shared_->threads.clear(); // joins them
}

tl::expected<Relay::Opened, std::string>
Relay::open(const std::string& id, const Ends& ends, const Limits& limits) {
    const auto& settings = shared_->settings;
    Error failed;
    asio::ip::make_address(ends.phone, failed);
    if (failed) {
        return tl::make_unexpected("the phone has no address");
    }
    const auto here = asio::ip::make_address(settings.address);
    Opened out;
    std::optional<udp::socket> to_server;
    if (!ends.tcp) {
        udp::resolver resolver(shared_->io);
        const auto found = resolver.resolve(ends.server, std::to_string(ends.port), failed);
        if (failed || found.empty()) {
            return tl::make_unexpected("the address of the application server is not known");
        }
        const auto server = found.begin()->endpoint();
        to_server.emplace(shared_->io);
        to_server->open(server.protocol(), failed);
        if (!failed) {
            to_server->connect(server, failed);
        }
        if (failed) {
            return tl::make_unexpected("no way to the application server: " + failed.message());
        }
        out.server_address = to_server->local_endpoint().address().to_string();
        out.server_port = to_server->local_endpoint().port();
        to_server->non_blocking(true, failed);
    }
    const std::lock_guard lock(shared_->mutex);
    if (shared_->flows.contains(id)) {
        return tl::make_unexpected("it is open");
    }
    if (ends.phone_port >= settings.first_port && ends.phone_port <= settings.last_port) {
        shared_->next = ends.phone_port;
    }
    const int ports = settings.last_port - settings.first_port + 1;
    for (int tried = 0; tried < ports; ++tried) {
        const auto port = shared_->next;
        shared_->next =
            port == settings.last_port ? settings.first_port : static_cast<std::uint16_t>(port + 1);
        if (std::ranges::any_of(shared_->flows,
                                [&](const auto& flow) { return flow.second.second == port; })) {
            continue;
        }
        std::shared_ptr<Flow> flow;
        Error taken;
        if (ends.tcp) {
            tcp::acceptor acceptor(shared_->io);
            acceptor.open(tcp::endpoint(here, port).protocol(), taken);
            acceptor.set_option(tcp::acceptor::reuse_address(true), taken);
            acceptor.bind({here, port}, taken);
            if (!taken) {
                acceptor.listen(asio::socket_base::max_listen_connections, taken);
            }
            if (!taken) {
                flow = std::make_shared<TcpFlow>(
                    shared_->io, ends, std::move(acceptor), settings.most_tcp);
            }
        } else {
            udp::socket phone(shared_->io);
            phone.open(udp::endpoint(here, port).protocol(), taken);
            phone.bind({here, port}, taken);
            if (!taken) {
                phone.non_blocking(true, taken);
                flow = std::make_shared<UdpFlow>(
                    shared_->io, ends, std::move(phone), *std::move(to_server));
            }
        }
        if (flow == nullptr) {
            continue; // another program has it
        }
        flow->limit(limits);
        flow->begin();
        shared_->flows.emplace(id, std::pair{std::move(flow), port});
        out.phone_port = port;
        return out;
    }
    return tl::make_unexpected("no port is free");
}

void Relay::limit(const std::string& id, const Limits& limits) {
    const std::lock_guard lock(shared_->mutex);
    if (const auto it = shared_->flows.find(id); it != shared_->flows.end()) {
        it->second.first->limit(limits);
    }
}

void Relay::close(const std::string& id) {
    const std::lock_guard lock(shared_->mutex);
    if (const auto it = shared_->flows.find(id); it != shared_->flows.end()) {
        it->second.first->end();
        shared_->flows.erase(it);
    }
}

std::optional<Relay::Count> Relay::count(const std::string& id) const {
    const std::lock_guard lock(shared_->mutex);
    const auto it = shared_->flows.find(id);
    return it == shared_->flows.end() ? std::nullopt : std::optional(it->second.first->count());
}

} // namespace sealdd
