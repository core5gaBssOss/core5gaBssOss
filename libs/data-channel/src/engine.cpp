#include "data_channel/engine.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

#include "certificate.hpp"
#include "usrsctp.h"

namespace data_channel {
namespace {

using boost::asio::ip::udp;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr auto kTick = 10ms;
constexpr long kMtu = 1200; // of a UDP payload: fits through each tunnel of a mobile network
constexpr std::uint32_t kSctpMtu = 1131; // in it, after DTLS 1.2 with AES-GCM and room for tunnels
constexpr std::uint16_t kStreams = 65535;

// What belongs to one DTLS connection and its SCTP association. Only the thread of the engine
// touches it.
struct Link {
    Link(boost::asio::io_context& ioc, Engine::Callbacks cb)
        : socket(ioc), callbacks(std::move(cb)) {}
    std::uint64_t id = 0;
    udp::socket socket;
    Engine::Callbacks callbacks;
    std::uint16_t own_sctp_port = 5000;
    std::uint16_t sctp_port = 5000;
    std::vector<std::string> fingerprints;
    udp::endpoint peer;
    bool connected = false;
    bool sure = false; // the certificate is that of the SDP
    State state = State::Waiting;
    Clock::time_point since = Clock::now();
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl{nullptr, SSL_free};
    BIO* in = nullptr; // of `ssl`
    struct socket* sctp = nullptr;
    std::map<std::uint16_t, Delivery> deliveries;
    std::map<std::uint16_t, std::string> parts; // of messages that are not complete
    std::deque<Message> waiting;
    std::size_t waiting_octets = 0;
    std::array<unsigned char, 65536> packet{};
    udp::endpoint sender;
    std::uint64_t octets = 0;
};

struct Relay {
    explicit Relay(boost::asio::io_context& ioc) : socket(ioc) {}
    udp::socket socket;
    std::optional<udp::endpoint> peer;
    udp::endpoint sender;
    std::weak_ptr<Relay> other;
    std::array<unsigned char, 65536> packet{};
    std::uint64_t octets = 0;
};

// Packets that OpenSSL writes leave at once, each as it is.
int bio_write(BIO* bio, const char* data, int length) {
    auto* link = static_cast<Link*>(BIO_get_data(bio));
    boost::system::error_code ignored; // lost, like any packet
    link->socket.send_to(
        boost::asio::buffer(data, static_cast<std::size_t>(length)), link->peer, 0, ignored);
    return length;
}
long bio_ctrl(BIO*, int command, long, void*) {
    switch (command) {
        case BIO_CTRL_FLUSH:
            return 1;
        case BIO_CTRL_DGRAM_QUERY_MTU:
        case BIO_CTRL_DGRAM_GET_FALLBACK_MTU:
            return kMtu;
        default:
            return 0;
    }
}
int bio_create(BIO* bio) {
    BIO_set_init(bio, 1);
    return 1;
}
BIO_METHOD* bio_method() {
    static BIO_METHOD* const method = [] {
        auto* m = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "udp");
        BIO_meth_set_write(m, bio_write);
        BIO_meth_set_ctrl(m, bio_ctrl);
        BIO_meth_set_create(m, bio_create);
        return m;
    }();
    return method;
}

// usrsctp is one for the whole process.
std::mutex one_engine;
std::set<Link*> links; // whose packets usrsctp may still have; only the thread of the engine

int sctp_packet(void* address, void* data, std::size_t length, std::uint8_t, std::uint8_t) {
    auto* link = static_cast<Link*>(address);
    if (links.contains(link) && link->ssl != nullptr && link->sure) {
        SSL_write(link->ssl.get(), data, static_cast<int>(length));
    }
    return 0;
}

} // namespace

