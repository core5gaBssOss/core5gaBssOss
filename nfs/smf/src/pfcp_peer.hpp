#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "pfcp_core/header.hpp"

// Private to nfs/smf -- not shared with any other NF, per CLAUDE.md's "no NF includes another NF's
// private headers" rule.
//
// A real, persistent, bidirectional PFCP peer -- SMF's single PFCP socket, bound to a stable,
// well-known port (pfcp_core::kSmfCpFunctionPfcpPort) so UPF can reach it for an unsolicited
// message (real TS 29.244 Sx Session Report Request, ADR-0049's quota-consumption-tracking turn),
// not just per-call ephemeral sockets the way this project's earlier PFCP work (ADR-0041/ADR-0042)
// used -- those could only ever receive a *response* to something SMF itself sent, never an
// unsolicited message. Replaces send_pfcp_request_and_await_response's old per-call
// io_context+socket (nfs/smf/src/main.cpp) with one long-lived socket shared by every PFCP call
// site (Association Setup, Session Establishment, and now Session Report handling).
//
// One dedicated receive thread owns the actual blocking socket read, dispatching each datagram by
// message type: a Response matching an outstanding request's sequence number is handed to that
// caller (condition_variable-based handoff, keyed by sequence number -- unique per logical request
// via allocate_sequence_number(), so no type+seqnum collision is possible across different calls);
// an unsolicited Session Report Request is handed to the caller-supplied handler.

namespace smf {

class PfcpPeer {
public:
    using SessionReportHandler = std::function<void(const pfcp_core::Header& header,
                                                    const std::vector<std::uint8_t>& ie_bytes,
                                                    const boost::asio::ip::udp::endpoint& sender)>;
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #107, ADR-0087): same shape as
    // SessionReportHandler above -- Sx Node Report Request (TS 29.244 §7.4.5.1) is the other real
    // message this project's own N4/Sxc interface has that's genuinely UP-function-initiated.
    using NodeReportHandler = std::function<void(const pfcp_core::Header& header,
                                                 const std::vector<std::uint8_t>& ie_bytes,
                                                 const boost::asio::ip::udp::endpoint& sender)>;

    // Binds the persistent socket to 0.0.0.0:kSmfCpFunctionPfcpPort (or, ADR-0859, to
    // `local`, the SMF's pfcp_bind_address and pfcp_bind_port) and starts the receive-
    // dispatch thread immediately -- with no session-report handler set yet (set_session_report_
    // handler below installs one). The handler isn't a constructor parameter: it very often needs
    // to capture this same PfcpPeer by reference (to call send_fire_and_forget for the ack), which
    // would otherwise be a reference to a not-yet-constructed object -- the setter sidesteps that
    // entirely. A Session Report Request arriving before a real handler is installed (possible in
    // principle, harmless in practice given how this project starts up) is simply logged and
    // dropped by the default handler.
    PfcpPeer();
    // ADR-0758: as above, with the first sequence number given (1..kMaxSequenceNumber), so a test
    // can start just below the 24-bit wrap.
    explicit PfcpPeer(std::uint32_t first_sequence_number);
    explicit PfcpPeer(const boost::asio::ip::udp::endpoint& local,
                      std::uint32_t first_sequence_number = 1);
    ~PfcpPeer();

    // Stops and joins the receive thread: no handler runs after it returns. Idempotent; call it
    // from the thread that owns this peer. ADR-0789: main() calls it after closing the queues the
    // session-report handler feeds, so the handler cannot enqueue into a destroyed queue.
    void stop();

    // TS 29.244 7.2.2: the PFCP header carries a 3-octet Sequence Number.
    static constexpr std::uint32_t kMaxSequenceNumber = 0xFFFFFF;

    PfcpPeer(const PfcpPeer&) = delete;
    PfcpPeer& operator=(const PfcpPeer&) = delete;

    // Thread-safe; may be called any time after construction, including from a different thread
    // than the one that constructed this peer.
    void set_session_report_handler(SessionReportHandler handler);
    void set_node_report_handler(NodeReportHandler handler);

    // ADR-0924: requests to an IPv6 address are not for a UPF of this SMF, which are IPv4 here.
    // `send` gets their PDU and gives the IEs of the answer, or none.
    using Elsewhere = std::function<std::optional<std::vector<std::uint8_t>>(
        const boost::asio::ip::address& target, const std::vector<std::uint8_t>& request_pdu)>;
    void set_elsewhere(Elsewhere send);

