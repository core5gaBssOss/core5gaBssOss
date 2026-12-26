#include "aaa_client.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <memory>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ike_core/crypto.hpp"

namespace nssaaf {
namespace {

class Socket {
public:
    explicit Socket(const AaaServer& server) {
        addrinfo hints{};
        hints.ai_socktype = SOCK_DGRAM;
        addrinfo* found = nullptr;
        if (const int error = getaddrinfo(
                server.host.c_str(), std::to_string(server.port).c_str(), &hints, &found);
            error != 0) {
            spdlog::error("nssaaf: AAA server {}: {}", server.host, gai_strerror(error));
            return;
        }
        const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(found, freeaddrinfo);
        for (const auto* at = found; at != nullptr && fd_ < 0; at = at->ai_next) {
            fd_ = socket(at->ai_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
            if (fd_ >= 0 && connect(fd_, at->ai_addr, at->ai_addrlen) != 0) {
                close(fd_);
                fd_ = -1;
            }
        }
    }
    ~Socket() {
        if (fd_ >= 0) {
            close(fd_);
        }
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int fd() const { return fd_; }

private:
    int fd_ = -1;
};

} // namespace

tl::expected<radius::Received, AaaFailure>
ask_aaa(const AaaServer& server, radius::AccessRequest request, const AaaTimes& times) {
    const Socket socket(server);
    if (socket.fd() < 0) {
        return tl::make_unexpected(AaaFailure::Unreachable);
    }
    request.identifier = ike::random(1).front();
    std::array<std::uint8_t, 16> authenticator{};
    // Sent again as it is (RFC 2865 2.5).
    const auto datagram = radius::access_request(request, server.secret, authenticator);
    bool refused = false;
    for (int attempt = 0; attempt < times.attempts; ++attempt) {
        const auto until = std::chrono::steady_clock::now() + times.answer;
        refused = send(socket.fd(), datagram.data(), datagram.size(), 0) < 0;
        while (true) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                until - std::chrono::steady_clock::now());
            pollfd waiting{.fd = socket.fd(), .events = POLLIN, .revents = 0};
            if (left.count() <= 0 || poll(&waiting, 1, static_cast<int>(left.count())) <= 0) {
                break;
            }
            std::array<std::uint8_t, 4096> buffer{};
            const auto size = recv(socket.fd(), buffer.data(), buffer.size(), 0);
            if (size < 0) { // ICMP: nobody has that port
                refused = errno == ECONNREFUSED;
                continue;
            }
            const radius::View got(buffer.data(), static_cast<std::size_t>(size));
            if (got.size() < 2 || got[1] != request.identifier) {
                continue;
            }
            if (auto answer = radius::parse_answer(got, authenticator, server.secret)) {
                return std::move(*answer);
            }
            spdlog::warn("nssaaf: an answer from AAA server {} that its secret did not make",
                         server.host);
        }
    }
    return tl::make_unexpected(refused ? AaaFailure::Unreachable : AaaFailure::NoAnswer);
}

} // namespace nssaaf