struct Engine::Core : std::enable_shared_from_this<Engine::Core> {
    Core(const Certificate& certificate, Settings wanted)
        : settings(wanted), context(SSL_CTX_new(DTLS_method()), SSL_CTX_free), timer(ioc) {
        auto* ctx = context.get();
        if (ctx == nullptr || SSL_CTX_set_min_proto_version(ctx, DTLS1_2_VERSION) != 1 ||
            SSL_CTX_set_cipher_list(ctx, "ECDHE+AESGCM:ECDHE+CHACHA20") != 1) {
            throw std::runtime_error("DTLS cannot be set up");
        }
        certificate.use_in(ctx);
        // Who the peer is, its fingerprint says (RFC 8122), not an authority.
        SSL_CTX_set_verify(ctx,
                           SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                           [](int, X509_STORE_CTX*) { return 1; });
        SSL_CTX_set_options(ctx, SSL_OP_NO_QUERY_MTU | SSL_OP_NO_RENEGOTIATION);
    }

    // --- the thread ---

    template <typename Work> auto ask(Work work) { // and wait for the answer
        if (std::this_thread::get_id() == thread.get_id()) {
            return work();
        }
        std::packaged_task<decltype(work())()> task(std::move(work));
        auto answer = task.get_future();
        boost::asio::post(ioc, [&task] { task(); });
        return answer.get();
    }

    void run() {
        usrsctp_init_nothreads(0, sctp_packet, nullptr);
        usrsctp_sysctl_set_sctp_ecn_enable(0);
        usrsctp_sysctl_set_sctp_blackhole(2); // no answers to packets for nobody
        usrsctp_sysctl_set_sctp_nr_outgoing_streams_default(1024);
        last_tick = Clock::now();
        tick();
        const auto work = boost::asio::make_work_guard(ioc);
        ioc.run();
        for (auto& [id, link] : all) {
            end(*link);
        }
        all.clear();
        relays.clear();
        for (int i = 0; i < 100 && usrsctp_finish() != 0; ++i) {
            usrsctp_handle_timers(10);
            std::this_thread::sleep_for(1ms);
        }
    }