    // ADR-1048: sees each request to a UPF with its answer, once the answer is there, and each
    // report of a UPF. `cp_seid` is this SMF's SEID of the session, from the answer or the report;
    // nullopt for a message about no session. Set it before the first message.
    using Observer = std::function<void(pfcp_core::MessageType type,
                                        const std::vector<std::uint8_t>& ies,
                                        std::optional<std::uint64_t> cp_seid)>;
    void set_observer(Observer observer);

    // What the answer to a UPF's Heartbeat Request says (TS 29.244 6.2.2): the same time as the
    // SMF's own requests. Until it is set, the time this peer was made.
    void set_recovery_time_stamp(std::time_t started_at) { started_at_ = started_at; }

    // Allocates a fresh sequence number for a new logical request. Thread-safe; every call site
    // gets a genuinely unique value now that one shared socket serves every concurrent caller
    // (unlike the old per-call-socket code, which could safely hardcode sequence_number=1
    // everywhere since each call had its own private socket).
    //
    // ADR-0758: the value fits the header's 3 octets, 1..kMaxSequenceNumber, wrapping back to 1.
    // TS 29.244 6.4 asks only that it be unique per outstanding request; 2^24 - 1 values are far
    // more than the requests ever outstanding at once. Before ADR-0758 it was a 32-bit counter: the
    // header kept its low 24 bits, the response came back with those, and after 2^24 requests no
    // response matched the 32-bit value awaited -- every PFCP request timed out (the v0.3.1
    // qualification run, after 16,777,214 requests).
    std::uint32_t allocate_sequence_number();

    // Responses held for a waiting caller (ADR-0758: a response nobody waits for is dropped, so
    // this stays bounded). For tests.
    std::size_t pending_response_count();

    // Sends request_pdu to target and waits for a response matching expected_response_type +
    // sequence_number, retrying (T1=2s, N1=3 attempts per TS 29.244 §6.4 -- unchanged from the
    // prior per-call-socket implementation's own choices) before giving up. Thread-safe: multiple
    // callers may have outstanding requests concurrently.
    std::optional<std::vector<std::uint8_t>>
    send_request_and_await_response(const boost::asio::ip::udp::endpoint& target,
                                    const std::vector<std::uint8_t>& request_pdu,
                                    pfcp_core::MessageType expected_response_type,
                                    std::uint32_t sequence_number,
                                    const std::string& procedure_name);

    // Sends a PDU without waiting for anything back -- used to acknowledge an unsolicited request
    // (e.g. a Session Report Response) from within the SessionReportHandler.
    void send_fire_and_forget(const boost::asio::ip::udp::endpoint& target,
                              const std::vector<std::uint8_t>& pdu);

private:
    void receive_loop();
    void observe(pfcp_core::MessageType type,
                 const std::vector<std::uint8_t>& ies,
                 std::optional<std::uint64_t> cp_seid);
    void answer_heartbeat(const pfcp_core::Header& request,
                          const boost::asio::ip::udp::endpoint& sender);

    boost::asio::io_context ioc_;
    boost::asio::ip::udp::socket socket_;
    std::mutex handler_mutex_;
    SessionReportHandler on_session_report_request_;
    NodeReportHandler on_node_report_request_;
    Elsewhere elsewhere_;
    Observer observer_;
    std::thread receive_thread_;
    std::atomic<bool> stop_{false};
    std::atomic<std::time_t> started_at_{std::time(nullptr)};
    std::atomic<std::uint32_t> next_sequence_number_{1};

    std::mutex send_mutex_; // guards socket_.send_to against concurrent callers
    std::mutex response_mutex_;
    std::condition_variable response_cv_;
    struct PendingResponse {
        pfcp_core::MessageType message_type{};
        std::vector<std::uint8_t> ie_bytes;
        std::optional<std::uint64_t> seid; // of the header
    };
    std::unordered_map<std::uint32_t, PendingResponse> pending_responses_;
    // ADR-0758: sequence numbers a caller is waiting on; only their responses are kept.
    std::unordered_set<std::uint32_t> awaited_;
};

} // namespace smf
