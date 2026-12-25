#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <resip/stack/Uri.hxx>
#include <string>
#include <vector>

namespace ims_sip {

// The protected ports of a P-CSCF (TS 33.203 7.1), beside its unprotected port. Requests arrive at
// `server`. Over TCP the answer takes the same connection; over UDP it leaves from the client port
// of the security associations that protected the request and goes to the port in the UE's Via, so
// an "rport" there is dropped (TS 24.229 5.2.2.2 item 3d).
struct ProtectedPorts {
    std::uint16_t server = 0;
    std::vector<std::uint16_t> clients;
    // Called on the stack's thread with the source of a UDP request. nullopt: it has no security
    // association and is dropped.
    std::function<std::optional<std::uint16_t>(const std::string& ip, std::uint16_t port)>
        client_for;
    // The same for requests to a UE, by its address and protected server port: such a
    // request has a topmost Via with the address and port of `server`, where its answers arrive,
    // and is sent from the port this returns, over TCP on a connection from there. nullopt: it is
    // dropped.
    std::function<std::optional<std::uint16_t>(const std::string& ip, std::uint16_t port)>
        client_towards;
};

struct EndpointConfig {
    std::string name;    // shown in logs
    std::string address; // a literal IPv4 or IPv6 address
    std::uint16_t port = 5060;
    bool udp = true;
    bool tcp = true; // RFC 3261 18: every element implements both; a large request moves to TCP
    // Messages waiting for the handler. Above 80 % the stack itself answers new requests with 503
    // and a Retry-After, so a slow handler cannot grow the queue without limit.
    std::uint32_t max_queued_messages = 10'000;
    std::optional<ProtectedPorts> protected_ports = std::nullopt;
};

struct Source { // of a received message
    std::string ip;
    std::uint16_t port = 0;
    std::uint16_t local_port = 0; // where it arrived
};
Source source_of(const resip::SipMessage& message);

// One SIP listening point with its RFC 3261 transaction layer. reSIProcate runs on one thread, the
// handler on a second one, in order of arrival; it must hand slow work (SBI calls) elsewhere.
class Endpoint {
public:
    // A request starting a server transaction, or a response (the stack makes a 408 or 503 itself
    // when a request times out or cannot be sent). Every request except ACK must be answered.
    using Handler = std::function<void(std::unique_ptr<resip::SipMessage>)>;

    // Binds and starts. Throws std::runtime_error if the address or port cannot be used.
    Endpoint(const EndpointConfig& config, Handler handler);
    ~Endpoint(); // stops; the handler is not called any more
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    // Thread-safe. A request is routed by its topmost Route, then its Request-URI.
    void send(std::unique_ptr<resip::SipMessage> message);
    void send_to(std::unique_ptr<resip::SipMessage> message, const resip::Uri& next_hop);
    // Sends a CANCEL for an INVITE this endpoint sent, named by the transaction ID of its topmost
    // Via; waits for a provisional response first if none has come (RFC 3261 9.1).
    void cancel(const resip::Data& transaction_id, const resip::Tokens* reasons = nullptr);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ims_sip
