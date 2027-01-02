#include "non3gpp_gateway/server.hpp"

#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"

#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <linux/udp.h>
#include <memory>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <optional>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <variant>
#include <vector>

#include "nf_config/nf_config.hpp"
#include "ngap_core/sctp_socket.hpp"
#include "non3gpp_gateway/gateway.hpp"

namespace non3gpp {
namespace {

using json = nlohmann::json;

std::atomic<bool> stopping{false};

sockaddr_in socket_address(std::uint32_t ip, std::uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_addr.s_addr = htonl(ip);
    out.sin_port = htons(port);
    return out;
}

[[noreturn]] void fail(const std::string& what) {
    throw std::runtime_error(what + ": " + std::strerror(errno));
}

int listen_on(int type, std::uint32_t ip, std::uint16_t port, const std::string& what) {
    const int fd = ::socket(AF_INET, type | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const int one = 1;
    const auto at = socket_address(ip, port);
    if (fd < 0 || ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0 ||
        ::bind(fd, reinterpret_cast<const sockaddr*>(&at), sizeof(at)) != 0 ||
        (type == SOCK_STREAM && ::listen(fd, 1024) != 0)) {
        fail(what + " at " + ipv4_text(ip) + ":" + std::to_string(port));
    }
    return fd;
}

std::optional<std::uint32_t> resolve(const std::string& host) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || found == nullptr) {
        return std::nullopt;
    }
    const auto ip = ntohl(reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr);
    ::freeaddrinfo(found);
    return ip;
}

// The address that this host uses towards the AMF, for the setting "auto".
std::uint32_t own_address(std::uint32_t towards) {
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    auto at = socket_address(towards, 9);
    socklen_t size = sizeof(at);
    const bool ok = fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&at), size) == 0 &&
                    ::getsockname(fd, reinterpret_cast<sockaddr*>(&at), &size) == 0;
    if (fd >= 0) {
        ::close(fd);
    }
    if (!ok) {
        fail("no route to the AMF");
    }
    return ntohl(at.sin_addr.s_addr);
}

// The association with the AMF: a thread that connects and reads, because the SCTP socket blocks.
class N2 {
public:
    struct Up {
        std::shared_ptr<ngap_core::SctpSocket> socket;
    };
    struct Down {};
    using Event = std::variant<Up, Down, Bytes>;

    N2(std::vector<std::string> hosts, std::uint16_t port, std::chrono::seconds again, int wake)
        : hosts_(std::move(hosts)), port_(port), again_(again), wake_(wake),
          thread_([this] { run(); }) {}
    ~N2() {
        stop_ = true;
        {
            const std::lock_guard lock(mutex_);
            if (socket_) {
                socket_->shutdown_now();
            }
        }
        thread_.join();
    }
    N2(const N2&) = delete;
    N2& operator=(const N2&) = delete;

