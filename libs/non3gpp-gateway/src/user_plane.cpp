#include "non3gpp_gateway/user_plane.hpp"

#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <netinet/ip.h>
#include <poll.h>
#include <shared_mutex>
#include <stdexcept>
#include <stop_token>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>

#include "pfcp_core/gtpu.hpp"

namespace non3gpp {
namespace {

namespace gtpu = pfcp_core::gtpu;

constexpr std::size_t kBatch = 64, kMaxPacket = 65536 / 4, kRoom = 32;

class Socket {
public:
    Socket(int type, int protocol, std::uint32_t address, std::uint16_t port, int buffer) {
        fd_ = ::socket(AF_INET, type | SOCK_CLOEXEC, protocol);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(address);
        at.sin_port = htons(port);
        // Packets that are too long are fragmented, also when they say "don't": here the packet is
        // our own (TS 24.502 8.3.2: the inner one is fragmented, not the ESP packet).
        const int discover = IP_PMTUDISC_DONT, bytes = buffer * 1024;
        if (fd_ < 0 || ::bind(fd_, reinterpret_cast<sockaddr*>(&at), sizeof(at)) != 0 ||
            ::setsockopt(fd_, IPPROTO_IP, IP_MTU_DISCOVER, &discover, sizeof(discover)) != 0) {
            const int error = errno;
            if (fd_ >= 0) {
                ::close(fd_);
            }
            throw std::runtime_error("user plane at " + ipv4_text(address) + ": " +
                                     std::strerror(error));
        }
        if (::setsockopt(fd_, SOL_SOCKET, SO_RCVBUFFORCE, &bytes, sizeof(bytes)) != 0) {
            ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
        }
    }
    ~Socket() { ::close(fd_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int fd() const { return fd_; }

private:
    int fd_ = -1;
};

// The packets of one call to the kernel, received and sent from the same memory. In front of each
// there is room for a longer header.
class Batch {
public:
    Batch() : memory_(kBatch * (kRoom + kMaxPacket)) {}
    int receive(int fd) {
        for (std::size_t i = 0; i < kBatch; ++i) {
            io_[i] = {.iov_base = packet(i), .iov_len = kMaxPacket};
            header(in_[i], i);
        }
        return ::recvmmsg(fd, in_.data(), kBatch, MSG_DONTWAIT, nullptr);
    }
    std::uint8_t* packet(std::size_t i) { return &memory_[i * (kRoom + kMaxPacket) + kRoom]; }
    std::size_t size(std::size_t i) const { return in_[i].msg_len; }
    const sockaddr_in& from(std::size_t i) const { return address_[i]; }

    void queue(std::uint8_t* data, std::size_t size, std::uint32_t ip, std::uint16_t port) {
        out_io_[queued_] = {.iov_base = data, .iov_len = size};
        out_address_[queued_] = {};
        out_address_[queued_].sin_family = AF_INET;
        out_address_[queued_].sin_addr.s_addr = htonl(ip);
        out_address_[queued_].sin_port = htons(port);
        out_[queued_] = {};
        out_[queued_].msg_hdr.msg_name = &out_address_[queued_];
        out_[queued_].msg_hdr.msg_namelen = sizeof(sockaddr_in);
        out_[queued_].msg_hdr.msg_iov = &out_io_[queued_];
        out_[queued_].msg_hdr.msg_iovlen = 1;
        ++queued_;
    }
    // Sends what is queued; answers how many packets the kernel did not take.
    std::size_t send(int fd) {
        std::size_t at = 0, lost = 0;
        while (at < queued_) {
            const int n = ::sendmmsg(fd, &out_[at], static_cast<unsigned>(queued_ - at), 0);
            if (n > 0) {
                at += static_cast<std::size_t>(n);
            } else if (errno != EINTR) { // this one is not wanted, the next one may be
                ++at;
                ++lost;
            }
        }
        queued_ = 0;
        return lost;
    }

private:
    void header(mmsghdr& h, std::size_t i) {
        h = {};
        h.msg_hdr.msg_name = &address_[i];
        h.msg_hdr.msg_namelen = sizeof(sockaddr_in);
        h.msg_hdr.msg_iov = &io_[i];
        h.msg_hdr.msg_iovlen = 1;
    }
    std::vector<std::uint8_t> memory_;
    std::array<mmsghdr, kBatch> in_{}, out_{};
    std::array<iovec, kBatch> io_{}, out_io_{};
    std::array<sockaddr_in, kBatch> address_{}, out_address_{};
    std::size_t queued_ = 0;
};

class SocketUserPlane : public UserPlane {
public:
    SocketUserPlane(std::uint32_t n3_address,
                    const InnerNetwork& network,
                    int buffer,
                    bool gre_type,
                    UserPlaneCounters& counters)
        : counters_(counters), gre_type_(gre_type),
          n3_(SOCK_DGRAM, IPPROTO_UDP, n3_address, gtpu::kPort, buffer),
          stop_(::eventfd(0, EFD_CLOEXEC)) {
        for (std::uint8_t session = 1; session <= 15; ++session) {
            gre_[session - 1U] = std::make_unique<Socket>(
                SOCK_RAW, IPPROTO_GRE, network.user_plane(session), 0, buffer);
        }
        uplink_thread_ = std::jthread([this](const std::stop_token& s) { uplink(s); });
        downlink_thread_ = std::jthread([this](const std::stop_token& s) { downlink(s); });
    }
    ~SocketUserPlane() override {
        uplink_thread_.request_stop();
        downlink_thread_.request_stop();
        const std::uint64_t one = 1;
        [[maybe_unused]] const auto n = ::write(stop_, &one, sizeof(one));
        uplink_thread_.join();
        downlink_thread_.join();
        ::close(stop_);
    }
    SocketUserPlane(const SocketUserPlane&) = delete;
    SocketUserPlane& operator=(const SocketUserPlane&) = delete;

    void set(std::uint32_t teid, const Path& path) override {
        const std::unique_lock lock(mutex_);
        by_teid_[teid] = path;
        by_phone_[key(path.phone, path.pdu_session)] = path;
    }
    void remove(std::uint32_t teid) override {
        const std::unique_lock lock(mutex_);
        if (const auto it = by_teid_.find(teid); it != by_teid_.end()) {
            by_phone_.erase(key(it->second.phone, it->second.pdu_session));
            by_teid_.erase(it);
        }
    }

private:
    static std::uint64_t key(std::uint32_t phone, std::uint8_t session) {
        return std::uint64_t{phone} << 8 | session;
    }

    void uplink(const std::stop_token& stop) {
        Batch batch;
        std::array<pollfd, 16> fds{};
        for (std::size_t i = 0; i < 15; ++i) {
            fds[i] = {.fd = gre_[i]->fd(), .events = POLLIN, .revents = 0};
        }
        fds[15] = {.fd = stop_, .events = POLLIN, .revents = 0};
        while (!stop.stop_requested()) {
            if (::poll(fds.data(), fds.size(), -1) <= 0) {
                continue;
            }
            for (std::size_t i = 0; i < 15; ++i) {
                if (fds[i].revents == 0) {
                    continue;
                }
                const int count = batch.receive(gre_[i]->fd());
                uplink_batch(batch, count, static_cast<std::uint8_t>(i + 1));
            }
        }
    }
    void uplink_batch(Batch& batch, int count, std::uint8_t session) {
        std::uint64_t packets = 0, octets = 0, dropped = 0;
        {
            const std::shared_lock lock(mutex_);
            for (int i = 0; i < count; ++i) {
                auto* data = batch.packet(static_cast<std::size_t>(i));
                const std::size_t size = batch.size(static_cast<std::size_t>(i));
                const std::size_t head = size >= 20 ? (data[0] & 0x0FU) * 4U : size; // of IPv4
                const auto qfi =
                    head < size ? ike::eap::gre_qfi({data + head, size - head}) : std::nullopt;
                const auto it = by_phone_.find(
                    key(ntohl(batch.from(static_cast<std::size_t>(i)).sin_addr.s_addr), session));
                if (!qfi || it == by_phone_.end() || (it->second.flows >> *qfi & 1U) == 0) {
                    ++dropped;
                    continue;
                }
                auto* payload = data + head + ike::eap::kGreSize;
                const std::size_t length = size - head - ike::eap::kGreSize;
                const auto header = uplink_header(it->second.uplink.teid, *qfi, length);
                std::memcpy(payload - header.size(), header.data(), header.size());
                batch.queue(payload - header.size(),
                            length + header.size(),
                            it->second.uplink.ip,
                            gtpu::kPort);
                ++packets;
                octets += length;
            }
        }
        dropped += batch.send(n3_.fd());
        counters_.uplink_packets += packets;
        counters_.uplink_octets += octets;
        counters_.dropped += dropped;
    }

    void downlink(const std::stop_token& stop) {
        std::array<Batch, 16> batches; // one per socket that sends; the first one receives too
        std::array<pollfd, 2> fds{{{.fd = n3_.fd(), .events = POLLIN, .revents = 0},
                                   {.fd = stop_, .events = POLLIN, .revents = 0}}};
        while (!stop.stop_requested()) {
            if (::poll(fds.data(), fds.size(), -1) <= 0 || fds[0].revents == 0) {
                continue;
            }
            const int count = batches[0].receive(n3_.fd());
            std::uint64_t packets = 0, octets = 0, dropped = 0;
            {
                const std::shared_lock lock(mutex_);
                for (int i = 0; i < count; ++i) {
                    auto* data = batches[0].packet(static_cast<std::size_t>(i));
                    const std::size_t size = batches[0].size(static_cast<std::size_t>(i));
                    gtpu::Message message;
                    if (gtpu::parse({data, size}, message) != gtpu::Parse::Ok) {
                        ++dropped;
                        continue;
                    }
                    if (message.type == gtpu::kEchoRequest) {
                        const auto answer = gtpu::echo_response(message.sequence.value_or(0));
                        const auto& to = batches[0].from(static_cast<std::size_t>(i));
                        ::sendto(n3_.fd(),
                                 answer.data(),
                                 answer.size(),
                                 0,
                                 reinterpret_cast<const sockaddr*>(&to),
                                 sizeof(to));
                        continue;
                    }
                    if (message.type != gtpu::kGpdu) {
                        continue;
                    }
                    const auto it = by_teid_.find(message.teid);
                    if (it == by_teid_.end() || message.end <= message.payload_offset ||
                        !message.dl_qfi || (it->second.flows >> *message.dl_qfi & 1U) == 0) {
                        ++dropped;
                        continue;
                    }
                    // A G-PDU has 8 octets or more in front of the payload, as GRE has.
                    auto* payload = data + message.payload_offset;
                    const std::size_t length = message.end - message.payload_offset;
                    auto header = ike::eap::gre(*message.dl_qfi, message.rqi);
                    if (gre_type_) {
                        const bool ipv6 = (payload[0] >> 4) == 6;
                        header[2] = ipv6 ? 0x86 : 0x08;
                        header[3] = ipv6 ? 0xDD : 0x00;
                    }
                    std::memcpy(payload - header.size(), header.data(), header.size());
                    batches[it->second.pdu_session].queue(
                        payload - header.size(), length + header.size(), it->second.phone, 0);
                    ++packets;
                    octets += length;
                }
            }
            for (std::size_t session = 1; session <= 15; ++session) {
                dropped += batches[session].send(gre_[session - 1]->fd());
            }
            counters_.downlink_packets += packets;
            counters_.downlink_octets += octets;
            counters_.dropped += dropped;
        }
    }

    UserPlaneCounters& counters_;
    bool gre_type_;
    Socket n3_;
    std::array<std::unique_ptr<Socket>, 15> gre_;
    int stop_;
    std::shared_mutex mutex_;
    std::unordered_map<std::uint32_t, Path> by_teid_;
    std::unordered_map<std::uint64_t, Path> by_phone_;
    std::jthread uplink_thread_, downlink_thread_;
};

} // namespace

std::array<std::uint8_t, kUplinkHeader>
uplink_header(std::uint32_t teid, std::uint8_t qfi, std::size_t payload) {
    const std::size_t length = payload + kUplinkHeader - 8;
    return {0x34, // version 1, GTP, an extension header follows
            gtpu::kGpdu,
            static_cast<std::uint8_t>(length >> 8),
            static_cast<std::uint8_t>(length),
            static_cast<std::uint8_t>(teid >> 24),
            static_cast<std::uint8_t>(teid >> 16),
            static_cast<std::uint8_t>(teid >> 8),
            static_cast<std::uint8_t>(teid),
            0,
            0,
            0,
            0x85, // PDU Session Container
            1,
            0x10, // UL PDU SESSION INFORMATION, TS 38.415 5.5.2.2
            static_cast<std::uint8_t>(qfi & 0x3F),
            0};
}

std::unique_ptr<UserPlane> socket_user_plane(std::uint32_t n3_address,
                                             const InnerNetwork& network,
                                             int receive_buffer_kilobytes,
                                             bool gre_type,
                                             UserPlaneCounters& counters) {
    return std::make_unique<SocketUserPlane>(
        n3_address, network, receive_buffer_kilobytes, gre_type, counters);
}

} // namespace non3gpp
