#pragma once

// A phone towards the P-CSCF (TS 24.229 5.1.1, TS 33.203 7): REGISTER requests with sec-agree, and
// its protected ports as plain sockets, so a test sees which port each message uses.

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <poll.h>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/SipMessage.hxx>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "ipsec.hpp"
#include "scscf_test_ue.hpp"
#include "sec_agree.hpp"

namespace pcscf_test {

using Message = std::unique_ptr<resip::SipMessage>;

// K and OP of config/hss.json for scscf_test::kImpi.
inline aka_crypto::F2345Output usim(const resip::SipMessage& challenge) {
    const auto k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    const auto opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    const auto nonce = ims_sip::parse_aka_nonce(
        challenge.header(resip::h_WWWAuthenticates).front().param(resip::p_nonce).c_str());
    return aka_crypto::f2345(opc, k, nonce.value().rand);
}

inline pcscf::Mechanism offer(const pcscf::SaEnd& ue, const pcscf::Algorithms& algorithms) {
    return {.name = "ipsec-3gpp",
            .parameters = {{"alg", algorithms.integrity},
                           {"ealg", algorithms.encryption},
                           {"prot", "esp"},
                           {"mod", "trans"},
                           {"spi-c", std::to_string(ue.spi_client)},
                           {"spi-s", std::to_string(ue.spi_server)},
                           {"port-c", std::to_string(ue.port_client)},
                           {"port-s", std::to_string(ue.port_server)}}};
}

// Makes a REGISTER of scscf_test::Ue one that a UE sends: its address, sec-agree, its offer.
inline void dress(resip::SipMessage& m,
                  const std::string& ip,
                  std::uint16_t sent_by,
                  const pcscf::Mechanisms& client_list,
                  bool tcp = false) {
    auto& via = m.header(resip::h_Vias).front();
    via.transport() = tcp ? "TCP" : "UDP";
    via.sentHost() = resip::Data(ip);
    via.sentPort() = sent_by;
    m.remove(resip::h_Paths);
    m.header(resip::h_Requires).push_back(resip::Token("sec-agree"));
    m.header(resip::h_ProxyRequires).push_back(resip::Token("sec-agree"));
    for (const auto& mechanism : client_list) {
        m.header(resip::h_SecurityClients).push_back(pcscf::to_token(mechanism));
    }
}

inline Message parse(const std::string& bytes) {
    return Message(resip::SipMessage::make(resip::Data(bytes), true));
}

struct Received {
    Message message;
    std::uint16_t from_port = 0;
};

class Socket {
public:
    Socket(const std::string& ip, std::uint16_t port, bool tcp)
        : fd_(::socket(AF_INET, (tcp ? SOCK_STREAM : SOCK_DGRAM) | SOCK_CLOEXEC, 0)), tcp_(tcp) {
        const int on = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        const auto own = address(ip, port);
        if (::bind(fd_, reinterpret_cast<const sockaddr*>(&own), sizeof own) != 0) {
            throw std::runtime_error("the test phone cannot use port " + std::to_string(port));
        }
    }
    ~Socket() { ::close(fd_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    // TCP: waits for the P-CSCF's connection to this port.
    void listen() const { ::listen(fd_, 4); }
    std::unique_ptr<Socket> accept(std::chrono::milliseconds wait) const {
        pollfd ready{.fd = fd_, .events = POLLIN, .revents = 0};
        const int fd = ::poll(&ready, 1, static_cast<int>(wait.count())) == 1
                           ? ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC)
                           : -1;
        return fd < 0 ? nullptr : std::unique_ptr<Socket>(new Socket(fd));
    }

    bool send(const std::string& bytes, const std::string& ip, std::uint16_t port) {
        const auto to = address(ip, port);
        const auto* target = reinterpret_cast<const sockaddr*>(&to);
        if (tcp_ && !connected_) {
            const timeval limit{.tv_sec = 3, .tv_usec = 0};
            ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
            if (::connect(fd_, target, sizeof to) != 0) {
                return false;
            }
            connected_ = true;
        }
        const auto sent = tcp_ ? ::send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL)
                               : ::sendto(fd_, bytes.data(), bytes.size(), 0, target, sizeof to);
        return sent == static_cast<ssize_t>(bytes.size());
    }

    std::optional<Received> receive(std::chrono::milliseconds wait) {
        pollfd ready{.fd = fd_, .events = POLLIN, .revents = 0};
        if (::poll(&ready, 1, static_cast<int>(wait.count())) != 1) {
            return std::nullopt;
        }
        std::array<char, 65536> buffer{}; // the answers here fit one segment
        sockaddr_in from{};
        socklen_t size = sizeof from;
        auto got = ::recvfrom(
            fd_, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
        if (got <= 0) {
            return std::nullopt;
        }
        if (tcp_) {
            // A message of several segments; nothing here sends two at once.
            while (::poll(&ready, 1, 50) == 1) {
                const auto more = ::recv(fd_, buffer.data() + got, buffer.size() - got, 0);
                if (more <= 0) {
                    break;
                }
                got += more;
            }
            size = sizeof from;
            ::getpeername(fd_, reinterpret_cast<sockaddr*>(&from), &size);
        }
        return Received{.message = parse({buffer.data(), static_cast<std::size_t>(got)}),
                        .from_port = ntohs(from.sin_port)};
    }

private:
    explicit Socket(int connected) : fd_(connected), tcp_(true), connected_(true) {}
    static sockaddr_in address(const std::string& ip, std::uint16_t port) {
        sockaddr_in out{};
        out.sin_family = AF_INET;
        out.sin_port = htons(port);
        ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr);
        return out;
    }
    int fd_;
    bool tcp_;
    bool connected_ = false;
};

inline std::string encoded(const resip::SipMessage& message) {
    const auto data = resip::Data::from(message);
    return {data.data(), data.size()};
}

} // namespace pcscf_test
