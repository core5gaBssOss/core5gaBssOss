#include "mbs.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <set>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/gtpu.hpp"
#include "pfcp_core/session_ies.hpp"
#include "sdf_classifier.hpp"

namespace upf::mbs {

namespace {

using pfcp_core::IeType;
namespace n4mb = pfcp_core::mbs;

constexpr std::size_t kLongestPacket = 65536;
constexpr int kPacketsInARow = 64; // of one session, then it is the turn of the next

void put(std::vector<std::uint8_t>& out, IeType type, const std::vector<std::uint8_t>& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}
const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}
std::vector<std::uint8_t> refusal(pfcp_core::Cause cause) {
    std::vector<std::uint8_t> out;
    put(out, IeType::Cause, pfcp_core::encode_cause(cause));
    return out;
}
sockaddr_in socket_address(const n4mb::Ipv4& address, std::uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    std::memcpy(&out.sin_addr, address.data(), address.size());
    return out;
}
bool bind_to(int socket, const sockaddr_in& address) {
    return ::bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
}
std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

} // namespace

bool is_mbs_session(const std::vector<std::uint8_t>& ies) {
    const auto read = pfcp_core::decode_ies(ies);
    return read.has_value() && find(*read, IeType::MbsSessionN4mbControlInformation) != nullptr;
}

Sessions::Session::~Session() {
    if (socket >= 0) {
        ::close(socket);
    }
}

Sessions::Sessions(Settings settings) : settings_(settings) {
    if (settings_.most == 0) {
        return;
    }
    out_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    wake_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (out_ < 0 || wake_ < 0 || !bind_to(out_, socket_address(settings_.bind, 0))) {
        spdlog::error("upf: the sockets for multicast and broadcast sessions: {}",
                      std::strerror(errno));
        return;
    }
    thread_ = std::thread([this] { run(); });
}

Sessions::~Sessions() {
    ends_ = true;
    wake();
    if (thread_.joinable()) {
        thread_.join();
    }
    for (const int socket : {out_, wake_}) {
        if (socket >= 0) {
            ::close(socket);
        }
    }
}

void Sessions::wake() const {
    const std::uint64_t one = 1;
    if (wake_ >= 0 && ::write(wake_, &one, sizeof one) < 0) {
        spdlog::debug("upf: waking the broadcast thread: {}", std::strerror(errno));
    }
}

bool Sessions::owns(std::uint64_t seid) const {
    const std::lock_guard lock(mutex_);
    return sessions_.contains(seid);
}

bool Sessions::open(Session& session, const n4mb::Control& control, std::uint16_t wanted_port) {
    if (control.join) {
        // The whole packets of the group: a raw socket bound to its address gets no others.
        const auto& ssm = *control.session.ssm;
        session.socket = ::socket(AF_INET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);
        ip_mreq_source group{};
        std::memcpy(&group.imr_multiaddr, ssm.destination.data(), 4);
        std::memcpy(&group.imr_sourceaddr, ssm.source.data(), 4);
        std::memcpy(&group.imr_interface, settings_.bind.data(), 4);
        if (session.socket < 0 || !bind_to(session.socket, socket_address(ssm.destination, 0)) ||
            ::setsockopt(
                session.socket, IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP, &group, sizeof group) != 0) {
            spdlog::warn("upf: cannot join the multicast group of a session: {}",
                         std::strerror(errno));
            return false;
        }
        session.group = ssm;
    } else {
        session.socket = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (session.socket < 0) {
            return false;
        }
        std::set<std::uint16_t> used;
        for (const auto& [seid, other] : sessions_) {
            used.insert(other->port);
        }
        const auto first = wanted_port != 0 ? wanted_port : settings_.first_port;
        const auto tries = wanted_port != 0 ? 1 : settings_.most;
        for (std::size_t i = 0; i < tries && first + i <= 65535; ++i) {
            const auto port = static_cast<std::uint16_t>(first + i);
            if (!used.contains(port) &&
                bind_to(session.socket, socket_address(settings_.bind, port))) {
                session.port = port;
                break;
            }
        }
        if (session.port == 0) {
            return false;
        }
    }
    if (settings_.receive_buffer_octets > 0) {
        (void)::setsockopt(session.socket,
                           SOL_SOCKET,
                           SO_RCVBUF,
                           &settings_.receive_buffer_octets,
                           sizeof settings_.receive_buffer_octets);
    }
    return true;
}

