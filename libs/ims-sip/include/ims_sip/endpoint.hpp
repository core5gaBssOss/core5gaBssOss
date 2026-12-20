#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <resip/stack/SipMessage.hxx>
#include <resip/stack/Uri.hxx>
#include <string>
#include <vector>

namespace ims_sip {

struct EndpointConfig {
    std::string name;    // shown in logs
    std::string address; // a literal IPv4 or IPv6 address
    std::uint16_t port = 5060;
    bool udp = true;
    bool tcp = true; // RFC 3261 18: every element implements both; a large request moves to TCP
    // Messages waiting for the handler. Above 80 % the stack itself answers new requests with 503
    // and a Retry-After, so a slow handler cannot grow the queue without limit.
    std::uint32_t max_queued_messages = 10'000;
};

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
    void cancel(const resip::Data& transaction_id);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ims_sip