    std::deque<Event> take() {
        const std::lock_guard lock(mutex_);
        return std::exchange(events_, {});
    }

private:
    void post(Event event) {
        {
            const std::lock_guard lock(mutex_);
            events_.push_back(std::move(event));
        }
        const std::uint64_t one = 1;
        [[maybe_unused]] const auto n = ::write(wake_, &one, sizeof(one));
    }
    void run() {
        for (std::size_t i = 0; !stop_; ++i) { // the AMFs of the list, one after the other
            const auto& host = hosts_[i % hosts_.size()];
            try {
                const auto ip = resolve(host);
                if (!ip) {
                    throw std::runtime_error("the name is not known");
                }
                auto socket = std::make_shared<ngap_core::SctpSocket>();
                socket->connect(ipv4_text(*ip), port_);
                {
                    const std::lock_guard lock(mutex_);
                    socket_ = socket;
                }
                if (stop_) {
                    return;
                }
                spdlog::info("n2: connected to {}", host);
                post(Up{socket});
                for (auto message = socket->receive(); !message.empty();
                     message = socket->receive()) {
                    post(std::move(message));
                }
                spdlog::warn("n2: {} closed the association", host);
            } catch (const std::exception& e) {
                spdlog::warn("n2: {}: {}", host, e.what());
            }
            const bool was_up = [this] {
                const std::lock_guard lock(mutex_);
                return std::exchange(socket_, nullptr) != nullptr;
            }();
            if (was_up) {
                post(Down{});
                --i; // this one first
            }
            for (int tenth = 0; tenth < again_.count() * 10 && !stop_; ++tenth) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }

    std::vector<std::string> hosts_;
    std::uint16_t port_;
    std::chrono::seconds again_;
    int wake_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::deque<Event> events_;
    std::shared_ptr<ngap_core::SctpSocket> socket_;
    std::thread thread_;
};

class Server : public Network {
public:
    Server(const Settings& settings, std::uint32_t radius_ip, std::uint16_t radius_port)
        : epoll_(::epoll_create1(EPOLL_CLOEXEC)), wake_(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
        ike_ = listen_on(SOCK_DGRAM, settings.outer_address, 500, "IKE");
        nat_ = listen_on(SOCK_DGRAM, settings.outer_address, settings.nat_port, "IKE");
        // ESP in UDP goes to the kernel's IPsec, the rest comes here (RFC 3948).
        const int encap = UDP_ENCAP_ESPINUDP;
        if (::setsockopt(nat_, IPPROTO_UDP, UDP_ENCAP, &encap, sizeof(encap)) != 0) {
            fail("ESP in UDP");
        }
        nas_ = listen_on(SOCK_STREAM, settings.inner.nas(), settings.nas_port, "NAS");
        nat_port_ = settings.nat_port;
        for (const int fd : {ike_, nat_, nas_, wake_}) {
            watch(fd, EPOLLIN);
        }
        if (settings.node.trusted) {
            radius_ = listen_on(SOCK_DGRAM, radius_ip, radius_port, "RADIUS");
            watch(radius_, EPOLLIN);
        }
    }
    ~Server() override {
        for (const auto& [fd, connection] : connections_) {
            ::close(fd);
        }
        for (const int fd : {ike_, nat_, nas_, radius_, wake_, epoll_}) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    }
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    int wake() const { return wake_; }

    void send_ike(const Peer& to, const Bytes& message) override {
        const bool marked = to.local_port == nat_port_;
        Bytes data(marked ? 4 : 0, 0);
        data.insert(data.end(), message.begin(), message.end());
        send_to(marked ? nat_ : ike_, to.ip, to.port, data);
    }
    void send_radius(std::uint32_t ip, std::uint16_t port, const Bytes& message) override {
        send_to(radius_, ip, port, message);
    }
    bool send_n2(const Bytes& message) override {
        if (!n2_) {
            return false;
        }
        try {
            n2_->send(message);
            return true;
        } catch (const std::exception& e) {
            spdlog::warn("n2: {}", e.what());
            return false;
        }
    }
    void send_nas(int connection, const Bytes& data) override {
        const auto it = connections_.find(connection);
        if (it == connections_.end()) {
            return;
        }
        auto& out = it->second;
        if (out.size() + data.size() > kMaxNasOutput) {
            spdlog::warn("nas: a phone does not read its messages");
            return;
        }
        out.insert(out.end(), data.begin(), data.end());
        flush(connection, out);
    }
    void close_nas(int connection) override {
        if (connections_.erase(connection) != 0) {
            ::close(connection);
        }
    }