bool Sessions::apply(Session& session, const std::vector<pfcp_core::Ie>& ies) const {
    for (const auto type : {IeType::CreateUrr, IeType::UpdateUrr}) {
        for (const auto* ie : sdf::find_all(ies, type)) {
            const auto urr = sdf::parse_urr_limits(ie->value);
            if (!urr.has_value()) {
                return false;
            }
            session.urrs.try_emplace(urr->urr_id);
        }
    }
    for (const auto type : {IeType::CreateQer, IeType::UpdateQer}) {
        for (const auto* ie : sdf::find_all(ies, type)) {
            const auto qer = sdf::parse_qer(ie->value);
            const auto inside = pfcp_core::decode_ies(ie->value);
            if (!qer.has_value() || !inside.has_value()) {
                return false;
            }
            auto& kept = session.qers[qer->qer_id];
            kept.qfi = qer->qfi.value_or(kept.qfi);
            if (qer->gate.has_value()) {
                kept.closed = qer->gate->dl_closed;
            }
            if (const auto* control = find(*inside, IeType::QerControlIndications)) {
                kept.numbered = n4mb::inserts_sequence_numbers(control->value);
            }
            if (qer->mbr.has_value()) {
                session.rates.update(qer->qer_id, 0, qer->mbr->dl_kbps);
            }
        }
    }
    for (const auto type : {IeType::CreateFar, IeType::UpdateFar}) {
        for (const auto* ie : sdf::find_all(ies, type)) {
            const auto inside = pfcp_core::decode_ies(ie->value);
            const auto* id_ie = inside.has_value() ? find(*inside, IeType::FarId) : nullptr;
            const auto id =
                id_ie != nullptr ? pfcp_core::decode_far_id(id_ie->value) : std::nullopt;
            if (!id.has_value() || (type == IeType::UpdateFar && !session.fars.contains(*id))) {
                return false;
            }
            auto& far = session.fars[*id];
            if (const auto* action = find(*inside, IeType::ApplyAction)) {
                far.sends = n4mb::is_apply_action_unicast(action->value);
            }
            for (const auto* one : sdf::find_all(*inside, IeType::RemoveMbsUnicastParameters)) {
                if (const auto station = n4mb::decode_remove_station(one->value)) {
                    far.stations.erase(*station);
                }
            }
            for (const auto* one : sdf::find_all(*inside, IeType::AddMbsUnicastParameters)) {
                const auto station = n4mb::decode_station(one->value);
                if (!station.has_value() || (!far.stations.contains(station->id) &&
                                             far.stations.size() >= settings_.most_stations)) {
                    return false;
                }
                far.stations[station->id] = *station;
            }
        }
    }
    for (const auto* ie : sdf::find_all(ies, IeType::RemovePdr)) {
        const auto inside = pfcp_core::decode_ies(ie->value);
        const auto* id_ie = inside.has_value() ? find(*inside, IeType::PdrId) : nullptr;
        if (const auto id =
                id_ie != nullptr ? pfcp_core::decode_pdr_id(id_ie->value) : std::nullopt) {
            session.pdrs.erase(*id);
        }
    }
    for (const auto* ie : sdf::find_all(ies, IeType::RemoveQer)) {
        const auto inside = pfcp_core::decode_ies(ie->value);
        const auto* id_ie = inside.has_value() ? find(*inside, IeType::QerId) : nullptr;
        if (const auto id =
                id_ie != nullptr ? pfcp_core::decode_qer_id(id_ie->value) : std::nullopt) {
            session.qers.erase(*id);
            session.rates.remove(*id);
        }
    }
    for (const auto* ie : sdf::find_all(ies, IeType::CreatePdr)) {
        const auto read = sdf::parse_create_pdr(ie->value);
        const auto inside = pfcp_core::decode_ies(ie->value);
        if (!read.has_value() || !inside.has_value() || !read->far_id.has_value() ||
            !session.fars.contains(*read->far_id) ||
            (read->qer_id.has_value() && !session.qers.contains(*read->qer_id))) {
            return false;
        }
        Pdr pdr;
        pdr.precedence = read->precedence;
        pdr.far = *read->far_id;
        pdr.qer = read->qer_id;
        for (const auto& text : read->flow_descriptions) {
            const auto filter = pfcp_core::parse_ip_filter_rule(text);
            if (!filter.has_value()) {
                spdlog::warn("upf: the filter '{}' of a broadcast cannot be read", text);
                return false;
            }
            pdr.filters.push_back(*filter);
        }
        for (const auto* one : sdf::find_all(*inside, IeType::UrrId)) {
            const auto id = pfcp_core::decode_urr_id(one->value);
            if (!id.has_value() || !session.urrs.contains(*id)) {
                return false;
            }
            pdr.urrs.push_back(*id);
        }
        session.pdrs[read->pdr_id] = std::move(pdr);
    }
    return true;
}

