#pragma once

// The P-CSCF's part in a registration: TS 24.229 V19.7.0 5.2.2.1, 5.2.2.2 (IMS AKA) and 5.2.5.1,
// with the set-up of security associations of TS 33.203 V19.1.0 clause 7. No sockets, threads or
// clock of its own.
//
// DISCLOSED, not built:
//   * Only "ipsec-3gpp". SIP digest, TLS, GIBA and NASS-IMS bundled authentication: a REGISTER
//     without sec-agree gets 421, one without an acceptable proposal 488.
//   * The P-CSCF is in the home network of every user: one list of I-CSCFs, no IBCF, no ATCF, no
//     roaming ("iotl", "+g.3gpp.thig-path").
//   * No NAT between UE and P-CSCF (UDP-encapsulated tunnel mode of TS 33.203 annex M), no
//     multiple registration flows (RFC 5626 "reg-id"), media plane security, priority or emergency
//     registrations.
//   * A protected REGISTER whose Via holds a name in place of the UE's address gets 400: the name
//     is not resolved (33.203 7.1 rule 2).
//   * A challenge to a REGISTER that itself answered a challenge is passed on as 403: the UE holds
//     no keys with which it could read it, and its SPIs are in use until the old set has ended.

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/NameAddr.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "associations.hpp"
#include "ims_sip/endpoint.hpp"

namespace pcscf {

class Sip {
public:
    virtual ~Sip() = default;
    virtual void to_ue(std::unique_ptr<resip::SipMessage> response) = 0;
    virtual void to_core(std::unique_ptr<resip::SipMessage> response) = 0;
    virtual void to_core(std::unique_ptr<resip::SipMessage> request, const resip::Uri& next) = 0;
    // A request routed by its Route header or Request-URI.
    virtual void route_to_core(std::unique_ptr<resip::SipMessage> request) = 0;
    // A request to the protected server port of a UE (ims_sip::ProtectedPorts::client_towards).
    virtual void to_ue(std::unique_ptr<resip::SipMessage> request, const resip::Uri& ue) = 0;
    virtual void cancel_to_core(const resip::Data& branch, const resip::Tokens* reasons) = 0;
    virtual void cancel_to_ue(const resip::Data& branch, const resip::Tokens* reasons) = 0;
};

struct RegisterConfig {
    std::uint16_t protected_port = 0;
    std::string core_uri;        // our SIP URI towards the core, for Path
    std::string visited_network; // P-Visited-Network-ID
    std::string network;         // type 1 orig-ioi
    std::vector<std::string> icscfs;
    std::vector<Algorithms> algorithms;
    std::chrono::milliseconds response_timeout{
        8000};                              // silence after which the next I-CSCF is tried
    std::size_t max_transactions = 100'000; // above it, 503
};

// What a UE has registered through this P-CSCF.
struct Registration {
    struct Identity {
        std::chrono::steady_clock::time_point expires;
        resip::NameAddrs associated; // P-Associated-URI; the first is the default identity
        std::string flow_token;      // the user part of our Path entry for it
    };
    std::string contact;
    std::string flow_token;                     // of the last REGISTER
    std::map<std::string, Identity> identities; // by the registered public identity
    resip::NameAddrs service_route;
    std::string home_network;       // type 1 term-ioi
    std::string charging_functions; // P-Charging-Function-Addresses; may be empty
};

// A UE as the calls see it.
struct UeRef {
    std::string impi;
    std::string ip;
    bool operator==(const UeRef&) const = default;
};

// The registration state of a user, as the S-CSCF reports an end of it (5.2.5.2).
struct EndedIdentity {
    std::string impu;
    std::optional<std::string> contact; // nullopt: for all contacts
};

class RegisterProxy {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using Answered = std::function<void(const std::string& method, int code)>;

    RegisterProxy(RegisterConfig config,
                  Associations& associations,
                  Sip& sip,
                  Answered answered = {},
                  Now now = Clock::now);

    // After every successful registration, with the longest time it lasts. It must not call back.
    using Registered = std::function<void(
        const std::string& impi, const Registration&, std::chrono::seconds life)>;
    void on_registered(Registered observer) { registered_ = std::move(observer); }

    void from_ue(std::unique_ptr<resip::SipMessage> message); // a REGISTER
    void from_core(const resip::SipMessage& response);
    void ended_by_network(const std::string& impi, const std::vector<EndedIdentity>& ended);
    void tick(); // acts on timers that ran out; call it several times a second

    std::optional<Registration> registration(const std::string& impi,
                                             const std::string& ue_ip) const;
    std::size_t registrations() const;
    bool registered(const std::string& impi) const;

    struct Sender {
        UeRef ue;
        Mechanisms server_list; // what its Security-Verify must repeat
    };
    // Who sent a request over a security association. The association counts as used.
    std::optional<Sender> sender(const std::string& ip, std::uint16_t port);
    std::optional<UeRef> by_flow_token(const std::string& token) const;
    // Where requests to this UE go; 0: it cannot be reached.
    std::uint16_t server_port(const UeRef& ue) const;
    std::size_t security_associations() const; // sets of them

private:
    struct Transaction;
    using Ref = std::shared_ptr<Transaction>;
    using Ue = std::pair<std::string, std::string>; // private identity, address

    void request(std::unique_ptr<resip::SipMessage> message);
    void forget(const Registration::Identity& identity);
    int prepare(Transaction& t);
    int check_unprotected(Transaction& t, const Mechanisms& offered);
    int check_protected(Transaction& t, const Mechanisms& offered);
    std::string flow_token(const Transaction& t) const;
    void forward(const Ref& t);
    void response(const resip::SipMessage& message);
    void challenged(const Ref& t, std::unique_ptr<resip::SipMessage> message);
    void succeeded(const Ref& t, const resip::SipMessage& message);
    void refuse(const Ref& t, int code);
    void pass_back(std::unique_ptr<resip::SipMessage> message);
    std::unique_ptr<resip::SipMessage> make_response(const resip::SipMessage& request,
                                                     int code) const;
    void count(const std::string& method, int code) const;

    RegisterConfig config_;
    Associations& associations_;
    Sip& sip_;
    Answered answered_;
    Registered registered_;
    Now now_;
    std::vector<resip::Uri> icscfs_;
    std::vector<std::uint8_t> token_key_;

    mutable std::mutex mutex_; // guards everything below and associations_
    std::map<resip::Data, Ref> by_branch_;
    std::map<Ue, Registration> registrations_;
    std::map<std::string, Ue> by_token_;
    std::size_t first_icscf_ = 0;
    Clock::time_point next_sweep_;
};

} // namespace pcscf