    // One turn: at most `wait` for something to happen, then all of it.
    void turn(Gateway& gateway, N2& n2, std::chrono::milliseconds wait) {
        std::array<epoll_event, 64> events{};
        const int count = ::epoll_wait(
            epoll_, events.data(), static_cast<int>(events.size()), static_cast<int>(wait.count()));
        for (int i = 0; i < count; ++i) {
            const int fd = events[static_cast<std::size_t>(i)].data.fd;
            if (fd == ike_ || fd == nat_) {
                datagrams(fd, [&](const sockaddr_in& from, ike::View data) {
                    if (fd == nat_) {
                        if (data.size() < 4 || ike::get32(data, 0) != 0) {
                            return; // a NAT keepalive
                        }
                        data = data.subspan(4);
                    }
                    gateway.ike_message({.ip = ntohl(from.sin_addr.s_addr),
                                         .port = ntohs(from.sin_port),
                                         .local_port = fd == nat_ ? nat_port_ : std::uint16_t{500}},
                                        data);
                });
            } else if (fd == radius_) {
                datagrams(fd, [&](const sockaddr_in& from, ike::View data) {
                    gateway.radius_message(ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), data);
                });
            } else if (fd == nas_) {
                accept_nas(gateway);
            } else if (fd == wake_) {
                std::uint64_t value = 0;
                [[maybe_unused]] const auto n = ::read(wake_, &value, sizeof(value));
                for (auto& event : n2.take()) {
                    if (auto* up = std::get_if<N2::Up>(&event)) {
                        n2_ = std::move(up->socket);
                        gateway.n2_connected();
                    } else if (std::holds_alternative<N2::Down>(event)) {
                        n2_.reset();
                        gateway.n2_lost();
                    } else {
                        gateway.n2_message(std::get<Bytes>(event));
                    }
                }
            } else {
                nas(gateway, fd, events[static_cast<std::size_t>(i)].events);
            }
        }
    }

private:
    static constexpr std::size_t kMaxNasOutput = 256 * 1024;

    void watch(int fd, std::uint32_t events, int operation = EPOLL_CTL_ADD) {
        epoll_event event{};
        event.events = events;
        event.data.fd = fd;
        if (::epoll_ctl(epoll_, operation, fd, &event) != 0) {
            fail("epoll");
        }
    }
    static void send_to(int fd, std::uint32_t ip, std::uint16_t port, const Bytes& data) {
        const auto to = socket_address(ip, port);
        if (::sendto(fd,
                     data.data(),
                     data.size(),
                     0,
                     reinterpret_cast<const sockaddr*>(&to),
                     sizeof(to)) < 0) {
            spdlog::debug("send to {}: {}", ipv4_text(ip), std::strerror(errno));
        }
    }
    template <typename Use> void datagrams(int fd, Use use) {
        for (int i = 0; i < 256; ++i) { // the other sockets have their turn too
            sockaddr_in from{};
            socklen_t size = sizeof(from);
            const auto n = ::recvfrom(
                fd, buffer_.data(), buffer_.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
            if (n < 0) {
                return;
            }
            use(from, {buffer_.data(), static_cast<std::size_t>(n)});
        }
    }
    void accept_nas(Gateway& gateway) {
        for (;;) {
            sockaddr_in from{};
            socklen_t size = sizeof(from);
            const int fd = ::accept4(
                nas_, reinterpret_cast<sockaddr*>(&from), &size, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd < 0) {
                return;
            }
            const int one = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            watch(fd, EPOLLIN);
            connections_[fd];
            if (!gateway.nas_opened(fd, ntohl(from.sin_addr.s_addr))) {
                close_nas(fd);
            }
        }
    }
    void flush(int fd, Bytes& out) {
        const auto n = ::send(fd, out.data(), out.size(), MSG_NOSIGNAL);
        if (n > 0) {
            out.erase(out.begin(), out.begin() + n);
        }
        watch(fd, out.empty() ? EPOLLIN : EPOLLIN | EPOLLOUT, EPOLL_CTL_MOD);
    }
    void nas(Gateway& gateway, int fd, std::uint32_t events) {
        const auto it = connections_.find(fd);
        if (it == connections_.end()) {
            return; // closed in this turn
        }
        if ((events & EPOLLOUT) != 0) {
            flush(fd, it->second);
        }
        if ((events & (EPOLLIN | EPOLLHUP | EPOLLERR)) == 0) {
            return;
        }
        const auto n = ::recv(fd, buffer_.data(), buffer_.size(), 0);
        if (n > 0) {
            gateway.nas_data(fd, {buffer_.data(), static_cast<std::size_t>(n)});
        } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
            gateway.nas_closed(fd);
            close_nas(fd);
        }
    }

