#include "distribution.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <netinet/in.h>
#include <random>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace mbstf {

using flute::Octets;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {
constexpr std::size_t kLongestPacket = 65536;
constexpr const char* kIngestFailure = "DATA_INGEST_FAILURE";
constexpr const char* kIngestEstablished = "DATA_INGEST_SESSION_ESTABLISHED";

sockaddr_in address_of(Ipv4 ip, std::uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    std::memcpy(&out.sin_addr, ip.data(), ip.size());
    return out;
}
bool binds(int socket, Ipv4 ip, std::uint16_t port) {
    const auto at = address_of(ip, port);
    return ::bind(socket, reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0;
}
int udp_socket() {
    const int out = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (out < 0) {
        throw std::runtime_error(std::string("no socket: ") + std::strerror(errno));
    }
    const timeval wait{.tv_sec = 0, .tv_usec = 200'000}; // so that it hears of its end
    ::setsockopt(out, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    const int room = 4 * 1024 * 1024;
    ::setsockopt(out, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
    return out;
}
std::uint32_t sum_of(std::span<const std::uint8_t> octets, std::uint32_t sum = 0) {
    for (std::size_t i = 0; i < octets.size(); ++i) {
        sum += static_cast<std::uint32_t>(octets[i]) << (i % 2 == 0 ? 8U : 0U);
    }
    return sum;
}
std::uint16_t checksum(std::uint32_t sum) {
    while ((sum >> 16U) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16U);
    }
    return static_cast<std::uint16_t>(~sum);
}
std::optional<Ipv4> ipv4_in(const json& address, const char* name) {
    return address.contains(name) && address.at(name).is_string()
               ? ipv4_of(address.at(name).get<std::string>())
               : std::nullopt;
}
bool is_port(const json& value) {
    return value.is_number_integer() && value.get<std::int64_t>() > 0 &&
           value.get<std::int64_t>() < 65536;
}
std::string text(const json& in, const char* name) {
    return in.contains(name) ? in.at(name).get<std::string>() : std::string{};
}
} // namespace

std::optional<Ipv4> ipv4_of(const std::string& text) {
    Ipv4 out{};
    return ::inet_pton(AF_INET, text.c_str(), out.data()) == 1 ? std::optional(out) : std::nullopt;
}

Octets ip_packet(Ipv4 from,
                 Ipv4 to,
                 std::uint16_t port,
                 std::uint16_t number,
                 std::uint8_t dscp,
                 std::span<const std::uint8_t> payload) {
    const auto udp_length = static_cast<std::uint16_t>(8 + payload.size());
    const auto total = static_cast<std::uint16_t>(20 + udp_length);
    const auto high = [](std::uint16_t v) { return static_cast<std::uint8_t>(v >> 8U); };
    const auto low = [](std::uint16_t v) { return static_cast<std::uint8_t>(v & 0xFFU); };
    Octets out{0x45,
               static_cast<std::uint8_t>(dscp << 2U),
               high(total),
               low(total),
               high(number),
               low(number),
               0,
               0,
               64,
               17, // UDP
               0,
               0};
    out.insert(out.end(), from.begin(), from.end());
    out.insert(out.end(), to.begin(), to.end());
    const auto header = checksum(sum_of(out));
    out[10] = high(header);
    out[11] = low(header);
    for (const auto v : {port, port, udp_length, std::uint16_t{0}}) {
        out.push_back(high(v));
        out.push_back(low(v));
    }
    out.insert(out.end(), payload.begin(), payload.end());
    // RFC 768: with the addresses, the protocol and the length; 0 is sent as all ones.
    auto sum = sum_of(std::span(out).subspan(12, 8), 17U + udp_length);
    sum = sum_of(std::span(out).subspan(20), sum);
    auto udp = checksum(sum);
    udp = udp == 0 ? std::uint16_t{0xFFFF} : udp;
    out[26] = high(udp);
    out[27] = low(udp);
    return out;
}

std::optional<double> bits_per_second(const std::string& rate) {
    static const std::map<std::string, double> units{
        {"bps", 1.0}, {"Kbps", 1e3}, {"Mbps", 1e6}, {"Gbps", 1e9}, {"Tbps", 1e12}};
    const auto space = rate.find(' ');
    if (space == std::string::npos || !units.contains(rate.substr(space + 1))) {
        return std::nullopt;
    }
    try {
        std::size_t used = 0;
        const auto value = std::stod(rate, &used);
        if (used != space || !std::isfinite(value) || value <= 0) {
            return std::nullopt;
        }
        return value * units.at(rate.substr(space + 1));
    } catch (const std::logic_error&) {
        return std::nullopt;
    }
}

struct Distribution::Plan {
    bool active = false;
    Ipv4 upf{};
    std::uint16_t upf_port = 0;
    double bits = 1;
    std::uint8_t dscp = 0;
    // The flow that the phones see.
    Ipv4 from{};
    Ipv4 to{};
    std::uint16_t port = 0;
    std::uint32_t tsi = 0;
    // Packets.
    bool forward_only = false;
    std::optional<Ipv4> provider; // who may send
    std::uint16_t provider_port = 0;
    // Files.
    std::string mode;
    bool push = false;
    std::vector<std::string> urls;
    std::string base_in, base_out;
};

std::optional<std::string> Distribution::check(const json& session) {
    const auto& upf = session.at("mbUpfTunAddr");
    if (!ipv4_in(upf, "ipv4Addr").has_value() || !is_port(upf.at("portNumber"))) {
        return "mbUpfTunAddr needs an IPv4 address and a port";
    }
    if (session.contains("mbmsGwTunAddr")) {
        return "this MBSTF does not send to an MBMS-GW";
    }
    if (session.contains("fecInformation")) {
        return "this MBSTF has no forward error correction";
    }
    if (!bits_per_second(session.at("mbr").get<std::string>()).has_value()) {
        return "mbr is not a bit rate";
    }
    if (const auto mark = text(session, "dscpMarking");
        !mark.empty() && (mark.size() != 4 ||
                          mark.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)) {
        return "dscpMarking is two octets in hexadecimal";
    }
    const bool packets = session.contains("pktDistributionData");
    if (packets == session.contains("objDistributionData")) {
        return "a session has either pktDistributionData or objDistributionData";
    }
    const auto flow = session.value("upTrafficFlowInfo", json());
    const auto flow_is_whole = [&] {
        return flow.is_object() && ipv4_in(flow.at("destIpAddr"), "ipv4Addr").has_value() &&
               flow.contains("srcIpAddr") &&
               ipv4_in(flow.at("srcIpAddr"), "ipv4Addr").has_value() &&
               is_port(flow.at("portNumber"));
    };
    if (packets) {
        const auto& data = session.at("pktDistributionData");
        const auto& ingest = data.at("mbStfIngestAddr");
        const auto mode = data.at("pktDistributionOperatingMode").get<std::string>();
        const bool proxy = mode == "PACKET_PROXY";
        if (!proxy && mode != "PACKET_FORWARD_ONLY") {
            return "this MBSTF does not know the mode " + mode;
        }
        if (proxy && !flow_is_whole()) {
            return "upTrafficFlowInfo needs IPv4 addresses of both sides and a port";
        }
        const auto method = text(data, "pktIngestMethod");
        if (proxy && method == "MULTICAST") {
            if (!ingest.contains("afSsm") || !is_port(ingest.at("afSsm").at("portNumber")) ||
                !ipv4_in(ingest.at("afSsm").at("ssm").at("sourceIpAddr"), "ipv4Addr") ||
                !ipv4_in(ingest.at("afSsm").at("ssm").at("destIpAddr"), "ipv4Addr")) {
                return "afSsm needs IPv4 addresses and a port";
            }
            return std::nullopt;
        }
        if (proxy && method != "UNICAST") {
            return "pktIngestMethod is MULTICAST or UNICAST";
        }
        if (!ingest.contains("afEgressTunAddr") ||
            !ipv4_in(ingest.at("afEgressTunAddr"), "ipv4Addr") ||
            !is_port(ingest.at("afEgressTunAddr").at("portNumber"))) {
            return "afEgressTunAddr needs an IPv4 address and a port";
        }
        return std::nullopt;
    }
    if (!flow_is_whole() || !flow.contains("transportSessionId") ||
        flow.at("transportSessionId").get<std::uint64_t>() > 0xFFFFFFFFULL) {
        return "upTrafficFlowInfo needs IPv4 addresses, a port and a transportSessionId of 32 bits";
    }
    const auto& data = session.at("objDistributionData");
    const auto mode = data.at("objDistributionOperatingMode").get<std::string>();
    const auto method = data.at("objAcquisitionMethod").get<std::string>();
    if (mode != "SINGLE" && mode != "COLLECTION" && mode != "CAROUSEL") {
        return "this MBSTF does not offer the mode " + mode;
    }
    if (method == "PULL") {
        const auto urls = data.value("objAcquisitionIdsPull", json::array());
        if (urls.empty() || (mode != "SINGLE" && urls.size() != 1)) {
            return "objAcquisitionIdsPull names the objects, or the one manifest of them";
        }
    } else if (method != "PUSH") {
        return "objAcquisitionMethod is PULL or PUSH";
    }
    if (data.contains("objRepairExpBaseUrl") || data.contains("objRepairIngestBaseUrl")) {
        return "this MBSTF has no object repair";
    }
    return std::nullopt;
}

Distribution::Plan Distribution::plan() const {
    const std::lock_guard lock(mutex_);
    Plan out;
    const auto& s = session_;
    out.active = s.at("distSessionState") == "ACTIVE";
    out.upf = ipv4_in(s.at("mbUpfTunAddr"), "ipv4Addr").value();
    out.upf_port = s.at("mbUpfTunAddr").at("portNumber").get<std::uint16_t>();
    out.bits = bits_per_second(s.at("mbr").get<std::string>()).value();
    if (const auto mark = text(s, "dscpMarking"); !mark.empty()) {
        out.dscp = static_cast<std::uint8_t>(std::stoul(mark.substr(0, 2), nullptr, 16) >> 2U);
    }
    if (s.contains("upTrafficFlowInfo")) {
        const auto& flow = s.at("upTrafficFlowInfo");
        out.to = ipv4_in(flow.at("destIpAddr"), "ipv4Addr").value_or(Ipv4{});
        out.from = flow.contains("srcIpAddr")
                       ? ipv4_in(flow.at("srcIpAddr"), "ipv4Addr").value_or(Ipv4{})
                       : Ipv4{};
        out.port = flow.at("portNumber").get<std::uint16_t>();
        out.tsi = flow.value("transportSessionId", std::uint32_t{0});
    }
    if (s.contains("pktDistributionData")) {
        const auto& data = s.at("pktDistributionData");
        const auto& ingest = data.at("mbStfIngestAddr");
        out.forward_only = data.at("pktDistributionOperatingMode") == "PACKET_FORWARD_ONLY";
        if (ingest.contains("afEgressTunAddr")) {
            out.provider = ipv4_in(ingest.at("afEgressTunAddr"), "ipv4Addr");
            out.provider_port = ingest.at("afEgressTunAddr").at("portNumber").get<std::uint16_t>();
        }
    } else {
        const auto& data = s.at("objDistributionData");
        out.mode = data.at("objDistributionOperatingMode").get<std::string>();
        out.push = data.at("objAcquisitionMethod") == "PUSH";
        out.urls = data.value("objAcquisitionIdsPull", std::vector<std::string>{});
        out.base_in = text(data, "objIngestBaseUrl");
        out.base_out = text(data, "objDistributionBaseUrl");
        if (!out.push) {
            for (auto& url : out.urls) { // relative to the base
                if (url.find("://") == std::string::npos) {
                    url = out.base_in +
                          (out.base_in.ends_with('/') || url.starts_with('/') ? "" : "/") + url;
                }
            }
        }
    }
    return out;
}

bool Distribution::is_active() const {
    const std::lock_guard lock(mutex_);
    return session_.at("distSessionState") == "ACTIVE";
}

Distribution::Distribution(
    json session, Settings settings, std::uint16_t port, Fetch fetch, Tell tell)
    : settings_(settings), fetch_(std::move(fetch)), tell_(std::move(tell)),
      session_(std::move(session)) {
    const bool packets = session_.contains("pktDistributionData");
    out_ = udp_socket();
    try {
        if (packets) {
            in_ = udp_socket();
            const auto& ingest = session_.at("pktDistributionData").at("mbStfIngestAddr");
            if (ingest.contains("afSsm") && !ingest.contains("afEgressTunAddr")) {
                const auto group =
                    ipv4_in(ingest.at("afSsm").at("ssm").at("destIpAddr"), "ipv4Addr").value();
                const auto source =
                    ipv4_in(ingest.at("afSsm").at("ssm").at("sourceIpAddr"), "ipv4Addr").value();
                const int yes = 1;
                ::setsockopt(in_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
                ip_mreq_source member{};
                std::memcpy(&member.imr_multiaddr, group.data(), group.size());
                std::memcpy(&member.imr_interface, settings_.own.data(), settings_.own.size());
                std::memcpy(&member.imr_sourceaddr, source.data(), source.size());
                if (!binds(in_, group, ingest.at("afSsm").at("portNumber").get<std::uint16_t>()) ||
                    ::setsockopt(
                        in_, IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP, &member, sizeof member) != 0) {
                    throw std::runtime_error(std::string("the multicast group of the provider: ") +
                                             std::strerror(errno));
                }
            } else {
                if (port != 0 && binds(in_, settings_.own, port)) {
                    port_ = port;
                }
                for (int p = settings_.first_port; port_ == 0 && p <= settings_.last_port; ++p) {
                    if (binds(in_, settings_.own, static_cast<std::uint16_t>(p))) {
                        port_ = static_cast<std::uint16_t>(p);
                    }
                }
                if (port_ == 0) {
                    throw std::runtime_error("no port is free for the data of the provider");
                }
            }
        }
    } catch (...) {
        ::close(out_);
        if (in_ >= 0) {
            ::close(in_);
        }
        throw;
    }
    // A table that a phone kept from an earlier run must not have the number of a new one.
    std::random_device random;
    table_ = random() & 0xFFFFFU;
    next_toi_ = (random() & 0x3FFFFFFFU) + 1;
    worker_ = std::jthread([this, packets](const std::stop_token& stop) {
        try {
            packets ? carry(stop) : publish(stop);
        } catch (const std::exception& e) {
            spdlog::error("mbstf: a distribution session ends: {}", e.what());
            tell_("SERVICE_MANAGEMENT_FAILURE");
        }
    });
}

Distribution::~Distribution() {
    worker_.request_stop();
    woken_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    ::close(out_);
    if (in_ >= 0) {
        ::close(in_);
    }
}

void Distribution::change(const json& session) {
    {
        const std::lock_guard lock(mutex_);
        session_ = session;
        awake_ = true;
    }
    woken_.notify_all();
}

bool Distribution::push(const std::string& name, Fetched object) {
    {
        const std::lock_guard lock(mutex_);
        const auto& s = session_;
        if (!s.contains("objDistributionData") ||
            s.at("objDistributionData").at("objAcquisitionMethod") != "PUSH" ||
            (!pushed_.contains(name) && pushed_.size() >= settings_.most_objects)) {
            return false;
        }
        pushed_[name] = std::move(object);
        awake_ = true;
    }
    woken_.notify_all();
    return true;
}

bool Distribution::rest(const std::stop_token& stop, std::chrono::milliseconds longest) {
    std::unique_lock lock(mutex_);
    woken_.wait_for(lock, stop, longest, [this] { return awake_; });
    awake_ = false;
    return !stop.stop_requested();
}

void Distribution::told_once(const std::string& event) {
    if (std::exchange(last_event_, event) != event) {
        tell_(event);
    }
}

// Packet by packet at the agreed rate.
void Distribution::send_raw(const Plan& plan,
                            std::span<const std::uint8_t> packet,
                            const std::stop_token& stop) {
    const auto now = Clock::now();
    free_at_ = std::max(free_at_, now - 20ms); // a small burst after a pause
    if (free_at_ > now) {
        std::mutex mutex;
        std::condition_variable_any never;
        std::unique_lock lock(mutex);
        never.wait_until(lock, stop, free_at_, [] { return false; });
    }
    free_at_ += std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(static_cast<double>(packet.size()) * 8 / plan.bits));
    const auto to = address_of(plan.upf, plan.upf_port);
    if (::sendto(out_,
                 packet.data(),
                 packet.size(),
                 0,
                 reinterpret_cast<const sockaddr*>(&to),
                 sizeof to) < 0) {
        ++dropped_;
        return;
    }
    octets_ += packet.size();
}

void Distribution::send(const Plan& plan,
                        std::span<const std::uint8_t> payload,
                        const std::stop_token& stop) {
    send_raw(plan, ip_packet(plan.from, plan.to, plan.port, number_++, plan.dscp, payload), stop);
}

void Distribution::carry(const std::stop_token& stop) {
    Octets buffer(kLongestPacket);
    auto heard = Clock::now();
    while (!stop.stop_requested()) {
        sockaddr_in from{};
        socklen_t size_of_from = sizeof from;
        const auto size = ::recvfrom(in_,
                                     buffer.data(),
                                     buffer.size(),
                                     0,
                                     reinterpret_cast<sockaddr*>(&from),
                                     &size_of_from);
        const auto now = Clock::now();
        const auto with = plan();
        if (size < 0) {
            if (with.active && now - heard > settings_.silent) {
                told_once(kIngestFailure);
            }
            continue;
        }
        Ipv4 sender{};
        std::memcpy(sender.data(), &from.sin_addr, sender.size());
        // TS 29.581 table 6.1.6.2.14-1: the MBSTF checks who sends.
        if (with.provider.has_value() &&
            (sender != *with.provider || ntohs(from.sin_port) != with.provider_port)) {
            ++dropped_;
            continue;
        }
        heard = now;
        told_once(kIngestEstablished);
        const std::span packet(buffer.data(), static_cast<std::size_t>(size));
        // 65,507 octets fit into UDP, with the inner header as well.
        if (!with.active || packet.size() > 65507 - (with.forward_only ? 0U : 28U) ||
            (with.forward_only && (packet.size() < 20 || (packet[0] >> 4U) != 4))) {
            ++dropped_;
            continue;
        }
        with.forward_only ? send_raw(with, packet, stop) : send(with, packet, stop);
    }
}

bool Distribution::take(const std::string& url,
                        std::chrono::milliseconds again,
                        std::chrono::seconds look_again) {
    const auto with = plan();
    auto got = fetch_(url);
    const auto now = Clock::now();
    const auto old = turns_.find(url);
    if (!got.has_value()) {
        if (old != turns_.end()) { // the one from before goes on
            old->second.look_at = now + settings_.fetch_again;
        }
        return false;
    }
    if (old != turns_.end() && old->second.object.content == got->content) {
        old->second.again = again;
        old->second.look_again = look_again;
        old->second.look_at = now + look_again;
        return true;
    }
    auto location = url;
    if (!with.base_out.empty() && !with.base_in.empty() && url.starts_with(with.base_in)) {
        location = with.base_out + url.substr(with.base_in.size());
    }
    const auto length = got->content.size();
    turns_[url] = Turn{.object = {.file = {.toi = next_toi_++, // a new content is a new object
                                           .location = std::move(location),
                                           .type = std::move(got->type),
                                           .etag = std::move(got->etag),
                                           .length = length},
                                  .content = std::move(got->content)},
                       .again = again,
                       .due = now,
                       .look_again = look_again,
                       .look_at = now + look_again};
    return true;
}

// Brings `turns_` to what should be sent. False: not all objects are there.
bool Distribution::collect(const Plan& with, Clock::time_point now) {
    const bool carousel = with.mode == "CAROUSEL";
    std::map<std::string, Fetched> pushed;
    {
        const std::lock_guard lock(mutex_);
        pushed.swap(pushed_);
    }
    bool whole = true;
    const auto read_manifest = [&](const Octets& content) {
        const auto manifest = json::parse(content.begin(), content.end(), nullptr, false);
        if (!manifest.is_object() || !manifest.value("objects", json()).is_array()) {
            return false;
        }
        const auto& objects = manifest.at("objects");
        std::map<std::string, Turn> before;
        before.swap(turns_);
        std::size_t count = 0;
        for (const auto& one : objects) {
            if (!one.is_object() || !one.value("locator", json()).is_string() ||
                ++count > settings_.most_objects) {
                whole = false;
                continue;
            }
            const auto url = one.at("locator").get<std::string>();
            if (const auto earliest = one.find("earliestFetchTime");
                earliest != one.end() && earliest->is_string()) {
                const auto at = sbi_core::parse_rfc3339_to_time_t(earliest->get<std::string>());
                if (at.has_value() && *at > std::time(nullptr)) {
                    whole = false; // later
                    continue;
                }
            }
            if (const auto old = before.find(url); old != before.end()) {
                turns_.insert(before.extract(old));
            }
            const auto number = [&one](const char* name) {
                return one.contains(name) && one.at(name).is_number_integer()
                           ? std::clamp<std::int64_t>(
                                 one.at(name).get<std::int64_t>(), 0, 86'400'000)
                           : 0;
            };
            const auto again = std::chrono::milliseconds(number("repetitionInterval"));
            const auto look = std::chrono::seconds(number("keepUpdatedInterval"));
            whole = take(url,
                         !carousel      ? 0ms
                         : again == 0ms ? settings_.carousel
                                        : again,
                         carousel ? look : 0s) &&
                    whole;
        }
        auto every = std::chrono::seconds(0);
        if (carousel && !with.push &&
            manifest.value("updateInterval", json()).is_number_integer()) {
            every = std::chrono::seconds(std::clamp<std::int64_t>(
                manifest.at("updateInterval").get<std::int64_t>(), 0, 86'400));
        }
        manifest_at_ = every.count() > 0 ? now + every : Clock::time_point::max();
        return true;
    };
    if (with.mode == "SINGLE") {
        for (auto& [name, object] : pushed) {
            const auto url = with.base_in + name;
            turns_[url] =
                Turn{.object = {.file = {.toi = next_toi_++,
                                         .location = (with.base_out.empty() ? with.base_in
                                                                            : with.base_out) +
                                                     name,
                                         .type = object.type,
                                         .etag = object.etag,
                                         .length = object.content.size()},
                                .content = std::move(object.content)},
                     .due = now,
                     .look_at = {}};
        }
        for (const auto& url : with.urls) {
            if (!turns_.contains(url)) {
                whole = take(url, 0ms, 0s) && whole;
            }
        }
        // What was pushed and sent is not kept.
        if (with.push) {
            std::erase_if(turns_, [](const auto& one) { return one.second.sent; });
        }
        return whole;
    }
    if (with.push) {
        return pushed.empty() ? !turns_.empty()
                              : read_manifest(pushed.rbegin()->second.content) && whole;
    }
    const auto manifest = fetch_(with.urls.at(0));
    if (!manifest.has_value()) {
        manifest_at_ = now + settings_.fetch_again;
        return false;
    }
    const bool good = read_manifest(manifest->content);
    if (!good || !whole) {
        manifest_at_ = now + settings_.fetch_again;
    }
    return good && whole;
}

void Distribution::send_table(const Plan& with, const std::stop_token& stop) {
    std::vector<flute::File> files;
    for (const auto& [url, turn] : turns_) {
        files.push_back(turn.object.file);
    }
    if (files.empty()) {
        return;
    }
    // One table for an hour, and a new number only when the files are others.
    const auto expires = (std::time(nullptr) / 1800 + 3) * 1800;
    auto text = flute::file_table(files, expires, settings_.symbol_length, false);
    if (text != table_text_) {
        table_ = (table_ + 1) & 0xFFFFFU;
        table_text_ = std::move(text);
    }
    const Octets content(table_text_.begin(), table_text_.end());
    auto packets = flute::Packets::of_table(with.tsi, table_, content, settings_.symbol_length);
    while (!packets.done() && !stop.stop_requested()) {
        send(with, packets.next(), stop);
    }
}

void Distribution::publish(const std::stop_token& stop) {
    auto try_at = Clock::now();
    bool was_active = false;
    do {
        const auto now = Clock::now();
        auto with = plan();
        bool has_pushed = false;
        {
            const std::lock_guard lock(mutex_);
            has_pushed = !pushed_.empty();
        }
        if (has_pushed || (!with.push && !collected_ && now >= try_at) ||
            (collected_ && !with.push && with.mode == "CAROUSEL" && now >= manifest_at_)) {
            const bool whole = collect(with, now);
            collected_ = whole;
            try_at = now + settings_.fetch_again;
            told_once(whole ? kIngestEstablished : kIngestFailure);
        }
        for (auto& [url, turn] : turns_) {
            if (turn.look_again.count() > 0 && now >= turn.look_at) {
                static_cast<void>(take(url, turn.again, turn.look_again));
                break; // turns_ can be another one now
            }
        }
        with = plan();
        auto next = now + 1s;
        if (!with.active) {
            was_active = false;
            continue;
        }
        if (!std::exchange(was_active, true)) { // from the start, for those who listen now
            for (auto& [url, turn] : turns_) {
                turn.due = now;
                turn.sent = false;
            }
        }
        auto table_at = Clock::time_point::min();
        for (auto& [url, turn] : turns_) {
            if (turn.sent && turn.again == 0ms) {
                continue;
            }
            if (turn.due > now) {
                next = std::min(next, turn.due);
                continue;
            }
            flute::Packets packets(
                with.tsi, turn.object.file.toi, turn.object.content, settings_.symbol_length);
            while (!packets.done() && !stop.stop_requested() && is_active()) {
                if (Clock::now() >= table_at) {
                    send_table(with, stop);
                    table_at = Clock::now() + settings_.table_again;
                }
                send(with, packets.next(), stop);
            }
            turn.sent = packets.done();
            turn.due = std::max(turn.due + turn.again, Clock::now());
            next = turn.again == 0ms ? next : std::min(next, turn.due);
        }
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now());
        if (left > 0ms && !rest(stop, left)) {
            return;
        }
        continue;
    } while (!stop.stop_requested() && (is_active() || rest(stop, 500ms)));
}

} // namespace mbstf
