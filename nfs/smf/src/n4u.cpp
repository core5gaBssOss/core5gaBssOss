#include "n4u.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <random>
#include <stdexcept>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include "downlink_rule.hpp"
#include "pfcp_core/gtpu.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

namespace smf::n4u {

namespace {

using pfcp_core::IeType;
using Bytes = std::vector<std::uint8_t>;

constexpr int kInitialAdvertisements = 3;           // RFC 4861 10
constexpr std::uint64_t kInitialIntervalMs = 16000; // MAX_INITIAL_RTR_ADVERT_INTERVAL
constexpr std::uint64_t kMinBetweenMs = 3000;       // MIN_DELAY_BETWEEN_RAS

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::uint32_t random_up_to(std::uint32_t limit) {
    static thread_local std::mt19937 generator{std::random_device{}()};
    return std::uniform_int_distribution<std::uint32_t>(0, limit)(generator);
}

} // namespace

void append_from_ue_rules(Bytes& ies, const Tunnel& smf) {
    constexpr std::uint32_t kPrecedence = 1; // before every rule of the session's traffic
    Bytes pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
    put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4(pcc::kChooseId));
    // Written as for downlink: the UE's destination is the "from" (TS 29.244 5.2.1A.2A).
    for (const char* flow :
         {"permit out 58 from ff02::/16 to any", "permit out 58 from fe80::/10 to any"}) {
        pfcp_core::SdfFilter filter;
        filter.flow_description = flow;
        put(pdi, IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
    }
    Bytes pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(kFromUePdrId));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(kPrecedence));
    put(pdr, IeType::Pdi, pdi);
    put(pdr, IeType::FarId, pfcp_core::encode_far_id(kToSmfFarId));

    Bytes parameters;
    put(parameters,
        IeType::DestinationInterface,
        pfcp_core::encode_destination_interface(pfcp_core::InterfaceValue::CpFunction));
    put(parameters,
        IeType::OuterHeaderCreation,
        pfcp_core::encode_outer_header_creation_gtpu_ipv4(smf.teid, smf.ipv4));
    Bytes far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(kToSmfFarId));
    put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
    put(far, IeType::ForwardingParameters, parameters);

    put(ies, IeType::CreatePdr, pdr);
    put(ies, IeType::CreateFar, far);
}

void append_to_ue_rule(Bytes& ies) {
    constexpr std::uint32_t kPrecedence = 100; // the only rule of its F-TEID
    Bytes pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::CpFunction));
    put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4());
    Bytes pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(kToUePdrId));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(kPrecedence));
    put(pdr, IeType::Pdi, pdi);
    put(pdr, IeType::FarId, pfcp_core::encode_far_id(kDlFarId));
    put(pdr, IeType::QerId, pfcp_core::encode_qer_id(pcc::kSessionQerId)); // for its QFI
    put(ies, IeType::CreatePdr, pdr);
}

tl::expected<Settings, std::string> parse_settings(const nlohmann::json& smf_config) {
    Settings out;
    const auto it = smf_config.find("n4u");
    if (it == smf_config.end()) {
        return out;
    }
    try {
        out.bind_address = it->value("bind_address", out.bind_address);
        out.advertised_ipv4 = it->value("advertised_ipv4", out.advertised_ipv4);
        const auto mtu = it->value("link_mtu", std::int64_t{out.link_mtu});
        const auto interval = it->value("advertisement_interval_seconds",
                                        std::int64_t{out.advertisement_interval_seconds});
        if (mtu < 1280 || mtu > 9216) { // RFC 8200 5; TS 23.501 5.6.10.4 NOTE 2
            return tl::unexpected(std::string("n4u.link_mtu must be 1280 to 9216"));
        }
        if (interval < 4 || interval > 65535) { // RFC 4861 6.2.1, RFC 8319 4
            return tl::unexpected(
                std::string("n4u.advertisement_interval_seconds must be 4 to 65535"));
        }
        out.link_mtu = static_cast<std::uint32_t>(mtu);
        out.advertisement_interval_seconds = static_cast<std::uint32_t>(interval);
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("n4u: ") + e.what());
    }
    return out;
}

