#include "n4mb.hpp"

#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "pfcp_core/common_ies.hpp"

namespace mbsmf {

using pfcp_core::IeType;
using pfcp_core::MessageType;
using Octets = std::vector<std::uint8_t>;

namespace {

constexpr std::chrono::milliseconds kAgain{1000}; // T1 and N1 of TS 29.244 6.4
constexpr int kTries = 3;
constexpr std::uint32_t kLastNumber = 0xFFFFFF;

void put(Octets& out, IeType type, const Octets& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}
const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}
sockaddr_in socket_address(const Ipv4& address, std::uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    std::memcpy(&out.sin_addr, address.data(), address.size());
    return out;
}
// TS 29.244 8.2.25: MBSCH, octet 14 bit 1. A UPF of this core sets it when it takes the sessions.
bool takes_broadcasts(const std::vector<pfcp_core::Ie>& ies) {
    const auto* features = find(ies, IeType::UpFunctionFeatures);
    return features != nullptr && features->value.size() > 9 && (features->value[9] & 0x01U) != 0;
}
Octets message(const pfcp_core::Header& header, const Octets& ies) {
    auto out = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
    out.insert(out.end(), ies.begin(), ies.end());
    return out;
}

} // namespace

std::optional<Ipv4> ipv4_of(const std::string& text) {
    Ipv4 out{};
    return ::inet_pton(AF_INET, text.c_str(), out.data()) == 1 ? std::optional(out) : std::nullopt;
}
std::string text_of(const Ipv4& address) {
    std::array<char, INET_ADDRSTRLEN> out{};
    ::inet_ntop(AF_INET, address.data(), out.data(), out.size());
    return out.data();
}

N4mb::N4mb(Settings settings, std::function<std::vector<Ipv4>()> candidates)
    : settings_(std::move(settings)), candidates_(std::move(candidates)),
      started_(std::time(nullptr)),
      // A UPF must not take a request for one of before a restart.
      number_(static_cast<std::uint32_t>(started_ * 16) & kLastNumber) {
    const auto bind_address = ipv4_of(settings_.bind_address);
    if (!bind_address.has_value()) {
        throw std::runtime_error("pfcp_bind_address is not an IPv4 address");
    }
    socket_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const auto at = socket_address(*bind_address, settings_.bind_port);
    if (socket_ < 0 || ::bind(socket_, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0) {
        const std::string why = std::strerror(errno);
        if (socket_ >= 0) {
            ::close(socket_);
        }
        throw std::runtime_error("UDP port " + std::to_string(settings_.bind_port) + ": " + why);
    }
}

N4mb::~N4mb() {
    ::close(socket_);
}

void N4mb::answer_heartbeats(const Octets& request, const void* from) const {
    std::size_t at = 0;
    std::uint16_t length = 0;
    const auto header = pfcp_core::decode_header(request, at, length);
    if (!header.has_value() || header->message_type != MessageType::HeartbeatRequest) {
        return;
    }
    Octets ies;
    put(ies, IeType::RecoveryTimeStamp, pfcp_core::encode_recovery_time_stamp(started_));
    pfcp_core::Header answer;
    answer.message_type = MessageType::HeartbeatResponse;
    answer.sequence_number = header->sequence_number;
    const auto out = message(answer, ies);
    (void)::sendto(socket_,
                   out.data(),
                   out.size(),
                   0,
                   static_cast<const sockaddr*>(from),
                   sizeof(sockaddr_in));
}

std::optional<std::vector<pfcp_core::Ie>> N4mb::exchange(const Ipv4& to,
                                                         MessageType type,
                                                         std::optional<std::uint64_t> seid,
                                                         const Octets& ies) {
    number_ = number_ >= kLastNumber ? 1 : number_ + 1;
    pfcp_core::Header header;
    header.message_type = type;
    header.has_seid = seid.has_value();
    header.seid = seid.value_or(0);
    header.sequence_number = number_;
    const auto request = message(header, ies);
    const auto upf = socket_address(to, settings_.upf_port);
    Octets buffer(65536);
    for (int i = 0; i < kTries; ++i) {
        if (::sendto(socket_,
                     request.data(),
                     request.size(),
                     0,
                     reinterpret_cast<const sockaddr*>(&upf),
                     sizeof upf) < 0) {
            spdlog::debug("mbsmf: PFCP to {}: {}", text_of(to), std::strerror(errno));
        }
        const auto until = std::chrono::steady_clock::now() + kAgain;
        while (true) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                until - std::chrono::steady_clock::now());
            pollfd wait{.fd = socket_, .events = POLLIN, .revents = 0};
            if (left.count() <= 0 || ::poll(&wait, 1, static_cast<int>(left.count())) <= 0) {
                break;
            }
            sockaddr_in from{};
            socklen_t from_size = sizeof from;
            const auto size = ::recvfrom(socket_,
                                         buffer.data(),
                                         buffer.size(),
                                         0,
                                         reinterpret_cast<sockaddr*>(&from),
                                         &from_size);
            if (size <= 0) {
                continue;
            }
            const Octets got(buffer.begin(), buffer.begin() + size);
            std::size_t at = 0;
            std::uint16_t length = 0;
            const auto answer = pfcp_core::decode_header(got, at, length);
            if (!answer.has_value() || at + length > got.size()) {
                continue;
            }
            if (answer->sequence_number != number_ || from.sin_addr.s_addr != upf.sin_addr.s_addr ||
                static_cast<int>(answer->message_type) != static_cast<int>(type) + 1) {
                answer_heartbeats(got, &from);
                continue;
            }
            return pfcp_core::decode_ies(
                Octets(got.begin() + static_cast<std::ptrdiff_t>(at),
                       got.begin() + static_cast<std::ptrdiff_t>(at + length)));
        }
    }
    return std::nullopt;
}