    void tick() {
        timer.expires_after(kTick);
        timer.async_wait([this](const boost::system::error_code& stopped) {
            if (stopped) {
                return;
            }
            const auto now = Clock::now();
            const auto passed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick);
            last_tick += passed;
            usrsctp_handle_timers(static_cast<std::uint32_t>(passed.count()));
            std::vector<std::shared_ptr<Link>> now_there;
            for (const auto& [id, link] : all) {
                now_there.push_back(link);
            }
            for (const auto& link : now_there) { // a callback may close one
                if (link->connected && link->state != State::Down) {
                    if (link->state == State::Waiting) {
                        if (now - link->since > settings.longest_setup) {
                            down(*link, "the other end did not answer in time");
                            continue;
                        }
                        if (DTLSv1_handle_timeout(link->ssl.get()) > 0) {
                            handshake(*link);
                        }
                    }
                    flush(*link);
                }
            }
            tick();
        });
    }

    // --- one end ---

    void receive(const std::shared_ptr<Link>& link) {
        link->socket.async_receive_from(
            boost::asio::buffer(link->packet),
            link->sender,
            [this, link](const boost::system::error_code& error, std::size_t length) {
                if (error == boost::asio::error::operation_aborted || !link->socket.is_open()) {
                    return;
                }
                if (!error && link->connected && link->state != State::Down &&
                    link->sender == link->peer) {
                    take(*link, length);
                }
                if (link->socket.is_open()) {
                    receive(link);
                }
            });
    }

    void take(Link& link, std::size_t length) {
        BIO_write(link.in, link.packet.data(), static_cast<int>(length));
        if (!link.sure && !handshake(link)) {
            return;
        }
        std::array<unsigned char, 65536> plain;
        for (;;) {
            ERR_clear_error();
            const int got = SSL_read(link.ssl.get(), plain.data(), static_cast<int>(plain.size()));
            if (got <= 0) {
                const int why = SSL_get_error(link.ssl.get(), got);
                if (why == SSL_ERROR_ZERO_RETURN) {
                    down(link, "the other end closed it");
                }
                break;
            }
            usrsctp_conninput(&link, plain.data(), static_cast<std::size_t>(got), 0);
            if (link.state == State::Down) {
                return;
            }
        }
        flush(link);
    }

    // True: DTLS is there, now or since before.
    bool handshake(Link& link) {
        ERR_clear_error();
        const int done = SSL_do_handshake(link.ssl.get());
        if (done != 1) {
            const int why = SSL_get_error(link.ssl.get(), done);
            if (why != SSL_ERROR_WANT_READ && why != SSL_ERROR_WANT_WRITE) {
                down(link, "DTLS failed");
            }
            return false;
        }
        if (link.sure) {
            return true;
        }
        if (!is_known(link.ssl.get(), link.fingerprints)) {
            down(link, "its certificate is not that of the session description");
            return false;
        }
        link.sure = true;
        associate(link);
        return link.state != State::Down;
    }

    static int sctp_event(struct socket*,
                          union sctp_sockstore,
                          void* data,
                          std::size_t length,
                          struct sctp_rcvinfo info,
                          int flags,
                          void* user) {
        auto* link = static_cast<Link*>(user);
        const std::unique_ptr<void, decltype(&std::free)> owned(data, std::free);
        if (data == nullptr || !links.contains(link)) {
            return 1;
        }
        auto& core = *static_cast<Core*>(SSL_get_app_data(link->ssl.get()));
        if ((flags & MSG_NOTIFICATION) != 0) {
            core.heard(*link, *static_cast<const union sctp_notification*>(data), length);
            return 1;
        }
        auto& part = link->parts[info.rcv_sid];
        part.append(static_cast<const char*>(data), length);
        if (part.size() > core.settings.most_octets) {
            core.down(*link, "a message is too long");
            return 1;
        }
        if ((flags & MSG_EOR) != 0) {
            const auto kind = ntohl(info.rcv_ppid);
            Message message{.stream = info.rcv_sid, .kind = kind, .data = std::move(part)};
            link->parts.erase(info.rcv_sid);
            if (kind == static_cast<std::uint32_t>(Kind::Text_empty) ||
                kind == static_cast<std::uint32_t>(Kind::Binary_empty)) {
                message.data.clear(); // RFC 8831 6.6: one octet stands for none
            }
            link->octets += message.data.size();
            if (link->callbacks.message) {
                link->callbacks.message(std::move(message));
            }
        }
        return 1;
    }

    void heard(Link& link, const union sctp_notification& news, std::size_t length) {
        if (length != news.sn_header.sn_length || news.sn_header.sn_type != SCTP_ASSOC_CHANGE) {
            return;
        }
        switch (news.sn_assoc_change.sac_state) {
            case SCTP_COMM_UP:
                if (link.state == State::Waiting) {
                    link.state = State::Up;
                    if (link.callbacks.state) {
                        link.callbacks.state(State::Up);
                    }
                }
                break;
            case SCTP_COMM_LOST:
            case SCTP_SHUTDOWN_COMP:
            case SCTP_CANT_STR_ASSOC:
                down(link, "the association ended");
                break;
            default:
                break;
        }
    }

    void associate(Link& link) { // RFC 8841 9.3: both ends start it
        links.insert(&link);
        usrsctp_register_address(&link);
        link.sctp =
            usrsctp_socket(AF_CONN, SOCK_STREAM, IPPROTO_SCTP, sctp_event, nullptr, 0, &link);
        if (link.sctp == nullptr) {
            down(link, "there is no SCTP socket");
            return;
        }
        auto* s = link.sctp;
        bool good = usrsctp_set_non_blocking(s, 1) == 0;
        const auto set = [&](int level, int option, const auto& value) {
            good = usrsctp_setsockopt(s, level, option, &value, sizeof value) == 0 && good;
        };
        const int on = 1;
        set(SOL_SOCKET, SO_LINGER, linger{.l_onoff = 1, .l_linger = 0});
        set(IPPROTO_SCTP, SCTP_NODELAY, on);
        set(IPPROTO_SCTP, SCTP_RECVRCVINFO, on);
        struct sctp_event event {};
        event.se_assoc_id = SCTP_ALL_ASSOC;
        event.se_on = 1;
        event.se_type = SCTP_ASSOC_CHANGE;
        set(IPPROTO_SCTP, SCTP_EVENT, event);
        struct sctp_initmsg init {};
        init.sinit_num_ostreams = kStreams; // the SDP names any number up to 65,534
        init.sinit_max_instreams = kStreams;
        set(IPPROTO_SCTP, SCTP_INITMSG, init);
        struct sctp_paddrparams path {};
        path.spp_flags = SPP_PMTUD_DISABLE | SPP_HB_ENABLE;
        path.spp_pathmtu = kSctpMtu;
        path.spp_hbinterval = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(settings.heartbeat).count());
        path.spp_address.ss_family = AF_CONN;
        set(IPPROTO_SCTP, SCTP_PEER_ADDR_PARAMS, path);
        const int room = static_cast<int>(settings.most_octets * 2);
        set(SOL_SOCKET, SO_RCVBUF, room);
        set(SOL_SOCKET, SO_SNDBUF, room);

        struct sockaddr_conn at {};
        at.sconn_family = AF_CONN;
        at.sconn_port = htons(link.own_sctp_port);
        at.sconn_addr = &link;
        good = good && usrsctp_bind(s, reinterpret_cast<sockaddr*>(&at), sizeof at) == 0;
        at.sconn_port = htons(link.sctp_port);
        if (!good || (usrsctp_connect(s, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0 &&
                      errno != EINPROGRESS)) {
            down(link, std::string("SCTP cannot start: ") + std::strerror(errno));
        }
    }

    void flush(Link& link) {
        while (link.state == State::Up && !link.waiting.empty()) {
            const auto& message = link.waiting.front();
            struct sctp_sendv_spa how {};
            how.sendv_flags = SCTP_SEND_SNDINFO_VALID;
            how.sendv_sndinfo.snd_sid = message.stream;
            auto kind = message.kind;
            std::string_view data = message.data;
            if (data.empty()) { // RFC 8831 6.6
                data = std::string_view("\0", 1);
                kind = static_cast<std::uint32_t>(
                    kind == static_cast<std::uint32_t>(Kind::Text) ||
                            kind == static_cast<std::uint32_t>(Kind::Text_empty)
                        ? Kind::Text_empty
                        : Kind::Binary_empty);
            }
            how.sendv_sndinfo.snd_ppid = htonl(kind);
            if (const auto it = link.deliveries.find(message.stream); it != link.deliveries.end()) {
                const auto& delivery = it->second;
                if (!delivery.ordered) {
                    how.sendv_sndinfo.snd_flags |= SCTP_UNORDERED;
                }
                if (delivery.most_retries.has_value() || delivery.longest_ms.has_value()) {
                    how.sendv_flags |= SCTP_SEND_PRINFO_VALID;
                    how.sendv_prinfo.pr_policy =
                        delivery.most_retries.has_value() ? SCTP_PR_SCTP_RTX : SCTP_PR_SCTP_TTL;
                    how.sendv_prinfo.pr_value = delivery.most_retries.has_value()
                                                    ? *delivery.most_retries
                                                    : *delivery.longest_ms;
                }
            }
            if (usrsctp_sendv(link.sctp,
                              data.data(),
                              data.size(),
                              nullptr,
                              0,
                              &how,
                              sizeof how,
                              SCTP_SENDV_SPA,
                              0) < 0) {
                if (errno == EWOULDBLOCK || errno == EAGAIN) {
                    return; // later
                }
                spdlog::warn("data channel {}: a message of stream {} is lost: {}",
                             link.id,
                             message.stream,
                             std::strerror(errno));
            } else {
                link.octets += message.data.size();
            }
            link.waiting_octets -= message.data.size();
            link.waiting.pop_front();
        }
    }

    void down(Link& link, const std::string& why) {
        if (link.state == State::Down) {
            return;
        }
        link.state = State::Down;
        link.waiting.clear();
        link.waiting_octets = 0;
        spdlog::info("data channel {}: {}", link.id, why);
        if (link.callbacks.state) {
            link.callbacks.state(State::Down);
        }
    }

    void end(Link& link) {
        link.state = State::Down;
        if (link.sctp != nullptr) {
            usrsctp_close(std::exchange(link.sctp, nullptr));
        }
        if (links.erase(&link) > 0) {
            usrsctp_deregister_address(&link);
        }
        if (link.ssl != nullptr && link.sure) {
            SSL_shutdown(link.ssl.get());
        }
        boost::system::error_code ignored;
        link.socket.close(ignored);
    }

    void relay(const std::shared_ptr<Relay>& one) {
        one->socket.async_receive_from(
            boost::asio::buffer(one->packet),
            one->sender,
            [this, one](const boost::system::error_code& error, std::size_t length) {
                if (error == boost::asio::error::operation_aborted || !one->socket.is_open()) {
                    return;
                }
                const auto other = one->other.lock();
                if (!error && other != nullptr && one->peer == one->sender &&
                    other->peer.has_value()) {
                    boost::system::error_code ignored;
                    other->socket.send_to(
                        boost::asio::buffer(one->packet.data(), length), *other->peer, 0, ignored);
                    one->octets += length;
                }
                relay(one);
            });
    }

    static bool bind(udp::socket& socket, const Address& own) {
        boost::system::error_code error;
        const auto ip = boost::asio::ip::make_address_v4(own.ip, error);
        if (!error) {
            socket.open(udp::v4(), error);
        }
        if (!error) {
            socket.bind({ip, own.port}, error);
        }
        return !error;
    }

    const Settings settings;
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context;
    boost::asio::io_context ioc;
    boost::asio::steady_timer timer;
    Clock::time_point last_tick;
    std::map<Id, std::shared_ptr<Link>> all;
    std::map<Id, std::shared_ptr<Relay>> relays;
    Id next = 1;
    std::thread thread;
};