    int epoll_, wake_, ike_ = -1, nat_ = -1, nas_ = -1, radius_ = -1;
    std::uint16_t nat_port_ = 4500;
    std::shared_ptr<ngap_core::SctpSocket> n2_;
    std::unordered_map<int, Bytes> connections_; // with what they still have to be sent
    std::array<std::uint8_t, 65536> buffer_{};
};

std::array<std::uint8_t, 3> three_octets(const std::string& hex) {
    if (hex.size() != 6 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        throw std::invalid_argument("not six hexadecimal digits: \"" + hex + "\"");
    }
    const auto v = std::stoul(hex, nullptr, 16);
    return {static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 8),
            static_cast<std::uint8_t>(v)};
}

ike::Policy algorithms(const json& config, const std::string& key, bool with_exchange) {
    const auto part = nf_config::require<json>(config, key);
    const auto names = [&](const char* name) {
        return nf_config::require<std::vector<std::string>>(part, name);
    };
    return ike::policy(names("encryption"),
                       names("integrity"),
                       with_exchange ? names("prf") : std::vector<std::string>{},
                       with_exchange ? names("groups") : std::vector<std::string>{});
}

std::string first_line(const std::string& path) {
    std::ifstream file(path);
    std::string out;
    if (!std::getline(file, out) || out.empty()) {
        throw std::runtime_error("no secret in " + path);
    }
    return out;
}

Settings read_settings(const json& config, const std::string& prefix, bool trusted) {
    using nf_config::require;
    Settings out;
    out.node.trusted = trusted;
    out.node.plmn =
        plmn_octets(require<std::string>(config, "mcc"), require<std::string>(config, "mnc"));
    out.node.id = require<std::uint32_t>(config, trusted ? "tngf_id" : "n3iwf_id");
    if (!trusted && out.node.id > 0xFFFF) {
        throw std::invalid_argument("n3iwf_id has 16 bits (TS 38.413 9.3.1.57)");
    }
    out.node.name = require<std::string>(config, "node_name");
    for (const auto& area : require<json>(config, "supported_areas")) {
        Node::Area to{.tac = three_octets(require<std::string>(area, "tac")), .slices = {}};
        for (const auto& slice : require<json>(area, "slices")) {
            Snssai s{.sst = require<std::uint8_t>(slice, "sst"), .sd = {}};
            if (slice.contains("sd")) {
                s.sd = three_octets(slice.at("sd").get<std::string>());
            }
            to.slices.push_back(s);
        }
        if (to.slices.empty()) {
            throw std::invalid_argument("an area without slices");
        }
        out.node.areas.push_back(std::move(to));
    }
    if (out.node.areas.empty()) {
        throw std::invalid_argument("supported_areas is empty");
    }
    out.ike = algorithms(config, "ike_algorithms", true);
    out.esp = algorithms(config, "esp_algorithms", false);
    out.inner = InnerNetwork(require<std::string>(config, "inner_network"));
    out.nas_port = require<std::uint16_t>(config, "nas_tcp_port");
    out.narrow_selectors = require<bool>(config, "narrow_traffic_selectors");
    out.max_phones = require<std::size_t>(config, "max_phones");
    if (out.max_phones == 0 || out.max_phones > out.inner.phones()) {
        throw std::invalid_argument("max_phones has to be 1 to " +
                                    std::to_string(out.inner.phones()) +
                                    " with this inner_network");
    }
    out.cookie_threshold = require<std::size_t>(config, "cookie_threshold");
    out.retransmit = std::chrono::milliseconds(require<std::uint32_t>(config, "retransmit_ms"));
    out.retransmissions = require<unsigned>(config, "retransmissions");
    out.establishment =
        std::chrono::seconds(require<std::uint32_t>(config, "establishment_seconds"));
    out.liveness = std::chrono::seconds(require<std::uint32_t>(config, "liveness_seconds"));

    const auto host = require<std::vector<std::string>>(config, "amf_hosts").at(0);
    const auto address = [&](const char* key, const char* env) {
        const auto text = require<std::string>(config, key, (prefix + env).c_str());
        if (text != "auto") {
            return parse_ipv4(text);
        }
        const auto amf = resolve(host);
        if (!amf) {
            throw std::runtime_error("the AMF's name \"" + host + "\" is not known");
        }
        return own_address(*amf);
    };
    out.outer_address = address("ike_address", "_IKE_ADDRESS");
    out.n3_address = address("n3_address", "_N3_ADDRESS");
    out.identity = require<std::string>(config, "ike_identity");
    if (out.identity == "auto") {
        out.identity = ipv4_text(out.outer_address);
    }
    if (trusted) {
        for (const auto& point : require<json>(config, "access_points")) {
            const auto ip = resolve(require<std::string>(point, "address"));
            if (!ip) {
                throw std::runtime_error("the address of an access point is not known");
            }
            out.access_points[*ip] = first_line(require<std::string>(point, "secret_path"));
        }
    }
    return out;
}