Endpoint::Endpoint(const Settings& settings, const std::array<std::uint8_t, 4>& advertised_ipv4)
    : settings_(settings), address_(advertised_ipv4), next_teid_(random_up_to(0xFFFFFFFF)) {
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(pfcp_core::gtpu::kPort);
    const std::string where = settings_.bind_address + ":" + std::to_string(pfcp_core::gtpu::kPort);
    if (inet_pton(AF_INET, settings_.bind_address.c_str(), &local.sin_addr) != 1) {
        throw std::runtime_error("n4u.bind_address '" + settings_.bind_address +
                                 "' is not an IPv4 address");
    }
    fd_ = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    wake_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (fd_ < 0 || wake_fd_ < 0 ||
        bind(fd_, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
        const std::string reason = std::strerror(errno);
        close(fd_);
        close(wake_fd_);
        throw std::runtime_error("no GTP-U socket for N4-u on " + where + ": " + reason);
    }
    thread_ = std::thread([this] { run(); });
    spdlog::info("smf: N4-u on {}, link MTU {}, a Router Advertisement every {} s",
                 where,
                 settings_.link_mtu,
                 settings_.advertisement_interval_seconds);
}

Endpoint::~Endpoint() {
    stop_ = true;
    const std::uint64_t one = 1;
    static_cast<void>(write(wake_fd_, &one, sizeof(one)));
    thread_.join();
    close(fd_);
    close(wake_fd_);
}

Tunnel Endpoint::allocate() {
    const std::lock_guard lock(mutex_);
    do {
        ++next_teid_;
    } while (next_teid_ == 0 || sessions_.contains(next_teid_));
    return {next_teid_, address_};
}

void Endpoint::start(std::uint32_t smf_teid, const Session& session) {
    {
        const std::lock_guard lock(mutex_);
        const auto [it, created] = sessions_.try_emplace(smf_teid);
        it->second.session = session;
        if (created) {
            it->second.initial_left = kInitialAdvertisements;
            advertise_locked(smf_teid, it->second, now_ms());
        }
    }
    const std::uint64_t one = 1;
    static_cast<void>(write(wake_fd_, &one, sizeof(one)));
}

void Endpoint::restore(std::uint32_t smf_teid, const Session& session) {
    const std::lock_guard lock(mutex_);
    auto& entry = sessions_[smf_teid];
    entry.session = session;
    // Not all at once.
    schedule_locked(
        smf_teid,
        entry,
        now_ms() + std::uint64_t{random_up_to(settings_.advertisement_interval_seconds)} * 1000);
}

void Endpoint::stop(std::uint32_t smf_teid) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(smf_teid);
    if (it != sessions_.end()) {
        due_.erase({it->second.due_ms, smf_teid});
        sessions_.erase(it);
    }
}

void Endpoint::schedule_locked(std::uint32_t teid, Entry& entry, std::uint64_t due_ms) {
    due_.erase({entry.due_ms, teid});
    entry.due_ms = due_ms;
    due_.insert({due_ms, teid});
}

void Endpoint::advertise_locked(std::uint32_t teid, Entry& entry, std::uint64_t now_ms) {
    constexpr std::uint32_t kLongestLifetime = 65535; // RFC 8319 4
    const auto interval = settings_.advertisement_interval_seconds;
    send(entry.session.upf,
         nd::router_advertisement(
             {entry.session.prefix,
              settings_.link_mtu,
              static_cast<std::uint16_t>(std::min(3 * interval, kLongestLifetime))}));
    entry.sent_ms = now_ms;
    if (entry.initial_left > 0) {
        --entry.initial_left;
    }
    const std::uint64_t next = std::uint64_t{interval} * 1000;
    schedule_locked(
        teid, entry, now_ms + (entry.initial_left > 0 ? std::min(next, kInitialIntervalMs) : next));
}

