#pragma once

// ADR-1104: the data channels of IMS calls (TS 26.114 V19 6.2.10): SCTP (RFC 9260) in DTLS (RFC
// 8261, RFC 8841) over UDP. Which streams there are, the SDP says (RFC 8864), so there is no DCEP.
//
// DISCLOSED: no ICE. Both ends are ICE Lite (TS 26.114 6.2.10.1) and send no checks; a phone with
// full ICE, whose checks need an answer, is not supported. IPv4 only. All associations of a
// process run on one thread.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct ssl_ctx_st; // of OpenSSL
struct ssl_st;

namespace data_channel {

// A key and a certificate that it signs itself, made for this run: the SDP has its fingerprint.
class Certificate {
public:
    Certificate(); // throws std::runtime_error
    ~Certificate();
    Certificate(const Certificate&) = delete;
    Certificate& operator=(const Certificate&) = delete;
    const std::string& fingerprint() const { return fingerprint_; } // "SHA-256 AB:CD:..."
    void use_in(ssl_ctx_st* context) const; // also for TLS. Throws std::runtime_error

private:
    friend class Engine;
    struct Keys;
    std::unique_ptr<Keys> keys_;
    std::string fingerprint_;
};

// Whether the other end of `connection` has a certificate with one of these fingerprints, each with
// SHA-256, SHA-384 or SHA-512 (RFC 8122).
bool is_known(const ssl_st* connection, const std::vector<std::string>& fingerprints);

struct Address {
    std::string ip; // IPv4
    std::uint16_t port = 0;
    bool operator==(const Address&) const = default;
};

// RFC 8831 6.4.
enum class Kind : std::uint32_t { Text = 51, Binary = 53, Text_empty = 56, Binary_empty = 57 };

struct Message {
    std::uint16_t stream = 0;
    std::uint32_t kind = static_cast<std::uint32_t>(Kind::Binary); // PPID, passed on as it is
    std::string data;
};

// How a stream is sent, a=dcmap of RFC 8864. At most one of the two limits.
struct Delivery {
    bool ordered = true;
    std::optional<std::uint32_t> most_retries;
    std::optional<std::uint32_t> longest_ms;
};

enum class State { Waiting, Up, Down };

// All functions may be called from any thread. Callbacks come from the thread of the engine, and
// may call functions of the engine.
class Engine {
public:
    using Id = std::uint64_t;
    struct Settings {
        std::size_t most_octets = 262144;       // of a message; RFC 8841 6.1: 64 kB if not said
        std::size_t most_waiting = 1048576;     // octets that wait for a slow receiver
        std::chrono::seconds longest_setup{30}; // then it is Down
        std::chrono::seconds heartbeat{15};     // of SCTP; without answers it is Down
    };
    struct Peer {
        Address at;
        std::uint16_t sctp_port = 5000;
        std::vector<std::string> fingerprints; // one of them must be right
    };
    struct Callbacks {
        std::function<void(Message)> message;
        std::function<void(State)> state; // Up once, then Down once
    };

    explicit Engine(const Certificate& certificate) : Engine(certificate, Settings{}) {}
    Engine(const Certificate& certificate, Settings settings);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // One end at `own`; nothing: the port is not free. It waits until connect() names the peer.
    std::optional<Id> open(const Address& own, std::uint16_t sctp_port, Callbacks callbacks);
    // `active`: this end starts DTLS (a=setup:active). Once.
    void connect(Id id, Peer peer, bool active);
    void set_delivery(Id id, std::uint16_t stream, Delivery delivery);
    // Waits for the peer if it must. A message too many is dropped and logged.
    void send(Id id, Message message);
    void close(Id id);

    std::size_t waiting(Id id) const; // octets that send() still holds

    // UDP packets as they are (TS 23.228 AC.6, "UDP Proxy"): what its peer sends to one relay
    // leaves from the other one to the peer of that.
    std::optional<Id> open_relay(const Address& own);
    void connect_relay(Id id, const Address& peer);
    void join_relays(Id one, Id other);

    std::uint64_t octets(Id id) const; // of messages or packets, both ways; 0: not there

private:
    struct Core;
    std::shared_ptr<Core> core_;
};

} // namespace data_channel
