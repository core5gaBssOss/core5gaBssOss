#pragma once

// The S-CSCF's part in calls and every other request but REGISTER and the reg event package:
// TS 24.229 V19.7.0 5.4.3.1 (originating or terminating), 5.4.3.2, 5.4.3.3, 5.4.5 (release) and
// 5.4.6. No sockets, threads or clock of its own.
//
// DISCLOSED, not built:
//   * Application servers: no initial filter criteria, so no services (call forwarding, barring,
//     announcements) and nothing for unregistered users (480).
//   * Only users of the home network: a request for another domain gets 404 (no IBCF, no transit),
//     as does a number the HSS does not know (no ENUM, no BGCF towards the telephone network).
//   * A user with several phones: only one rings, the one with the highest q value, then the one
//     registered for the longest time to come. No forking.
//   * Checking the service asked for against the subscription (P-Preferred-Service is removed),
//     privacy services, GRUUs, number verification (STIR), priority, session timers, signalling
//     logging, TS 23.380 restoration, roaming (TRF, "iotl"), and charging.

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "ims_sip/dialog.hpp"
#include "ims_sip/relay.hpp"
#include "registrar.hpp"

namespace scscf {

class CallSip {
public:
    using Message = std::unique_ptr<resip::SipMessage>;
    virtual ~CallSip() = default;
    virtual void send(Message message) = 0; // by its Route or Request-URI, or a response
    virtual void send_to(Message request, const resip::Uri& next) = 0;
    virtual void cancel(const resip::Data& branch, const resip::Tokens* reasons) = 0;
};

struct CallsConfig {
    std::string server_name;
    std::string route_uri;    // where this instance receives SIP
    std::string home_network; // the IOIs, and the domain whose users the I-CSCF finds
    std::vector<std::string> icscfs;
    std::size_t max_transactions = 100'000;
    std::size_t max_dialogs = 1'000'000;
};

class Calls {
public:
    using Message = CallSip::Message;
    using Answered = std::function<void(const std::string& method, int code)>;

    Calls(CallsConfig config,
          const Registrar& registrar,
          CallSip& sip,
          Answered answered = {},
          ims_sip::Relay::Now now = ims_sip::Relay::Clock::now);

    void request(Message message);                    // from the trust domain
    bool response(const resip::SipMessage& response); // false: not to a request sent here
    // Ends the calls of registrations that ended (5.4.1.4, 5.4.1.5, 5.4.5.1.2A). Returns how many.
    std::size_t changed(const Change& change);
    void tick();
    std::size_t dialogs() const;

private:
    struct Entry { // a served user's part in a dialog
        ims_sip::Dialog dialog;
        std::string impi;
        std::string contact_id;
        std::string impu;
        bool call = false;
        std::optional<ims_sip::Relay::Clock::time_point> released; // by this S-CSCF
    };
    using Way = ims_sip::Relay::Way;

    int route(resip::SipMessage& m, Way& way);
    int in_dialog(resip::SipMessage& m, const std::string& token, Way& way);
    int originating(resip::SipMessage& m, const std::string& route_user, Way& way);
    int terminating(resip::SipMessage& m, Way& way);
    std::optional<std::string> take_own_route(resip::SipMessage& m) const;
    std::optional<std::string>
    record(resip::SipMessage& m, const Binding& binding, const std::string& impu);
    resip::NameAddr own_route(const std::string& token) const;
    void add_sip_identity(resip::SipMessage& m) const;
    std::optional<Binding> contact_of(const std::string& impu) const;
    void refuse(const resip::SipMessage& request, int code);

    CallsConfig config_;
    const Registrar& registrar_;
    CallSip& sip_;
    Answered answered_;
    ims_sip::Relay::Now now_;
    std::vector<resip::Uri> own_;
    std::vector<resip::Uri> icscfs_;

    mutable std::mutex mutex_; // the registrar's is taken inside it
    ims_sip::Relay relay_;
    std::map<std::string, Entry> dialogs_; // by the user part of our Record-Route entry
    std::size_t next_icscf_ = 0;
    ims_sip::Relay::Clock::time_point next_sweep_;
};

} // namespace scscf