Engine::Engine(const Certificate& certificate, Settings settings) {
    if (!one_engine.try_lock()) {
        throw std::runtime_error("there is already an engine for data channels in this process");
    }
    try {
        core_ = std::make_shared<Core>(certificate, settings);
    } catch (...) {
        one_engine.unlock();
        throw;
    }
    core_->thread = std::thread([core = core_.get()] { core->run(); });
}

Engine::~Engine() {
    core_->ioc.stop();
    core_->thread.join();
    one_engine.unlock();
}

std::optional<Engine::Id>
Engine::open(const Address& own, std::uint16_t sctp_port, Callbacks callbacks) {
    return core_->ask([&, this]() -> std::optional<Id> {
        auto link = std::make_shared<Link>(core_->ioc, std::move(callbacks));
        if (!Core::bind(link->socket, own)) {
            return std::nullopt;
        }
        link->id = core_->next++;
        link->own_sctp_port = sctp_port;
        core_->all.emplace(link->id, link);
        core_->receive(link);
        return link->id;
    });
}

void Engine::connect(Id id, Peer peer, bool active) {
    core_->ask([&, this] {
        const auto it = core_->all.find(id);
        if (it == core_->all.end() || it->second->connected) {
            return;
        }
        auto& link = *it->second;
        boost::system::error_code error;
        link.peer = {boost::asio::ip::make_address_v4(peer.at.ip, error), peer.at.port};
        link.sctp_port = peer.sctp_port;
        link.fingerprints = std::move(peer.fingerprints);
        link.ssl.reset(SSL_new(core_->context.get()));
        link.in = BIO_new(BIO_s_mem());
        auto* out = BIO_new(bio_method());
        if (error || link.ssl == nullptr || link.in == nullptr || out == nullptr) {
            core_->down(link, "the address of the other end cannot be used");
            return;
        }
        BIO_set_mem_eof_return(link.in, -1);
        BIO_set_data(out, &link);
        SSL_set_bio(link.ssl.get(), link.in, out);
        SSL_set_app_data(link.ssl.get(), core_.get());
        SSL_set_mtu(link.ssl.get(), kMtu);
        link.connected = true;
        link.since = Clock::now();
        if (active) {
            SSL_set_connect_state(link.ssl.get());
            core_->handshake(link);
        } else {
            SSL_set_accept_state(link.ssl.get());
        }
    });
}

