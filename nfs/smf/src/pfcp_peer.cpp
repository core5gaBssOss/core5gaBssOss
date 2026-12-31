#include "pfcp_peer.hpp"

#include <spdlog/spdlog.h>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/ie.hpp"

namespace smf {
namespace {

// TS 29.244 Table 7.3-1.
bool is_request(pfcp_core::MessageType type) {
    using enum pfcp_core::MessageType;
    switch (type) {
        case HeartbeatRequest:
        case PfdManagementRequest:
        case AssociationSetupRequest:
        case AssociationUpdateRequest:
        case AssociationReleaseRequest:
        case NodeReportRequest:
        case SessionEstablishmentRequest:
        case SessionModificationRequest:
        case SessionDeletionRequest:
        case SessionReportRequest:
            return true;
        default:
            return false;
    }
}

} // namespace

PfcpPeer::PfcpPeer() : PfcpPeer(1) {}

PfcpPeer::PfcpPeer(std::uint32_t first_sequence_number)
    : PfcpPeer(boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(),
                                              pfcp_core::kSmfCpFunctionPfcpPort),
               first_sequence_number) {}

PfcpPeer::PfcpPeer(const boost::asio::ip::udp::endpoint& local, std::uint32_t first_sequence_number)
    : socket_(ioc_, local),
      next_sequence_number_(first_sequence_number >= 1 &&
                                    first_sequence_number <= kMaxSequenceNumber
                                ? first_sequence_number
                                : 1) {
    // SO_RCVTIMEO purely so receive_loop wakes periodically to check stop_ on shutdown -- distinct
    // from send_request_and_await_response's own T1 retry timing, which uses response_cv_'s own
    // wait_for below, not this socket-level timeout.
    constexpr timeval kPollTimeout{.tv_sec = 1, .tv_usec = 0};
    setsockopt(
        socket_.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &kPollTimeout, sizeof(kPollTimeout));
    // Log before the receive thread starts: the first spdlog call creates the default logger, and
    // the receive thread logs too (a stray datagram logs at once). TSan found the two racing on a
    // fresh process (ADR-0758 CI, 2026-12-12).
    spdlog::info("smf: PFCP peer listening on {}:{}", local.address().to_string(), local.port());
    receive_thread_ = std::thread(&PfcpPeer::receive_loop, this);
}

PfcpPeer::~PfcpPeer() {
    stop();
}

void PfcpPeer::stop() {
    if (!receive_thread_.joinable()) {
        return; // already stopped
    }
    stop_ = true;
    // The receive thread sits in a synchronous receive_from. Asio implements that with its own
    // non-blocking socket plus poll(), so the SO_RCVTIMEO set in the constructor never fires and
    // the thread never wakes to see stop_ -- join() then blocks forever. Since ADR-0353 main()
    // returns on SIGTERM and this destructor actually runs; the SMF hung on every orderly stop
    // and 16 CI tests timed out in teardown (2026-09-14). Same cure as the UPF's PFCP loop
    // (ADR-0357): one datagram from the loopback makes receive_from return, the loop reads stop_.
    try {
        boost::asio::io_context nudge_ioc;
        boost::asio::ip::udp::socket nudge(nudge_ioc, boost::asio::ip::udp::v4());
        const std::uint8_t zero = 0;
        auto self = socket_.local_endpoint();
        if (self.address().is_unspecified()) {
            self.address(boost::asio::ip::address_v4::loopback());
        }
        nudge.send_to(boost::asio::buffer(&zero, 1), self);
    } catch (const std::exception&) {
        // Nothing useful to do during shutdown; the join below then waits for a real datagram.
    }
    if (receive_thread_.joinable()) {
        receive_thread_.join();
    }
}

void PfcpPeer::set_session_report_handler(SessionReportHandler handler) {
    std::lock_guard<std::mutex> lock(handler_mutex_);
    on_session_report_request_ = std::move(handler);
}

void PfcpPeer::set_elsewhere(Elsewhere send) {
    const std::lock_guard<std::mutex> lock(handler_mutex_);
    elsewhere_ = std::move(send);
}

void PfcpPeer::set_node_report_handler(NodeReportHandler handler) {
    std::lock_guard<std::mutex> lock(handler_mutex_);
    on_node_report_request_ = std::move(handler);
}

