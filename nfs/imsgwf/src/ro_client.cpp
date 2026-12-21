#include "ro_client.hpp"

#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <random>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "diameter_core/dictionary.hpp"

namespace imsgwf {
namespace {

namespace dict = diameter_core::dictionary;
using namespace std::chrono_literals;
constexpr std::size_t kHeaderLength = 20;

std::uint32_t message_length(const std::vector<std::uint8_t>& bytes) {
    return (static_cast<std::uint32_t>(bytes[1]) << 16) |
           (static_cast<std::uint32_t>(bytes[2]) << 8) | bytes[3];
}

bool send_all(int fd, const std::vector<std::uint8_t>& bytes) {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const auto n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

} // namespace

RoClient::RoClient(Config config)
    : config_(std::move(config)), next_id_(std::random_device{}()),
      thread_([this](const std::stop_token& stop) { run(stop); }) {}

RoClient::~RoClient() {
    thread_.request_stop();
    {
        const std::scoped_lock lock(mutex_);
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
        }
    }
    cv_.notify_all();
}

bool RoClient::connected() const {
    const std::scoped_lock lock(mutex_);
    return up_;
}

int RoClient::open_socket() const {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (::getaddrinfo(config_.host.c_str(), std::to_string(config_.port).c_str(), &hints, &found) !=
        0) {
        return -1;
    }
    int fd = -1;
    for (auto* a = found; a != nullptr && fd < 0; a = a->ai_next) {
        fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd >= 0 && ::connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
            ::close(fd);
            fd = -1;
        }
    }
    ::freeaddrinfo(found);
    if (fd >= 0) {
        const int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    }
    return fd;
}

bool RoClient::write(const Message& message) {
    int fd = -1;
    {
        const std::scoped_lock lock(mutex_);
        fd = fd_;
    }
    const std::scoped_lock lock(write_mutex_);
    return fd >= 0 && send_all(fd, encode(message));
}

void RoClient::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        const int fd = open_socket();
        if (fd < 0) {
            spdlog::warn(
                "imsgwf: no Diameter connection to {}:{}, retrying", config_.host, config_.port);
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, 1s, [&] { return stop.stop_requested(); });
            continue;
        }
        {
            const std::scoped_lock lock(mutex_);
            fd_ = fd;
        }
        std::uint32_t cer_id = 0;
        {
            const std::scoped_lock lock(mutex_);
            cer_id = next_id_++;
        }
        bool capabilities_done = false;
        write(capabilities_exchange(config_.self, cer_id, cer_id));
        std::vector<std::uint8_t> buffer;
        auto last_heard = std::chrono::steady_clock::now();
        bool watchdog_out = false;
        while (!stop.stop_requested()) {
            pollfd p{.fd = fd, .events = POLLIN, .revents = 0};
            const int ready = ::poll(&p, 1, 500);
            if (ready < 0) {
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (ready == 0) {
                if (!capabilities_done && now - last_heard > config_.answer_within) {
                    break; // no CEA
                }
                if (now - last_heard > config_.watchdog) {
                    if (watchdog_out) {
                        break; // RFC 3539: no DWA within Tw
                    }
                    std::uint32_t id = 0;
                    {
                        const std::scoped_lock lock(mutex_);
                        id = next_id_++;
                    }
                    watchdog_out = write(device_watchdog(config_.self, id, id));
                    last_heard = now;
                }
                continue;
            }
            std::uint8_t chunk[8192];
            const auto n = ::recv(fd, chunk, sizeof chunk, 0);
            if (n <= 0) {
                break;
            }
            buffer.insert(buffer.end(), chunk, chunk + n);
            last_heard = now;
            watchdog_out = false;
            bool broken = false;
            while (buffer.size() >= kHeaderLength) {
                const auto length = message_length(buffer);
                if (length < kHeaderLength) {
                    broken = true;
                    break;
                }
                if (buffer.size() < length) {
                    break;
                }
                const std::vector<std::uint8_t> one(buffer.begin(), buffer.begin() + length);
                buffer.erase(buffer.begin(), buffer.begin() + length);
                auto message = decode(one);
                if (!message) {
                    broken = true;
                    break;
                }
                if ((message->header.flags & diameter_core::CommandFlag::kRequest) != 0) {
                    write(answer_to(*message, config_.self));
                    continue;
                }
                if (message->header.command_code == dict::Command::kCapabilitiesExchange) {
                    if (result_code(*message) != dict::ResultCode::kDiameterSuccess) {
                        spdlog::warn("imsgwf: the CHF refused the capabilities exchange");
                        broken = true;
                        break;
                    }
                    capabilities_done = true;
                    {
                        const std::scoped_lock lock(mutex_);
                        up_ = true;
                    }
                    cv_.notify_all();
                    spdlog::info("imsgwf: Diameter connection to the CHF is up");
                    continue;
                }
                const std::scoped_lock lock(mutex_);
                if (const auto it = waiting_.find(message->header.hop_by_hop_id);
                    it != waiting_.end()) {
                    it->second = std::move(*message);
                    cv_.notify_all();
                }
            }
            if (broken) {
                break;
            }
        }
        {
            const std::scoped_lock lock(mutex_);
            up_ = false;
            ::close(fd_);
            fd_ = -1;
        }
        cv_.notify_all();
        if (!stop.stop_requested()) {
            spdlog::warn("imsgwf: Diameter connection to the CHF lost, reconnecting");
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, 1s, [&] { return stop.stop_requested(); });
        }
    }
}

std::optional<ChargingAnswer> RoClient::charge(const ChargingRequest& request) {
    const auto deadline = std::chrono::steady_clock::now() + config_.answer_within;
    std::uint32_t id = 0;
    {
        std::unique_lock lock(mutex_);
        if (!cv_.wait_until(lock, deadline, [&] { return up_; })) {
            return std::nullopt;
        }
        id = next_id_++;
        waiting_.emplace(id, std::nullopt);
    }
    if (!write(credit_control(config_.self, request, id, id))) {
        const std::scoped_lock lock(mutex_);
        waiting_.erase(id);
        return std::nullopt;
    }
    std::unique_lock lock(mutex_);
    cv_.wait_until(lock, deadline, [&] { return waiting_.at(id).has_value() || !up_; });
    auto answer = std::move(waiting_.at(id));
    waiting_.erase(id);
    lock.unlock();
    if (!answer) {
        return std::nullopt;
    }
    return charging_answer(*answer, request.rating_group);
}

} // namespace imsgwf