void Engine::set_delivery(Id id, std::uint16_t stream, Delivery delivery) {
    core_->ask([&, this] {
        if (const auto it = core_->all.find(id); it != core_->all.end()) {
            it->second->deliveries[stream] = delivery;
        }
    });
}

void Engine::send(Id id, Message message) {
    boost::asio::post(core_->ioc, [core = core_.get(), id, message = std::move(message)]() mutable {
        const auto it = core->all.find(id);
        if (it == core->all.end() || it->second->state == State::Down) {
            return;
        }
        auto& link = *it->second;
        if (message.data.size() > core->settings.most_octets ||
            link.waiting_octets + message.data.size() > core->settings.most_waiting) {
            spdlog::warn("data channel {}: a message of stream {} with {} octets is dropped",
                         id,
                         message.stream,
                         message.data.size());
            return;
        }
        link.waiting_octets += message.data.size();
        link.waiting.push_back(std::move(message));
        core->flush(link);
    });
}

void Engine::close(Id id) {
    // Not at once: it may be called from a callback of the same end.
    boost::asio::post(core_->ioc, [core = core_.get(), id] {
        if (const auto it = core->all.find(id); it != core->all.end()) {
            core->end(*it->second);
            core->all.erase(it);
        } else if (const auto relay = core->relays.find(id); relay != core->relays.end()) {
            boost::system::error_code ignored;
            relay->second->socket.close(ignored);
            core->relays.erase(relay);
        }
    });
}