std::optional<std::string> N4mb::associate(const Ipv4& with, bool keep_sessions) {
    Octets ies;
    put(ies, IeType::NodeId, pfcp_core::encode_node_id_ipv4(settings_.own));
    put(ies, IeType::RecoveryTimeStamp, pfcp_core::encode_recovery_time_stamp(started_));
    put(ies, IeType::CpFunctionFeatures, pfcp_core::encode_cp_function_features_none());
    if (keep_sessions) { // table 7.4.4.1-2: without an address in it, all sessions
        put(ies, IeType::SessionRetentionInformation, {});
    }
    const auto answer = exchange(with, MessageType::AssociationSetupRequest, std::nullopt, ies);
    if (!answer.has_value()) {
        return std::nullopt;
    }
    const auto* cause = find(*answer, IeType::Cause);
    const auto* start = find(*answer, IeType::RecoveryTimeStamp);
    const auto time =
        start != nullptr ? pfcp_core::decode_recovery_time_stamp(start->value) : std::nullopt;
    if (cause == nullptr ||
        pfcp_core::decode_cause(cause->value) != pfcp_core::Cause::RequestAccepted ||
        !time.has_value() || !takes_broadcasts(*answer)) {
        return std::nullopt;
    }
    return text_of(with) + "/" + std::to_string(*time);
}

std::optional<std::string> N4mb::association(bool check, bool keep_sessions) {
    if (upf_.has_value() && !check) {
        return start_;
    }
    if (upf_.has_value()) {
        Octets ies;
        put(ies, IeType::RecoveryTimeStamp, pfcp_core::encode_recovery_time_stamp(started_));
        const auto answer = exchange(*upf_, MessageType::HeartbeatRequest, std::nullopt, ies);
        const auto* start = answer.has_value() ? find(*answer, IeType::RecoveryTimeStamp) : nullptr;
        const auto time =
            start != nullptr ? pfcp_core::decode_recovery_time_stamp(start->value) : std::nullopt;
        if (time.has_value() && start_ == text_of(*upf_) + "/" + std::to_string(*time)) {
            return start_;
        }
        spdlog::warn("mbsmf: the MB-UPF {} {}",
                     text_of(*upf_),
                     time.has_value() ? "has started again" : "does not answer");
    }
    // The one of before first: it may still have the sessions.
    auto upfs = candidates_();
    if (upf_.has_value()) {
        upfs.insert(upfs.begin(), *std::exchange(upf_, std::nullopt));
    }
    for (const auto& upf : upfs) {
        if (auto start = associate(upf, keep_sessions)) {
            upf_ = upf;
            start_ = *std::move(start);
            spdlog::info("mbsmf: association with the MB-UPF {}", text_of(upf));
            return start_;
        }
    }
    return std::nullopt;
}

std::optional<std::vector<pfcp_core::Ie>>
N4mb::ask(MessageType type, std::uint64_t seid, const Octets& ies) {
    return upf_.has_value() ? exchange(*upf_, type, seid, ies) : std::nullopt;
}

} // namespace mbsmf
