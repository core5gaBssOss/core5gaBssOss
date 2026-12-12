// ADR-0758: the SMF's PFCP sequence number fits the header's 3 octets (TS 29.244 7.2.2) and wraps.
// Before the fix it was a 32-bit counter; the header kept its low 24 bits, the UPF echoed those,
// and after 2^24 requests no response matched the value the SMF waited for, so every PFCP request
// timed out (the v0.3.1 qualification run, after 16,777,214 requests). Here the SMF's PfcpPeer
// starts just below the wrap and talks to a stand-in UPF on the loopback that answers every request
// by copying its sequence number into the response (TS 29.244 6.4), as nfs/upf does.

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include "pfcp_core/header.hpp"
#include "pfcp_peer.hpp"

#include <gtest/gtest.h>

namespace {

using boost::asio::ip::udp;

// Answers each Session Modification Request with a Session Modification Response carrying the
// same sequence number and no IEs. A Heartbeat-free, IE-free stand-in: only the header matters
// here.
class EchoUpf {
public:
    EchoUpf() : socket_(ioc_, udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)) {
        thread_ = std::thread([this] { run(); });
    }
    ~EchoUpf() {
        stop_ = true;
        // Asio's synchronous receive_from polls its own non-blocking socket, so neither
        // SO_RCVTIMEO nor close() from this thread wakes it; one datagram does (the same cure as
        // PfcpPeer's destructor, ADR-0357).
        boost::asio::io_context nudge_ioc;
        udp::socket nudge(nudge_ioc, udp::v4());
        const std::uint8_t zero = 0;
        nudge.send_to(boost::asio::buffer(&zero, 1), endpoint());
        thread_.join();
    }
    EchoUpf(const EchoUpf&) = delete;
    EchoUpf& operator=(const EchoUpf&) = delete;

    udp::endpoint endpoint() const { return socket_.local_endpoint(); }

    // Sends a Session Modification Response that answers no request, to the SMF's PFCP port.
    void send_stray_response(std::uint32_t sequence_number) {
        pfcp_core::Header h;
        h.message_type = pfcp_core::MessageType::SessionModificationResponse;
        h.has_seid = true;
        h.seid = 1;
        h.sequence_number = sequence_number;
        const auto bytes = pfcp_core::encode_header(h, 0);
        socket_.send_to(boost::asio::buffer(bytes),
                        udp::endpoint(boost::asio::ip::make_address("127.0.0.1"),
                                      pfcp_core::kSmfCpFunctionPfcpPort));
    }

private:
    void run() {
        while (!stop_) {
            std::vector<std::uint8_t> buf(2048);
            udp::endpoint sender;
            boost::system::error_code ec;
            const auto n = socket_.receive_from(boost::asio::buffer(buf), sender, 0, ec);
            if (ec || n == 0) {
                continue;
            }
            buf.resize(n);
            std::size_t offset = 0;
            std::uint16_t ies_length = 0;
            const auto req = pfcp_core::decode_header(buf, offset, ies_length);
            if (!req || req->message_type != pfcp_core::MessageType::SessionModificationRequest) {
                continue;
            }
            pfcp_core::Header resp;
            resp.message_type = pfcp_core::MessageType::SessionModificationResponse;
            resp.has_seid = true;
            resp.seid = req->seid;
            resp.sequence_number = req->sequence_number; // TS 29.244 6.4: copied from the request
            const auto bytes = pfcp_core::encode_header(resp, 0);
            socket_.send_to(boost::asio::buffer(bytes), sender, 0, ec);
        }
    }

    boost::asio::io_context ioc_;
    udp::socket socket_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

std::vector<std::uint8_t> modification_request(std::uint32_t sequence_number) {
    pfcp_core::Header h;
    h.message_type = pfcp_core::MessageType::SessionModificationRequest;
    h.has_seid = true;
    h.seid = 0x1234;
    h.sequence_number = sequence_number;
    return pfcp_core::encode_header(h, 0);
}

} // namespace

TEST(SmfPfcpSequenceWrap, SequenceNumbersStayWithinThreeOctetsAndWrapToOne) {
    smf::PfcpPeer peer(smf::PfcpPeer::kMaxSequenceNumber - 1);
    EXPECT_EQ(peer.allocate_sequence_number(), 0xFFFFFEu);
    EXPECT_EQ(peer.allocate_sequence_number(), 0xFFFFFFu);
    EXPECT_EQ(peer.allocate_sequence_number(), 1u);
    EXPECT_EQ(peer.allocate_sequence_number(), 2u);
}

TEST(SmfPfcpSequenceWrap, RequestsAcrossTheWrapStillGetTheirResponses) {
    EchoUpf upf;
    smf::PfcpPeer peer(smf::PfcpPeer::kMaxSequenceNumber - 1);
    for (int i = 0; i < 4; ++i) {
        const auto seq = peer.allocate_sequence_number();
        const auto resp = peer.send_request_and_await_response(
            upf.endpoint(),
            modification_request(seq),
            pfcp_core::MessageType::SessionModificationResponse,
            seq,
            "Session Modification (test)");
        EXPECT_TRUE(resp.has_value())
            << "request " << i << " with sequence number " << seq << " got no response";
    }
    EXPECT_EQ(peer.pending_response_count(), 0u);
}

TEST(SmfPfcpSequenceWrap, AResponseNobodyAwaitsIsNotKept) {
    EchoUpf upf;
    smf::PfcpPeer peer;
    upf.send_stray_response(4242);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(peer.pending_response_count(), 0u);
}