std::optional<Engine::Id> Engine::open_relay(const Address& own) {
    return core_->ask([&, this]() -> std::optional<Id> {
        auto relay = std::make_shared<Relay>(core_->ioc);
        if (!Core::bind(relay->socket, own)) {
            return std::nullopt;
        }
        const auto id = core_->next++;
        core_->relays.emplace(id, relay);
        core_->relay(relay);
        return id;
    });
}

void Engine::connect_relay(Id id, const Address& peer) {
    core_->ask([&, this] {
        boost::system::error_code error;
        const auto ip = boost::asio::ip::make_address_v4(peer.ip, error);
        if (const auto it = core_->relays.find(id); it != core_->relays.end() && !error) {
            it->second->peer = udp::endpoint(ip, peer.port);
        }
    });
}

void Engine::join_relays(Id one, Id other) {
    core_->ask([&, this] {
        const auto a = core_->relays.find(one);
        const auto b = core_->relays.find(other);
        if (a != core_->relays.end() && b != core_->relays.end()) {
            a->second->other = b->second;
            b->second->other = a->second;
        }
    });
}

std::size_t Engine::waiting(Id id) const {
    return core_->ask([&, this]() -> std::size_t {
        const auto it = core_->all.find(id);
        return it == core_->all.end() ? 0 : it->second->waiting_octets;
    });
}

std::uint64_t Engine::octets(Id id) const {
    return core_->ask([&, this]() -> std::uint64_t {
        if (const auto it = core_->all.find(id); it != core_->all.end()) {
            return it->second->octets;
        }
        const auto it = core_->relays.find(id);
        return it == core_->relays.end() ? 0 : it->second->octets;
    });
}

} // namespace data_channel