std::uint32_t PfcpPeer::allocate_sequence_number() {
    // ADR-0758: 1..kMaxSequenceNumber, then back to 1 (TS 29.244 7.2.2, 3 octets).
    std::uint32_t current = next_sequence_number_.load();
    std::uint32_t next = 0;
    do {
        next = current >= kMaxSequenceNumber ? 1 : current + 1;
    } while (!next_sequence_number_.compare_exchange_weak(current, next));
    return current;
}

std::size_t PfcpPeer::pending_response_count() {
    const std::lock_guard<std::mutex> lock(response_mutex_);
    return pending_responses_.size();
}

void PfcpPeer::answer_heartbeat(const pfcp_core::Header& request,
                                const boost::asio::ip::udp::endpoint& sender) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                         pfcp_core::encode_recovery_time_stamp(started_at_));
    pfcp_core::Header header;
    header.message_type = pfcp_core::MessageType::HeartbeatResponse;
    header.sequence_number = request.sequence_number;
    auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());
    send_fire_and_forget(sender, pdu);
}

void PfcpPeer::set_observer(Observer observer) {
    const std::lock_guard<std::mutex> lock(handler_mutex_);
    observer_ = std::move(observer);
}

void PfcpPeer::observe(pfcp_core::MessageType type,
                       const std::vector<std::uint8_t>& ies,
                       std::optional<std::uint64_t> cp_seid) {
    Observer observer;
    {
        const std::lock_guard<std::mutex> lock(handler_mutex_);
        observer = observer_;
    }
    if (observer) {
        observer(type, ies, cp_seid);
    }
}

void PfcpPeer::receive_loop() {
    while (!stop_) {
        std::vector<std::uint8_t> recv_buf(2048);
        boost::asio::ip::udp::endpoint sender;
        boost::system::error_code ec;
        const std::size_t n = socket_.receive_from(boost::asio::buffer(recv_buf), sender, 0, ec);
        if (stop_) {
            break; // the shutdown nudge, or a real datagram that arrived at the same moment
        }
        if (ec) {
            continue; // real recv error or (far more often) the SO_RCVTIMEO poll interval expiring
        }

        std::vector<std::uint8_t> datagram(recv_buf.begin(),
                                           recv_buf.begin() + static_cast<std::ptrdiff_t>(n));
        std::size_t offset = 0;
        std::uint16_t ies_length = 0;
        const auto header = pfcp_core::decode_header(datagram, offset, ies_length);
        if (!header.has_value() || offset + ies_length > datagram.size()) {
            spdlog::warn("smf: PFCP peer dropped a malformed datagram from {}",
                         sender.address().to_string());
            continue;
        }
        std::vector<std::uint8_t> ie_bytes(datagram.begin() + static_cast<std::ptrdiff_t>(offset),
                                           datagram.begin() +
                                               static_cast<std::ptrdiff_t>(offset + ies_length));

        const auto seid = header->has_seid ? std::optional(header->seid) : std::nullopt;

        if (header->message_type == pfcp_core::MessageType::SessionReportRequest) {
            observe(header->message_type, ie_bytes, seid);
            SessionReportHandler handler;
            {
                std::lock_guard<std::mutex> lock(handler_mutex_);
                handler = on_session_report_request_;
            }
            if (handler) {
                handler(*header, ie_bytes, sender);
            } else {
                spdlog::warn("smf: received a Sx Session Report Request with no handler installed "
                             "yet, dropping");
            }
            continue;
        }

        if (header->message_type == pfcp_core::MessageType::NodeReportRequest) {
            observe(header->message_type, ie_bytes, seid);
            NodeReportHandler handler;
            {
                std::lock_guard<std::mutex> lock(handler_mutex_);
                handler = on_node_report_request_;
            }
            if (handler) {
                handler(*header, ie_bytes, sender);
            } else {
                spdlog::warn(
                    "smf: received a Sx Node Report Request with no handler installed yet, "
                    "dropping");
            }
            continue;
        }

        if (header->message_type == pfcp_core::MessageType::HeartbeatRequest) {
            answer_heartbeat(*header, sender);
            continue;
        }
        // Each side numbers its own requests (TS 29.244 6.4), so a request of the UPF may have the
        // number of one of ours, and is not the answer to it.
        if (is_request(header->message_type)) {
            spdlog::warn("smf: PFCP request of type {} from {} is not supported, dropping",
                         static_cast<int>(header->message_type),
                         sender.address().to_string());
            continue;
        }

        {
            std::lock_guard<std::mutex> lock(response_mutex_);
            // ADR-0758: keep a response only while its request is awaited. A late answer (after
            // the caller gave up) or a stray one would otherwise stay in the map for good, and
            // could be taken for the answer to a later request reusing the number after the wrap.
            if (!awaited_.contains(header->sequence_number)) {
                spdlog::debug("smf: PFCP response with sequence number {} matches no outstanding "
                              "request, dropping",
                              header->sequence_number);
                continue;
            }
            pending_responses_[header->sequence_number] =
                PendingResponse{header->message_type, std::move(ie_bytes), seid};
        }
        response_cv_.notify_all();
    }
}

