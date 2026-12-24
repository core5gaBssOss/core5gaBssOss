// ADR-0459: an accepted SCTP association must not inherit the listener's SO_RCVTIMEO.
//
// The AMF puts a 500 ms receive timeout on its NGAP listener so its accept loop can poll for
// shutdown (ADR-0394). Linux copies that option to every accepted socket, and receive() reports a
// timeout as "nothing came back" -- so the AMF tore down any gNB association that was idle for
// 500 ms. Found as a TSan-only failure of AmfNgapTestGnb.FullN2HandoverRelayThroughExecution-
// AndSourceRelease: the target gNB sat idle while the UE registered, the AMF logged "gNB
// association closed" ~500 ms after its NGSetup, and the handover found no target.
//
// This drives the library directly: a listener with a short poll timeout, a client that stays
// quiet for several times that, then sends. The accepted side must still receive the message.

#include <chrono>
#include <cstdint>
#include <optional>
#include <thread>
#include <vector>

#include "ngap_core/sctp_socket.hpp"
#include "ss7_core/sctp_socket.hpp"

#include <gtest/gtest.h>

namespace {

constexpr const char* kAddress = "127.0.0.1";
constexpr std::uint16_t kPort = 38499; // clear of the AMF's 38412 used by the NGAP suites

} // namespace

TEST(SctpAcceptTimeout, AnAcceptedAssociationDoesNotInheritTheListenersPollTimeout) {
    ngap_core::SctpSocket listener;
    listener.bind_and_listen(kAddress, kPort);
    listener.set_receive_timeout(std::chrono::milliseconds(100));

    std::thread client_thread([] {
        ngap_core::SctpSocket client;
        client.connect(kAddress, kPort);
        // Idle for 5x the listener's poll interval before saying anything.
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        client.send({0x01, 0x02, 0x03});
        std::this_thread::sleep_for(std::chrono::milliseconds(200)); // let it be read
    });

    std::optional<ngap_core::SctpSocket> accepted;
    for (int attempt = 0; attempt < 50 && !accepted.has_value(); ++attempt) {
        accepted = listener.accept_or_timeout();
    }
    ASSERT_TRUE(accepted.has_value()) << "the client never connected";

    const auto received = accepted->receive();
    client_thread.join();
    EXPECT_EQ(received, (std::vector<std::uint8_t>{0x01, 0x02, 0x03}))
        << "receive() returned before the client spoke -- the accepted socket inherited the "
           "listener's receive timeout";
}

// ADR-0882: messages sent one after the other arrive one after the other, not each after the peer's
// delayed acknowledgement (200 ms) of the one before.
template <typename Socket>
std::chrono::milliseconds time_for_three_messages(bool from_the_acceptor) {
    Socket listener;
    listener.bind_and_listen(kAddress, kPort);
    std::optional<Socket> accepted;
    std::thread acceptor([&] { accepted.emplace(listener.accept()); });
    Socket client;
    client.connect(kAddress, kPort);
    acceptor.join();
    auto& sender = from_the_acceptor ? *accepted : client;
    auto& receiver = from_the_acceptor ? client : *accepted;
    const auto start = std::chrono::steady_clock::now();
    for (std::uint8_t i = 1; i <= 3; ++i) {
        sender.send({i});
    }
    for (std::uint8_t i = 1; i <= 3; ++i) {
        EXPECT_EQ(receiver.receive(), std::vector<std::uint8_t>{i});
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 start);
}

TEST(SctpNoDelay, MessagesDoNotWaitForAcknowledgements) {
    using namespace std::chrono_literals;
    EXPECT_LT(time_for_three_messages<ngap_core::SctpSocket>(false), 50ms);
    EXPECT_LT(time_for_three_messages<ngap_core::SctpSocket>(true), 50ms);
    EXPECT_LT(time_for_three_messages<ss7_core::SctpSocket>(false), 50ms);
    EXPECT_LT(time_for_three_messages<ss7_core::SctpSocket>(true), 50ms);
}