// The numbers of the gateway as metrics: what changed since the last time.
class Metrics {
public:
    explicit Metrics(const std::string& name) : meter_(sbi_core::get_meter(name)), name_(name) {}
    void total(const char* what, const char* text, std::uint64_t now) {
        auto& c = counters_[what];
        if (!c.counter) {
            c.counter = meter_->CreateUInt64Counter(name_ + "_" + what + "_total", text);
        }
        if (now != c.shown) {
            c.counter->Add(now - c.shown);
            c.shown = now;
        }
    }
    void level(const char* what, const char* text, std::int64_t now) {
        auto& c = levels_[what];
        if (!c.counter) {
            c.counter = meter_->CreateInt64UpDownCounter(name_ + "_" + what, text);
        }
        if (now != c.shown) {
            c.counter->Add(now - c.shown);
            c.shown = now;
        }
    }

private:
    using Meter = decltype(sbi_core::get_meter(std::string{}));
    struct Total {
        decltype(std::declval<Meter>()->CreateUInt64Counter("")) counter;
        std::uint64_t shown = 0;
    };
    struct Level {
        decltype(std::declval<Meter>()->CreateInt64UpDownCounter("")) counter;
        std::int64_t shown = 0;
    };
    Meter meter_;
    std::string name_;
    std::unordered_map<std::string, Total> counters_;
    std::unordered_map<std::string, Level> levels_;
};

void show(Metrics& metrics, const Gateway& gateway, const UserPlaneCounters& traffic) {
    const auto& c = gateway.counters();
    metrics.level("n2_ready", "1 while the AMF has accepted this gateway", gateway.ready());
    metrics.level("phones", "Phones with a context", static_cast<std::int64_t>(gateway.phones()));
    metrics.level("pdu_sessions", "PDU sessions", static_cast<std::int64_t>(gateway.sessions()));
    metrics.total("registrations_started", "Phones that started", c.registrations_started);
    metrics.total("connected", "Phones that got their signalling SA", c.connected);
    metrics.total("refused", "Attempts that were refused", c.refused);
    metrics.total("lost", "Connected phones that were lost", c.lost);
    metrics.total("sessions_failed", "PDU sessions without an SA", c.sessions_failed);
    metrics.total("ike_dropped", "IKE messages dropped", c.ike_dropped);
    metrics.total("radius_dropped", "RADIUS messages dropped", c.radius_dropped);
    metrics.total("uplink_packets", "Packets from phones", traffic.uplink_packets);
    metrics.total("uplink_octets", "Octets from phones", traffic.uplink_octets);
    metrics.total("downlink_packets", "Packets to phones", traffic.downlink_packets);
    metrics.total("downlink_octets", "Octets to phones", traffic.downlink_octets);
    metrics.total("dropped_packets", "User packets dropped", traffic.dropped);
}

} // namespace