std::optional<std::vector<std::uint8_t>>
PfcpPeer::send_request_and_await_response(const boost::asio::ip::udp::endpoint& target,
                                          const std::vector<std::uint8_t>& request_pdu,
                                          pfcp_core::MessageType expected_response_type,
                                          std::uint32_t sequence_number,
                                          const std::string& procedure_name) {
    if (target.address().is_v6()) {
        Elsewhere send;
        {
            const std::lock_guard<std::mutex> lock(handler_mutex_);
            send = elsewhere_;
        }
        return send ? send(target.address(), request_pdu) : std::nullopt;
    }
    constexpr int kN1Retries = 3;
    constexpr auto kT1Timeout = std::chrono::seconds(2);

    // ADR-0758: from here until this function returns, a response with this sequence number is
    // kept for this caller; anything left under the number from before is not its answer.
    {
        const std::lock_guard<std::mutex> lock(response_mutex_);
        pending_responses_.erase(sequence_number);
        awaited_.insert(sequence_number);
    }
    struct StopAwaiting {
        PfcpPeer& peer;
        std::uint32_t sequence_number;
        StopAwaiting(PfcpPeer& p, std::uint32_t seq) : peer(p), sequence_number(seq) {}
        StopAwaiting(const StopAwaiting&) = delete;
        StopAwaiting& operator=(const StopAwaiting&) = delete;
        ~StopAwaiting() {
            const std::lock_guard<std::mutex> lock(peer.response_mutex_);
            peer.awaited_.erase(sequence_number);
            peer.pending_responses_.erase(sequence_number);
        }
    } stop_awaiting(*this, sequence_number);

    for (int attempt = 0; attempt < kN1Retries; ++attempt) {
        {
            std::lock_guard<std::mutex> send_lock(send_mutex_);
            boost::system::error_code ec;
            socket_.send_to(boost::asio::buffer(request_pdu), target, 0, ec);
            if (ec) {
                spdlog::warn("smf: PFCP {} send failed: {}", procedure_name, ec.message());
                continue;
            }
        }

        std::unique_lock<std::mutex> lock(response_mutex_);
        const bool arrived = response_cv_.wait_for(lock, kT1Timeout, [&] {
            return pending_responses_.find(sequence_number) != pending_responses_.end();
        });
        if (!arrived) {
            spdlog::warn(
                "smf: PFCP {} attempt {} timed out, retrying", procedure_name, attempt + 1);
            continue;
        }
        auto pending = std::move(pending_responses_.at(sequence_number));
        pending_responses_.erase(sequence_number);
        lock.unlock();

        if (pending.message_type != expected_response_type) {
            spdlog::warn("smf: PFCP {} got a response with the right sequence number but wrong "
                         "message type, treating as failed",
                         procedure_name);
            return std::nullopt;
        }
        std::size_t offset = 0;
        std::uint16_t ies_length = 0;
        if (const auto request = pfcp_core::decode_header(request_pdu, offset, ies_length)) {
            observe(request->message_type,
                    {request_pdu.begin() + static_cast<std::ptrdiff_t>(offset), request_pdu.end()},
                    pending.seid);
        }
        observe(pending.message_type, pending.ie_bytes, pending.seid);
        return pending.ie_bytes;
    }
    spdlog::warn("smf: PFCP {} exhausted {} retries", procedure_name, kN1Retries);
    return std::nullopt;
}

void PfcpPeer::send_fire_and_forget(const boost::asio::ip::udp::endpoint& target,
                                    const std::vector<std::uint8_t>& pdu) {
    std::lock_guard<std::mutex> send_lock(send_mutex_);
    boost::system::error_code ec;
    socket_.send_to(boost::asio::buffer(pdu), target, 0, ec);
    if (ec) {
        spdlog::warn("smf: PFCP fire-and-forget send failed: {}", ec.message());
    }
}

} // namespace smf