Sessions::Answer Sessions::establish(std::uint64_t seid, const std::vector<std::uint8_t>& bytes) {
    const auto ies = pfcp_core::decode_ies(bytes);
    const auto* control_ie =
        ies.has_value() ? find(*ies, IeType::MbsSessionN4mbControlInformation) : nullptr;
    const auto control =
        control_ie != nullptr ? n4mb::decode_control(control_ie->value) : std::nullopt;
    if (!control.has_value() || (control->join && !control->session.ssm.has_value())) {
        return {.ies = refusal(pfcp_core::Cause::MandatoryIeMissing)};
    }
    // "the MB-UPF shall assign a single ingress tunnel address, regardless of the number of MBS
    // QoS flows" (5.34.2.2).
    std::optional<n4mb::LocalIngressTunnel> tunnel;
    for (const auto* ie : sdf::find_all(*ies, IeType::CreatePdr)) {
        const auto pdr = pfcp_core::decode_ies(ie->value);
        const auto* pdi_ie = pdr.has_value() ? find(*pdr, IeType::Pdi) : nullptr;
        const auto pdi = pdi_ie != nullptr ? pfcp_core::decode_ies(pdi_ie->value) : std::nullopt;
        const auto* wanted = pdi.has_value() ? find(*pdi, IeType::LocalIngressTunnel) : nullptr;
        if (wanted != nullptr && !tunnel.has_value()) {
            tunnel = n4mb::decode_local_ingress_tunnel(wanted->value);
        }
    }
    if (!tunnel.has_value() && !control->join) {
        return {.ies = refusal(pfcp_core::Cause::MandatoryIeMissing)};
    }

    auto session = std::make_shared<Session>();
    Answer answer;
    {
        const std::lock_guard lock(mutex_);
        if (!thread_.joinable() || sessions_.size() >= settings_.most) {
            return {.ies = refusal(pfcp_core::Cause::NoResourcesAvailable)};
        }
        if (!apply(*session, *ies) || session->pdrs.empty()) {
            return {.ies = refusal(pfcp_core::Cause::RequestRejected)};
        }
        const bool again = tunnel.has_value() && !tunnel->choose;
        if ((again && tunnel->address != settings_.advertised) ||
            !open(*session, *control, again ? tunnel->port : std::uint16_t{0})) {
            return {.ies = refusal(control->restore ? pfcp_core::Cause::RestorationFailure
                                                    : pfcp_core::Cause::NoResourcesAvailable)};
        }
        put(answer.ies, IeType::Cause, pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
        if (!control->join) {
            for (const auto& [id, pdr] : session->pdrs) {
                std::vector<std::uint8_t> created;
                put(created, IeType::PdrId, pfcp_core::encode_pdr_id(id));
                put(created,
                    IeType::LocalIngressTunnel,
                    n4mb::encode(n4mb::LocalIngressTunnel{.port = session->port,
                                                          .address = settings_.advertised}));
                put(answer.ies, IeType::CreatedPdr, created);
            }
        }
        spdlog::info("upf: broadcast session {:#x}: {} flows, ingress port {}",
                     seid,
                     session->pdrs.size(),
                     session->port);
        sessions_[seid] = std::move(session);
    }
    wake();
    answer.accepted = true;
    return answer;
}

Sessions::Answer Sessions::modify(std::uint64_t seid, const std::vector<std::uint8_t>& bytes) {
    const auto ies = pfcp_core::decode_ies(bytes);
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(seid);
    if (it == sessions_.end()) {
        return {.ies = refusal(pfcp_core::Cause::SessionContextNotFound)};
    }
    if (!ies.has_value() || !apply(*it->second, *ies)) {
        return {.ies = refusal(pfcp_core::Cause::RequestRejected)};
    }
    Answer answer{.accepted = true, .ies = refusal(pfcp_core::Cause::RequestAccepted)};
    for (const auto* ie : sdf::find_all(*ies, IeType::QueryUrr)) {
        const auto inside = pfcp_core::decode_ies(ie->value);
        const auto* id_ie = inside.has_value() ? find(*inside, IeType::UrrId) : nullptr;
        const auto id = id_ie != nullptr ? pfcp_core::decode_urr_id(id_ie->value) : std::nullopt;
        if (id.has_value() && it->second->urrs.contains(*id)) {
            // 8.2.41: IMMER, immediate report, is bit 8 of octet 5.
            put(answer.ies,
                IeType::UsageReportSessionModification,
                usage(*id, it->second->urrs.at(*id), {0x80, 0}));
        }
    }
    return answer;
}

Sessions::Answer Sessions::remove(std::uint64_t seid) {
    Answer answer;
    {
        const std::lock_guard lock(mutex_);
        const auto it = sessions_.find(seid);
        if (it == sessions_.end()) {
            return {.ies = refusal(pfcp_core::Cause::SessionContextNotFound)};
        }
        answer = {.accepted = true, .ies = refusal(pfcp_core::Cause::RequestAccepted)};
        for (auto& [id, urr] : it->second->urrs) {
            put(answer.ies,
                IeType::UsageReportSessionDeletion,
                usage(id, urr, pfcp_core::encode_usage_report_trigger_termr()));
        }
        it->second->removed = true;
        sessions_.erase(it);
    }
    wake();
    return answer;
}

std::vector<std::uint8_t>
Sessions::usage(std::uint32_t id, Urr& urr, const std::vector<std::uint8_t>& trigger) {
    std::vector<std::uint8_t> out;
    put(out, IeType::UrrId, pfcp_core::encode_urr_id(id));
    put(out, IeType::UrSeqn, pfcp_core::encode_ur_seqn(urr.reports++));
    put(out, IeType::UsageReportTrigger, trigger);
    // 5.2.2.2: since the last report.
    const auto octets = std::exchange(urr.octets, 0);
    put(out, IeType::VolumeMeasurement, pfcp_core::encode_volume_measurement(octets, 0, octets));
    return out;
}

Sessions::Counts Sessions::counts() const {
    const std::lock_guard lock(mutex_);
    return counts_;
}

std::size_t Sessions::size() const {
    const std::lock_guard lock(mutex_);
    return sessions_.size();
}

// With the lock.
void Sessions::forward(Session& session, std::span<const std::uint8_t> packet) {
    ++counts_.packets_in;
    counts_.octets_in += packet.size();
    const auto tuple = sdf::five_tuple(packet);
    const Pdr* rule = nullptr;
    if (tuple.has_value()) {
        for (const auto& [id, pdr] : session.pdrs) {
            const bool fits =
                pdr.filters.empty() || std::ranges::any_of(pdr.filters, [&](const auto& filter) {
                    return pfcp_core::matches_downlink(filter, *tuple, {});
                });
            if (fits && (rule == nullptr || pdr.precedence < rule->precedence)) {
                rule = &pdr;
            }
        }
    }
    const auto far = rule != nullptr ? session.fars.find(rule->far) : session.fars.end();
    if (far == session.fars.end() || !far->second.sends || far->second.stations.empty()) {
        ++counts_.dropped;
        return;
    }
    std::uint8_t qfi = 0;
    std::optional<std::uint32_t> number;
    if (rule->qer.has_value()) {
        const auto found = session.qers.find(*rule->qer);
        if (found == session.qers.end() || found->second.closed ||
            !session.rates.allow(
                *rule->qer, RateLimiter::Direction::Downlink, packet.size(), now_ns())) {
            ++counts_.dropped;
            return;
        }
        qfi = found->second.qfi;
        if (found->second.numbered) {
            number = found->second.next_number++;
        }
    }
    const auto& stations = far->second.stations;
    const auto header = n4mb::gpdu_header(0, qfi, number, packet.size());
    std::vector<std::vector<std::uint8_t>> headers(stations.size(), header);
    std::vector<sockaddr_in> to(stations.size());
    std::vector<std::array<iovec, 2>> parts(stations.size());
    std::vector<mmsghdr> messages(stations.size());
    std::size_t i = 0;
    for (const auto& [id, station] : stations) {
        for (std::size_t octet = 0; octet < 4; ++octet) {
            headers[i][4 + octet] = static_cast<std::uint8_t>(station.teid >> (24U - 8U * octet));
        }
        to[i] = socket_address(station.address, pfcp_core::gtpu::kPort);
        parts[i] = {iovec{headers[i].data(), headers[i].size()},
                    iovec{const_cast<std::uint8_t*>(packet.data()), packet.size()}};
        messages[i].msg_hdr.msg_name = &to[i];
        messages[i].msg_hdr.msg_namelen = sizeof to[i];
        messages[i].msg_hdr.msg_iov = parts[i].data();
        messages[i].msg_hdr.msg_iovlen = parts[i].size();
        ++i;
    }
    std::size_t done = 0;
    std::size_t sent = 0;
    while (done < messages.size()) {
        const int n = ::sendmmsg(
            out_, messages.data() + done, static_cast<unsigned>(messages.size() - done), 0);
        if (n > 0) {
            done += static_cast<std::size_t>(n);
            sent += static_cast<std::size_t>(n);
        } else if (errno != EINTR) {
            ++done; // this station cannot be reached now; the others can
        }
    }
    counts_.packets_out += sent;
    counts_.octets_out += sent * packet.size();
    // 5.34.2.5: what "is transmitted downstreams towards at least one NG-RAN", once.
    if (sent > 0) {
        for (const auto id : rule->urrs) {
            session.urrs.at(id).octets += packet.size();
        }
    }
}

void Sessions::run() {
    std::vector<std::uint8_t> buffer(kLongestPacket);
    while (!ends_) {
        std::vector<std::shared_ptr<Session>> now;
        {
            const std::lock_guard lock(mutex_);
            for (const auto& [seid, session] : sessions_) {
                now.push_back(session);
            }
        }
        std::vector<pollfd> wait{{.fd = wake_, .events = POLLIN, .revents = 0}};
        for (const auto& session : now) {
            wait.push_back({.fd = session->socket, .events = POLLIN, .revents = 0});
        }
        // Until the sessions are others.
        while (!ends_ && (wait[0].revents & POLLIN) == 0) {
            if (::poll(wait.data(), wait.size(), -1) < 0) {
                if (errno != EINTR) {
                    spdlog::error("upf: waiting for broadcast data: {}", std::strerror(errno));
                    return;
                }
                continue;
            }
            for (std::size_t i = 0; i < now.size(); ++i) {
                if (wait[i + 1].revents == 0) {
                    continue;
                }
                auto& session = *now[i];
                for (int n = 0; n < kPacketsInARow; ++n) {
                    const auto size =
                        ::recv(session.socket, buffer.data(), buffer.size(), MSG_DONTWAIT);
                    if (size < 0) {
                        break;
                    }
                    const std::span packet(buffer.data(), static_cast<std::size_t>(size));
                    if (session.group.has_value() &&
                        (packet.size() < 20 || !std::equal(session.group->source.begin(),
                                                           session.group->source.end(),
                                                           packet.begin() + 12))) {
                        continue;
                    }
                    const std::lock_guard lock(mutex_);
                    if (session.removed) { // nobody would count it
                        break;
                    }
                    forward(session, packet);
                }
            }
        }
        std::uint64_t woken = 0;
        (void)!::read(wake_, &woken, sizeof woken);
    }
}

} // namespace upf::mbs
