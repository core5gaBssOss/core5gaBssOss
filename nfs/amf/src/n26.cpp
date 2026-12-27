#include "n26.hpp"

#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "aka_crypto/kdf.hpp"

namespace amf {

using gtpv2c::Cause;
using gtpv2c::IeType;
using gtpv2c::MessageType;
using nlohmann::json;

namespace {

constexpr std::uint8_t kRatTypeNr = 10;       // TS 29.274 table 8.17-1
constexpr std::uint8_t kMappedContext = 0x08; // TSC, TS 24.501 table 9.11.3.32.1
constexpr std::size_t kMostGiven = 10000;     // answers kept for requests that come again

std::optional<gtpv2c::Ipv4> ipv4(const std::string& text) {
    gtpv2c::Ipv4 out{};
    return inet_pton(AF_INET, text.c_str(), out.data()) == 1 ? std::optional(out) : std::nullopt;
}

sockaddr_in socket_address(const gtpv2c::Ipv4& address, std::uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    std::copy(address.begin(), address.end(), reinterpret_cast<std::uint8_t*>(&out.sin_addr));
    return out;
}

} // namespace

MmeId mme_id_of(std::uint8_t region_id, std::uint16_t set_id, std::uint8_t pointer) {
    return {.group_id = static_cast<std::uint16_t>(region_id << 8 | (set_id >> 2 & 0xFF)),
            .code = static_cast<std::uint8_t>((set_id & 3) << 6 | (pointer & 0x3F))};
}

std::array<std::uint8_t, 3> plmn_octets(const std::string& mcc, const std::string& mnc) {
    const auto digit = [](const std::string& text, std::size_t at) {
        return at < text.size() ? text[at] - '0' : 0x0F;
    };
    return {static_cast<std::uint8_t>(digit(mcc, 1) << 4 | digit(mcc, 0)),
            static_cast<std::uint8_t>(digit(mnc, 2) << 4 | digit(mcc, 2)),
            static_cast<std::uint8_t>(digit(mnc, 1) << 4 | digit(mnc, 0))};
}

tl::expected<N26Settings, std::string> parse_n26(const json& setting) {
    N26Settings out;
    try {
        out.bind_address = setting.value("bind_address", std::string());
        if (!out.enabled()) {
            return out;
        }
        if (!ipv4(out.bind_address).has_value()) {
            return tl::make_unexpected("bind_address is no IPv4 address");
        }
        const auto port = setting.value("port", int{gtpv2c::kPort});
        const auto t3 = setting.value("t3_response_ms", 1000);
        out.n3_requests = setting.value("n3_requests", 3);
        if (port < 0 || port > 65535 || t3 < 10 || t3 > 20000 || out.n3_requests < 1 ||
            out.n3_requests > 10) {
            return tl::make_unexpected("port, t3_response_ms or n3_requests is out of range");
        }
        out.port = static_cast<std::uint16_t>(port);
        out.t3_response = std::chrono::milliseconds(t3);
        const auto advertised = ipv4(setting.value("advertised_ipv4", out.bind_address));
        if (!advertised.has_value() || *advertised == gtpv2c::Ipv4{}) {
            return tl::make_unexpected("advertised_ipv4 is no address that an MME can answer to");
        }
        out.advertised = *advertised;
        for (const auto& entry : setting.value("mmes", json::array())) {
            const auto group = entry.at("mme_group_id").get<int>();
            const auto code = entry.at("mme_code").get<int>();
            const auto address = ipv4(entry.at("ipv4").get<std::string>());
            const auto mme_port = entry.value("port", int{gtpv2c::kPort});
            if (group < 0 || group > 0xFFFF || code < 0 || code > 0xFF || !address.has_value() ||
                mme_port < 1 || mme_port > 65535) {
                return tl::make_unexpected("an entry of mmes has a value out of range");
            }
            const MmeId id{static_cast<std::uint16_t>(group), static_cast<std::uint8_t>(code)};
            if (!out.mmes
                     .emplace(id, N26Settings::Mme{*address, static_cast<std::uint16_t>(mme_port)})
                     .second) {
                return tl::make_unexpected("two entries of mmes have the same identity");
            }
        }
        if (out.mmes.empty()) {
            return tl::make_unexpected("mmes is empty");
        }
        // TS 33.401 5.1.3.2, 5.1.4.2: the EPS algorithms have the identities of the 5G ones.
        const auto as_5g = [](std::vector<std::string> names, const char* eps, const char* nr) {
            for (auto& name : names) {
                const auto at = name.find(eps);
                name = at == std::string::npos ? "" : name.replace(at, 3, nr);
            }
            return names;
        };
        const auto algorithms = parse_nas_algorithm_priority(
            as_5g(setting.value("ciphering_priority",
                                std::vector<std::string>{"128-EEA2", "128-EEA1"}),
                  "EEA",
                  "NEA"),
            as_5g(setting.value("integrity_priority",
                                std::vector<std::string>{"128-EIA2", "128-EIA1"}),
                  "EIA",
                  "NIA"));
        if (!algorithms.has_value()) {
            return tl::make_unexpected(algorithms.error());
        }
        out.eps_algorithms = *algorithms;
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

gtpv2c::EpsMmContext mapped_eps_context(const UeSecurityContext& security,
                                        std::uint32_t uplink_count) {
    gtpv2c::EpsMmContext out;
    out.ksi = security.ngksi & 7;
    if (security.eps_algorithms.has_value()) {
        out.integrity = security.eps_algorithms->integrity;
        out.ciphering = security.eps_algorithms->ciphering;
    }
    out.downlink_count = security.downlink_count;
    out.uplink_count = uplink_count;
    out.kasme = aka_crypto::derive_kasme_from_kamf_idle(security.kamf, uplink_count);
    out.ue_network_capability = security.s1_ue_network_capability;
    // Its first two octets, which a phone from 4G is known by later: the 5G algorithms.
    out.ue_nr_security_capability = security.ue_security_capability;
    if (security.pei.has_value()) {
        out.mei = security.pei->substr(security.pei->find('-') + 1);
    }
    out.type = gtpv2c::SecurityContextType::Mapped;
    return out;
}

MappedFromEps mapped_from_eps(const gtpv2c::EpsMmContext& context) {
    MappedFromEps out;
    out.kamf = aka_crypto::derive_kamf_from_kasme_idle(context.kasme, context.uplink_count);
    out.ngksi = static_cast<std::uint8_t>(kMappedContext | (context.ksi & 7));
    out.ue_security_capability = context.ue_nr_security_capability;
    if (out.ue_security_capability.size() < 2) {
        out.ue_security_capability = {0xE0, 0x60}; // NEA0, 128-NEA1, 128-NEA2; 128-NIA1, 128-NIA2
    }
    return out;
}

N26::N26(N26Settings settings, std::array<std::uint8_t, 3> plmn, Callbacks callbacks)
    : settings_(std::move(settings)), plmn_(plmn), callbacks_(std::move(callbacks)) {
    socket_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const auto address = ipv4(settings_.bind_address).value_or(gtpv2c::Ipv4{});
    auto own = socket_address(address, settings_.port);
    socklen_t size = sizeof(own);
    if (socket_ < 0 || ::bind(socket_, reinterpret_cast<sockaddr*>(&own), size) != 0 ||
        ::getsockname(socket_, reinterpret_cast<sockaddr*>(&own), &size) != 0) {
        const std::string why = std::strerror(errno);
        if (socket_ >= 0) {
            ::close(socket_);
        }
        throw std::runtime_error("N26 port: " + why);
    }
    port_ = ntohs(own.sin_port);
    thread_ = std::thread([this] { run(); });
}

N26::~N26() {
    stop_ = true;
    changed_.notify_all();
    thread_.join();
    ::close(socket_);
}

void N26::run() {
    gtpv2c::Bytes buffer(65535);
    while (!stop_) {
        send_again();
        pollfd ready{socket_, POLLIN, 0};
        if (::poll(&ready, 1, 100) <= 0) {
            continue;
        }
        sockaddr_in from{};
        socklen_t size = sizeof(from);
        const auto got = ::recvfrom(
            socket_, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
        if (got <= 0) {
            continue;
        }
        Peer peer;
        const auto* octets = reinterpret_cast<const std::uint8_t*>(&from.sin_addr);
        std::copy(octets, octets + 4, peer.address.begin());
        peer.port = ntohs(from.sin_port);
        try {
            handle(peer, {buffer.begin(), buffer.begin() + got});
        } catch (const std::exception& e) {
            spdlog::error("amf-n26: a message of an MME was not handled: {}", e.what());
        }
    }
}

// 7.6: a Context Response is sent again until its Context Acknowledge is there.
void N26::send_again() {
    const auto now = std::chrono::steady_clock::now();
    const std::lock_guard lock(mutex_);
    for (auto& [key, given] : given_) {
        if (given.accepted && given.sent < settings_.n3_requests && given.next <= now) {
            ++given.sent;
            given.next = now + settings_.t3_response;
            send(key.first, given.response);
        }
    }
}

bool N26::from_known_mme(const gtpv2c::Ipv4& address) const {
    return std::any_of(settings_.mmes.begin(), settings_.mmes.end(), [&](const auto& mme) {
        return mme.second.address == address;
    });
}

void N26::send(const Peer& to, const gtpv2c::Bytes& datagram) {
    const auto address = socket_address(to.address, to.port);
    if (::sendto(socket_,
                 datagram.data(),
                 datagram.size(),
                 0,
                 reinterpret_cast<const sockaddr*>(&address),
                 sizeof(address)) < 0) {
        spdlog::warn("amf-n26: not sent: {}", std::strerror(errno));
    }
}

std::uint32_t N26::fresh_teid() {
    std::uint32_t out = 0;
    while (out == 0) {
        if (RAND_bytes(reinterpret_cast<unsigned char*>(&out), sizeof(out)) != 1) {
            throw std::runtime_error("no random number for a TEID");
        }
    }
    return out;
}

void N26::handle(const Peer& from, const gtpv2c::Bytes& datagram) {
    if (!from_known_mme(from.address)) {
        spdlog::warn("amf-n26: {} octets from an address that is none of the MMEs, ignored",
                     datagram.size());
        return;
    }
    const auto decoded = gtpv2c::decode(datagram);
    if (decoded.error.other_version) {
        send(from, gtpv2c::encode({MessageType::VersionNotSupportedIndication, {}, 0, {}}));
        return;
    }
    if (!decoded.message.has_value()) {
        spdlog::warn("amf-n26: an unreadable message of an MME, ignored");
        return;
    }
    const auto& message = *decoded.message;
    switch (message.type) {
        case MessageType::EchoRequest:
            send(from,
                 gtpv2c::encode({MessageType::EchoResponse,
                                 {},
                                 message.sequence,
                                 {{IeType::Recovery, 0, {0}}}}));
            return;
        case MessageType::ContextRequest:
            answer_request(from, message);
            return;
        case MessageType::ContextAcknowledge:
            take_acknowledge(from, message);
            return;
        case MessageType::ContextResponse: {
            const std::lock_guard lock(mutex_);
            const auto it = waiting_.find(message.sequence);
            if (it != waiting_.end() && it->second.from.address == from.address) {
                it->second.answer = message;
                changed_.notify_all();
            }
            return;
        }
        default:
            spdlog::warn(
                "amf-n26: message type {} is not for an AMF without handover to 4G, ignored",
                static_cast<int>(message.type));
    }
}

void N26::answer_request(const Peer& from, const gtpv2c::Message& request) {
    const auto now = std::chrono::steady_clock::now();
    const auto key = std::pair(from, request.sequence);
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(given_, [&](const auto& entry) { return entry.second.until < now; });
        if (const auto it = given_.find(key); it != given_.end()) {
            send(from, it->second.response);
            return;
        }
    }
    const auto* f_teid_ie = gtpv2c::find(request, IeType::FTeid);
    const auto mme = f_teid_ie != nullptr ? gtpv2c::decode_f_teid(f_teid_ie->value) : std::nullopt;
    const auto* guti_ie = gtpv2c::find(request, IeType::Guti);
    const auto guti = guti_ie != nullptr ? gtpv2c::decode_guti(guti_ie->value) : std::nullopt;
    const auto* nas_ie = gtpv2c::find(request, IeType::CompleteRequestMessage);
    const auto nas =
        nas_ie != nullptr ? gtpv2c::decode_complete_request(nas_ie->value) : std::nullopt;
    const auto* support = gtpv2c::find(request, IeType::CiotSupport);

    Given given;
    gtpv2c::Message response{
        MessageType::ContextResponse, mme.has_value() ? mme->teid : 0, request.sequence, {}};
    auto cause = Cause::RequestAccepted;
    std::optional<Phone> phone;
    if (!mme.has_value() || !guti.has_value() || !nas.has_value()) {
        cause = Cause::ConditionalIeMissing;
    } else if (support == nullptr || !gtpv2c::attach_without_pdn(support->value)) {
        // 7.3.6: the phone comes without a PDN connection, and this MME serves none like that.
        cause = Cause::RequestRejected;
    } else {
        auto found = callbacks_.give(*guti, *nas);
        if (found.has_value()) {
            phone = std::move(*found);
        } else {
            cause = found.error();
        }
    }
    const auto imsi = phone.has_value() ? gtpv2c::encode_imsi(phone->imsi) : std::nullopt;
    if (phone.has_value() && !imsi.has_value()) {
        cause = Cause::ImsiNotKnown; // a SUPI that is no IMSI has no place in 4G
    }
    response.ies.push_back({IeType::Cause, 0, gtpv2c::encode_cause(cause)});
    if (cause == Cause::RequestAccepted) {
        given.teid = fresh_teid();
        given.guti = *guti;
        given.accepted = true;
        response.ies.push_back({IeType::Imsi, 0, *imsi});
        response.ies.push_back(
            {IeType::MmContextEps, 0, gtpv2c::encode_mm_context(phone->context)});
        response.ies.push_back(
            {IeType::FTeid,
             0,
             gtpv2c::encode_f_teid({gtpv2c::kInterfaceN26Amf, given.teid, settings_.advertised})});
    } else {
        spdlog::warn("amf-n26: a Context Request of an MME is refused with cause {}",
                     static_cast<int>(cause));
    }
    given.response = gtpv2c::encode(response);
    given.next = now + settings_.t3_response;
    given.until =
        now + settings_.t3_response * (settings_.n3_requests + 1) + std::chrono::seconds(20);
    // To the port the request came from, 4.2.1.2.
    send(from, given.response);
    const std::lock_guard lock(mutex_);
    if (given_.size() < kMostGiven) {
        given_.emplace(key, std::move(given));
    }
}

void N26::take_acknowledge(const Peer& from, const gtpv2c::Message& message) {
    const auto* ie = gtpv2c::find(message, IeType::Cause);
    const auto cause = ie != nullptr ? gtpv2c::decode_cause(ie->value) : std::nullopt;
    std::optional<gtpv2c::Guti> guti;
    {
        const std::lock_guard lock(mutex_);
        for (auto& [key, given] : given_) {
            if (key.first.address == from.address && key.second == message.sequence &&
                given.accepted && given.teid == message.teid) {
                given.accepted = false; // once
                guti = given.guti;
            }
        }
    }
    if (!guti.has_value()) {
        return;
    }
    if (cause == Cause::RequestAccepted) {
        callbacks_.moved(*guti);
    } else {
        spdlog::warn("amf-n26: the MME did not take a phone, it stays here");
    }
}

tl::expected<N26::Answer, std::string> N26::ask(const gtpv2c::Guti& guti,
                                                const gtpv2c::Bytes& tau) {
    const MmeId id{guti.mme_group_id, guti.mme_code};
    const auto it = settings_.mmes.find(id);
    if (it == settings_.mmes.end()) {
        return tl::make_unexpected("no MME has the identity in its GUTI");
    }
    const Peer mme{it->second.address, it->second.port};
    gtpv2c::Message request{MessageType::ContextRequest, 0, 0, {}};
    request.ies = {
        {IeType::Guti, 0, gtpv2c::encode_guti(guti)},
        {IeType::CompleteRequestMessage, 0, gtpv2c::encode_complete_request({false, tau})},
        {IeType::FTeid,
         0,
         gtpv2c::encode_f_teid({gtpv2c::kInterfaceN26Amf, fresh_teid(), settings_.advertised})},
        {IeType::RatType, 0, {kRatTypeNr}},
        {IeType::ServingNetwork, 0, {plmn_.begin(), plmn_.end()}},
        {IeType::CiotSupport, 0, gtpv2c::encode_attach_without_pdn()}};
    gtpv2c::Message said;
    {
        std::unique_lock lock(mutex_);
        do {
            request.sequence = next_sequence_;
            next_sequence_ = next_sequence_ % 0x7FFFFF + 1; // 7.6: the highest bit is for commands
        } while (waiting_.contains(request.sequence));
        const auto datagram = gtpv2c::encode(request);
        auto& mine = waiting_[request.sequence];
        mine.from = mme;
        for (int n = 0; n < settings_.n3_requests && !mine.answer.has_value() && !stop_; ++n) {
            send(mme, datagram);
            changed_.wait_for(lock, settings_.t3_response, [&] {
                return mine.answer.has_value() || stop_.load();
            });
        }
        const auto answer = std::move(mine.answer);
        waiting_.erase(request.sequence);
        if (!answer.has_value()) {
            return tl::make_unexpected("its MME did not answer");
        }
        said = *answer;
    }
    const auto* cause_ie = gtpv2c::find(said, IeType::Cause);
    const auto cause = cause_ie != nullptr ? gtpv2c::decode_cause(cause_ie->value) : std::nullopt;
    if (cause != Cause::RequestAccepted) {
        return tl::make_unexpected("its MME refused with cause " +
                                   (cause ? std::to_string(static_cast<int>(*cause)) : "none"));
    }
    const auto* imsi_ie = gtpv2c::find(said, IeType::Imsi);
    const auto* mm_ie = gtpv2c::find(said, IeType::MmContextEps);
    const auto* f_teid_ie = gtpv2c::find(said, IeType::FTeid);
    const auto imsi = imsi_ie != nullptr ? gtpv2c::decode_imsi(imsi_ie->value) : std::nullopt;
    const auto mm = mm_ie != nullptr ? gtpv2c::decode_mm_context(mm_ie->value) : std::nullopt;
    const auto teid = f_teid_ie != nullptr ? gtpv2c::decode_f_teid(f_teid_ie->value) : std::nullopt;
    if (!teid.has_value()) {
        return tl::make_unexpected("its MME gave no tunnel for the acknowledgement");
    }
    Answer out{.phone = {}, .mme = id, .mme_teid = teid->teid, .sequence = request.sequence};
    if (!imsi.has_value() || !mm.has_value()) {
        acknowledge(out, false);
        return tl::make_unexpected("its MME gave no IMSI or no readable EPS security context");
    }
    if (mm->nr_in_5gs_not_allowed) {
        acknowledge(out, false);
        return tl::make_unexpected("its subscription does not allow 5G");
    }
    out.phone = {*imsi, *mm};
    return out;
}

void N26::acknowledge(const Answer& answer, bool accepted) {
    const auto& mme = settings_.mmes.at(answer.mme);
    send({mme.address, mme.port},
         gtpv2c::encode({MessageType::ContextAcknowledge,
                         answer.mme_teid,
                         answer.sequence,
                         {{IeType::Cause,
                           0,
                           gtpv2c::encode_cause(accepted ? Cause::RequestAccepted
                                                         : Cause::RequestRejected)}}}));
}

} // namespace amf