int run_gateway(const std::string& name, bool trusted, const std::string& config_dir) {
    std::signal(SIGPIPE, SIG_IGN);
    sbi_core::init_logging(name);
    const auto config = nf_config::load(name, config_dir);
    std::string prefix = name;
    std::ranges::transform(prefix, prefix.begin(), [](unsigned char c) { return std::toupper(c); });
    sbi_core::init_metrics(nf_config::require<std::string>(
        config, "metrics_bind_address", (prefix + "_METRICS_BIND_ADDRESS").c_str()));
    try {
        const auto settings = read_settings(config, prefix, trusted);
        std::unique_ptr<ike::Identity> identity;
        std::uint32_t radius_ip = 0;
        std::uint16_t radius_port = 0;
        if (trusted) {
            radius_ip = parse_ipv4(nf_config::require<std::string>(config, "radius_bind_address"));
            radius_port = nf_config::require<std::uint16_t>(config, "radius_port");
        } else {
            identity = std::make_unique<ike::Identity>(
                nf_config::require<std::string>(config, "certificate_path"),
                nf_config::require<std::string>(config, "private_key_path"));
        }
        const auto ipsec = kernel_ipsec(nf_config::require<std::string>(config, "inner_interface"),
                                        settings.inner);
        UserPlaneCounters traffic;
        const auto user_plane =
            socket_user_plane(settings.n3_address,
                              settings.inner,
                              nf_config::require<int>(config, "receive_buffer_kilobytes"),
                              nf_config::require<bool>(config, "gre_protocol_type"),
                              traffic);
        Server server(settings, radius_ip, radius_port);
        Gateway gateway(settings, identity.get(), server, *ipsec, *user_plane);
        N2 n2(nf_config::require<std::vector<std::string>>(config, "amf_hosts"),
              nf_config::require<std::uint16_t>(config, "amf_port"),
              std::chrono::seconds(
                  nf_config::require<std::uint32_t>(config, "amf_reconnect_seconds")),
              server.wake());
        spdlog::info("{}: IKE at {}, N3 at {}, phones in {}",
                     name,
                     ipv4_text(settings.outer_address),
                     ipv4_text(settings.n3_address),
                     nf_config::require<std::string>(config, "inner_network"));

        // The gateway belongs to this thread, so it takes new settings between two turns.
        std::mutex waiting_mutex;
        std::optional<Settings> waiting;
        std::vector<std::string> followed{"narrow_traffic_selectors",
                                          "max_phones",
                                          "cookie_threshold",
                                          "retransmit_ms",
                                          "retransmissions",
                                          "establishment_seconds",
                                          "liveness_seconds"};
        if (trusted) {
            followed.emplace_back("access_points");
        }
        const auto live_settings =
            nf_config::on_change(std::move(followed), [&](const nlohmann::json& wanted) {
                auto next = read_settings(wanted, prefix, trusted);
                const std::lock_guard lock(waiting_mutex);
                waiting = std::move(next);
            });

        std::signal(SIGTERM, [](int) { stopping = true; });
        std::signal(SIGINT, [](int) { stopping = true; });
        Metrics metrics(name);
        constexpr std::chrono::milliseconds kTurn{100};
        auto next_tick = Clock::now();
        while (!stopping) {
            server.turn(gateway, n2, kTurn);
            {
                const std::lock_guard lock(waiting_mutex);
                if (waiting) {
                    gateway.follow(*waiting);
                    waiting.reset();
                    spdlog::info("{}: the limits are new", name);
                }
            }
            if (const auto now = Clock::now(); now >= next_tick) {
                gateway.tick();
                show(metrics, gateway, traffic);
                next_tick = now + kTurn;
            }
        }
        spdlog::info("{}: stopping", name);
        gateway.stop();
        for (const auto end = Clock::now() + std::chrono::seconds(1); Clock::now() < end;) {
            server.turn(gateway, n2, kTurn); // the last answers
        }
    } catch (const std::exception& e) {
        nf_config::fatal(name + ": " + e.what());
    }
    return 0;
}

} // namespace non3gpp
