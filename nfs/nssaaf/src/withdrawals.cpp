#include "withdrawals.hpp"

#include <boost/asio/post.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <memory>
#include <netdb.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace nssaaf {
namespace {

using Addresses = std::unique_ptr<addrinfo, decltype(&freeaddrinfo)>;

Addresses resolve(const std::string& host, const std::string& port, int flags) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = flags;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), port.empty() ? nullptr : port.c_str(), &hints, &found) != 0) {
        found = nullptr;
    }
    return {found, freeaddrinfo};
}

std::string address_of(const sockaddr* address, socklen_t size) {
    std::array<char, NI_MAXHOST> text{};
    if (getnameinfo(address, size, text.data(), text.size(), nullptr, 0, NI_NUMERICHOST) != 0) {
        return {};
    }
    return text.data();
}

bool has_address(const std::string& host, const std::string& address) {
    const auto found = resolve(host, "", 0);
    for (const auto* at = found.get(); at != nullptr; at = at->ai_next) {
        if (address_of(at->ai_addr, at->ai_addrlen) == address) {
            return true;
        }
    }
    return false;
}

constexpr auto kRemembered = std::chrono::minutes(5); // longer than an old one is taken for new
constexpr std::int64_t kOldestSeconds = 300;          // RFC 5176 6.3
constexpr std::size_t kMostRemembered = 10000;

} // namespace

Withdrawals::Withdrawals(const std::string& bind_address,
                         std::uint16_t port,
                         std::vector<SliceAaa> slices,
                         Withdraw withdraw)
    : slices_(std::move(slices)), withdraw_(std::move(withdraw)) {
    const auto at = resolve(bind_address, std::to_string(port), AI_PASSIVE);
    if (at != nullptr) {
        fd_ = socket(at->ai_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    }
    if (fd_ < 0 || bind(fd_, at->ai_addr, at->ai_addrlen) != 0) {
        const std::string why = at == nullptr ? "not an address" : std::strerror(errno);
        if (fd_ >= 0) {
            close(fd_);
        }
        throw std::runtime_error("RADIUS on " + bind_address + ":" + std::to_string(port) + ": " +
                                 why);
    }
    listener_ = std::jthread([this](const std::stop_token& stop) { listen(stop); });
}

Withdrawals::~Withdrawals() {
    listener_.request_stop();
    listener_.join();
    workers_.join();
    close(fd_);
}

void Withdrawals::listen(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        pollfd waiting{.fd = fd_, .events = POLLIN, .revents = 0};
        if (poll(&waiting, 1, 200) <= 0) {
            continue;
        }
        std::array<std::uint8_t, 4096> buffer{};
        sockaddr_storage from{};
        socklen_t from_size = sizeof(from);
        const auto size = recvfrom(
            fd_, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&from), &from_size);
        if (size <= 0) {
            continue;
        }
        const auto sender = address_of(reinterpret_cast<const sockaddr*>(&from), from_size);
        auto taken = known(sender, radius::View(buffer.data(), static_cast<std::size_t>(size)));
        if (!taken.has_value()) {
            spdlog::warn("nssaaf: a RADIUS message from {} that is not a Disconnect-Request of an "
                         "AAA server known here, ignored",
                         sender);
            continue;
        }
        const auto send = [this, from, from_size](const radius::Bytes& answer) {
            sendto(fd_,
                   answer.data(),
                   answer.size(),
                   0,
                   reinterpret_cast<const sockaddr*>(&from),
                   from_size);
        };
        const auto now = std::chrono::steady_clock::now();
        const auto key = sender + std::string(taken->request.authenticator.begin(),
                                              taken->request.authenticator.end());
        {
            const std::lock_guard lock(mutex_);
            if (const auto it = seen_.find(key); it != seen_.end()) { // RFC 5176 2.3: sent again
                if (!it->second.answer.empty()) {
                    send(it->second.answer);
                }
                continue;
            }
            std::erase_if(seen_, [&](const auto& s) { return now - s.second.at > kRemembered; });
            if (seen_.size() >= kMostRemembered) {
                continue; // it comes again
            }
            seen_[key] = {.at = now, .answer = {}};
        }
        boost::asio::post(workers_, [this, send, key, request = std::move(*taken)] {
            auto error = std::optional<std::uint32_t>(kResourcesUnavailable);
            try {
                error = answer(request);
            } catch (const std::exception& e) {
                spdlog::error("nssaaf: withdrawal: {}", e.what());
            }
            const auto reply = radius::disconnect_answer(request.request, error, request.secret);
            {
                const std::lock_guard lock(mutex_);
                seen_[key].answer = reply;
            }
            send(reply);
        });
    }
}

std::optional<Withdrawals::Known> Withdrawals::known(const std::string& sender,
                                                     radius::View datagram) const {
    std::optional<Known> out;
    for (const auto& slice : slices_) {
        for (const auto& server : slice.servers) {
            if (!has_address(server.host, sender)) {
                continue;
            }
            if (auto request = radius::parse_disconnect_request(datagram, server.secret)) {
                if (!out.has_value()) {
                    out = Known{
                        .request = std::move(*request), .secret = server.secret, .slices = {}};
                }
                if (std::ranges::find(out->slices, slice.slice) == out->slices.end()) {
                    out->slices.push_back(slice.slice);
                }
            }
        }
    }
    if (out.has_value() && out->request.event_timestamp.has_value()) {
        const std::int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count();
        if (std::abs(now - static_cast<std::int64_t>(*out->request.event_timestamp)) >
            kOldestSeconds) {
            return std::nullopt;
        }
    }
    return out;
}

std::optional<std::uint32_t> Withdrawals::answer(const Known& known) const {
    const auto& request = known.request;
    const auto gpsi = !request.external_identifier.empty() ? "extid-" + request.external_identifier
                      : request.calling_station.empty()    ? std::string{}
                                                           : "msisdn-" + request.calling_station;
    // The table of TS 29.561 16.3 has the slice in the Access-Request only. Without it here, it is
    // the one slice of the server.
    if (gpsi.empty() || (!request.slice.has_value() && known.slices.size() != 1)) {
        return kMissingAttribute;
    }
    const auto slice = request.slice.value_or(known.slices.front());
    if (std::ranges::find(known.slices, slice) == known.slices.end()) {
        return kAdministrativelyProhibited;
    }
    return withdraw_(gpsi, slice);
}

} // namespace nssaaf