int Endpoint::send_due_locked(std::uint64_t now_ms) {
    constexpr std::uint64_t kLongestWait = 1000;
    while (!due_.empty() && due_.begin()->first <= now_ms) {
        const auto teid = due_.begin()->second;
        advertise_locked(teid, sessions_.at(teid), now_ms);
    }
    return static_cast<int>(due_.empty() ? kLongestWait
                                         : std::min(kLongestWait, due_.begin()->first - now_ms));
}

void Endpoint::run() {
    std::vector<std::uint8_t> buffer(65535);
    while (!stop_.load()) {
        int wait = 0;
        {
            const std::lock_guard lock(mutex_);
            wait = send_due_locked(now_ms());
        }
        std::array<pollfd, 2> fds{{{fd_, POLLIN, 0}, {wake_fd_, POLLIN, 0}}};
        if (poll(fds.data(), fds.size(), wait) <= 0) {
            continue;
        }
        if ((fds[1].revents & POLLIN) != 0) {
            std::uint64_t count = 0;
            static_cast<void>(read(wake_fd_, &count, sizeof(count)));
        }
        if ((fds[0].revents & POLLIN) == 0) {
            continue;
        }
        sockaddr_in from{};
        socklen_t from_size = sizeof(from);
        const auto n = recvfrom(
            fd_, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&from), &from_size);
        if (n > 0) {
            on_datagram(
                {buffer.data(), static_cast<std::size_t>(n)}, from.sin_addr.s_addr, from.sin_port);
        }
    }
}

void Endpoint::on_datagram(std::span<const std::uint8_t> datagram,
                           std::uint32_t from,
                           std::uint16_t port) {
    pfcp_core::gtpu::Message message;
    if (pfcp_core::gtpu::parse(datagram, message) != pfcp_core::gtpu::Parse::Ok) {
        return;
    }
    if (message.type == pfcp_core::gtpu::kEchoRequest && message.sequence.has_value()) {
        const auto answer = pfcp_core::gtpu::echo_response(*message.sequence);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = from;
        to.sin_port = port;
        sendto(fd_,
               answer.data(),
               answer.size(),
               0,
               reinterpret_cast<const sockaddr*>(&to),
               sizeof(to));
        return;
    }
    if (message.type != pfcp_core::gtpu::kGpdu) {
        return;
    }
    const auto request =
        nd::parse(datagram.subspan(message.payload_offset, message.end - message.payload_offset));
    if (!request.has_value()) {
        return;
    }
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(message.teid);
    if (it == sessions_.end()) {
        return;
    }
    auto& entry = it->second;
    if (request->request == nd::Request::NeighborSolicitation) {
        send(entry.session.upf, nd::neighbor_advertisement(request->source));
        return;
    }
    // RFC 4861 6.2.6: at once, but not more often than every 3 s to the all-nodes address.
    const auto now = now_ms();
    if (now - entry.sent_ms >= kMinBetweenMs) {
        advertise_locked(message.teid, entry, now);
    } else if (entry.due_ms > entry.sent_ms + kMinBetweenMs) {
        schedule_locked(message.teid, entry, entry.sent_ms + kMinBetweenMs);
    }
}

void Endpoint::send(const Tunnel& to, const std::vector<std::uint8_t>& packet) const {
    const auto datagram = pfcp_core::gtpu::g_pdu(to.teid, packet);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(pfcp_core::gtpu::kPort);
    std::memcpy(&address.sin_addr.s_addr, to.ipv4.data(), to.ipv4.size());
    if (sendto(fd_,
               datagram.data(),
               datagram.size(),
               0,
               reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) < 0) {
        spdlog::warn("smf: N4-u packet not sent: {}", std::strerror(errno));
    }
}

} // namespace smf::n4u
