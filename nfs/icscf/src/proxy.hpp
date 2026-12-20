#pragma once

// The I-CSCF as a transaction-stateful SIP proxy: TS 24.229 V19.7.0 5.3.1 (REGISTER), 5.3.2.1 and
// 5.3.2.2 (initial requests towards a served user), RFC 3261 16. No sockets, threads or clock of
// its own, so every branch can be tested.
//
// DISCLOSED, not built:
//   * Originating requests with "orig" in the Route (5.3.2.1A): 501. They come from application
//     servers, which do not exist here yet.
//   * Public service identities (PSI subdomains, wildcarded identities, P-Profile-Key towards the
//     S-CSCF), pres: and im: URIs (416), the transit functionality and BGCF for numbers the HSS
//     does not know (404), overlap signalling, session timers, Resource-Priority, SLF and
//     P-User-Database, and "sos" (emergency) registrations as such.
//   * The TS 29.562 Authorize request has no location-query type. A query without "impi" is one
//     here, as table 6.1.6.2.2-1 asks for "impi" in a (de)registration only. The HSS's plain 403
//     then gives 480: it does not tell a barred user from one without unregistered services.
//   * The I-CSCF does not record-route, so it sees no later request of a dialog: one is refused
//     with 481.
//   * Stricter than 5.3.2.1: a request for another host (more Route entries) is relayed for a
//     trusted sender only, so this is no open relay.

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <resip/stack/SipMessage.hxx>
#include <set>
#include <string>
#include <vector>

#include "hss_client.hpp"
#include "scscf_selector.hpp"

namespace icscf {

class SipSender {
public:
    virtual ~SipSender() = default;
    virtual void send(std::unique_ptr<resip::SipMessage> message) = 0;
    virtual void send_to(std::unique_ptr<resip::SipMessage> message, const resip::Uri& next) = 0;
    virtual void cancel(const resip::Data& transaction_id) = 0;
};

struct ProxyConfig {
    std::vector<std::string> own_uris; // Route entries with one of these hosts and ports are ours
    std::chrono::milliseconds response_timeout{5000}; // silence after which an S-CSCF is given up
    std::chrono::seconds timer_c{185};                // RFC 3261 16.6 step 11: above 3 minutes
    std::size_t max_transactions = 100'000;           // above it, 503
};

class Proxy {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using Job = std::function<void()>;
    using Executor = std::function<bool(Job)>; // false: no room for the job
    using Answered = std::function<void(const std::string& method, int code)>;

    // HSS calls run on `executor`, which must not run a job before it returns. `answered` is told
    // each final answer sent.
    Proxy(ProxyConfig config,
          const ScscfSelector& selector,
          Hss& hss,
          SipSender& sip,
          Executor executor,
          Answered answered = {},
          Now now = Clock::now);

    // A request or response from the SIP stack; `trusted`: its sender is in the trust domain.
    void receive(std::unique_ptr<resip::SipMessage> message, bool trusted);
    void tick();                      // acts on timers that ran out; call it several times a second
    std::size_t transactions() const; // late answers are awaited for 32 s after the final one
    std::size_t reselections() const;

private:
    struct Transaction;
    using Ref = std::shared_ptr<Transaction>;
    struct Timer {
        Clock::time_point at;
        std::weak_ptr<Transaction> transaction;
        bool operator>(const Timer& other) const { return at > other.at; }
    };

    void request(std::unique_ptr<resip::SipMessage> message, bool trusted);
    void cancel(const resip::SipMessage& message);
    void response(const resip::SipMessage& message);
    bool take_own_route(resip::SipMessage& message, bool& orig) const;
    int prepare_register(Transaction& t) const;
    int prepare_initial(Transaction& t) const;
    void start_query(const Ref& t);
    void located(const Ref& t, const tl::expected<Location, HssError>& location);
    void reselect(const Ref& t, int give_up_code);
    void choose(const Ref& t, int none_left_code);
    void forward(const Ref& t, const std::string& server_name, bool reselected);
    void relay(const Ref& t);
    void launch(const Ref& t,
                std::unique_ptr<resip::SipMessage> message,
                const std::optional<std::string>& next_hop);
    void answer(const Ref& t, int code);
    void pass_back(const Ref& t, const resip::SipMessage& message);
    void finish(const Ref& t, int code);
    void reply(const resip::SipMessage& request, int code);
    void arm(const Ref& t, std::chrono::milliseconds delay);

    ProxyConfig config_;
    const ScscfSelector& selector_;
    Hss& hss_;
    SipSender& sip_;
    Executor executor_;
    Answered answered_;
    Now now_;
    std::vector<resip::Uri> own_;

    mutable std::mutex mutex_; // guards everything below; never held across an HSS call
    std::map<resip::Data, Ref> by_server_id_;
    std::map<resip::Data, Ref> by_branch_;
    std::priority_queue<Timer, std::vector<Timer>, std::greater<>> timers_;
    std::size_t reselections_ = 0;
};

} // namespace icscf
