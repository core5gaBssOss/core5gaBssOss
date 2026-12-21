#pragma once

// The S-CSCF's part in calls and every other request but REGISTER and the reg event package:
// TS 24.229 V19.7.0 5.4.3.1 (originating or terminating), 5.4.3.2, 5.4.3.3, 5.4.5 (release) and
// 5.4.6. No sockets, threads or clock of its own.
//
// Application servers (ADR-0840): the served user's initial filter criteria (filter_criteria.hpp)
// send a request over ISC to each matching AS in priority order before it goes on, with an original
// dialog identifier in our Route entry (5.4.3.4) and P-Served-User (RFC 5502, sescase and
// regstate). An AS that does not answer within as_answer_within, or answers 408 or 5xx before any
// provisional answer, is passed by if its sessionContinue (the default handling) is not false;
// otherwise its answer, or a 408, goes back. The S-CSCF record-routes towards every AS (13 b:
// operator policy).
//
// DISCLOSED, not built:
//   * Services for unregistered users: no iFCs of ORIGINATING_UNREGISTERED or
//     TERMINATING_UNREGISTERED are run, an unregistered user's call gets 480 as before.
//   * A Request-URI an AS changed on the terminating side (e.g. call forwarding) goes to the
//     I-CSCF as it is: no ORIGINATING_CDIV filter criteria, no History-Info.
//   * ServiceInformation of an AS is not put in the body; P-Charging-Function-Addresses (step 8)
//     is not added; access-network-charging-info is kept towards an AS (all of them are taken to
//     be in the trust domain).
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

#include "filter_criteria.hpp"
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
    SharedIfcSets shared_ifc_sets;                    // shared iFC sets by number
    std::chrono::milliseconds as_answer_within{4000}; // then the default handling applies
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
        // A leg between this S-CSCF and an AS, not the served user's own: a registration that
        // ends releases the user's leg, and its BYEs pass here on this one.
        bool as_leg = false;
    };
    struct Odi { // one request's walk through the served user's iFCs (5.4.3.4)
        std::vector<sbi_gen::Ifc> ifcs;
        std::size_t next = 0; // the first not yet run
        bool originating = false;
        bool returned = false; // a request with this identifier came back from the AS
        std::string impu;      // the served user
        Binding binding;
        std::string icid;
        std::string orig_ioi; // as received from the served user's side
        ims_sip::Relay::Clock::time_point expires;
    };
    using Way = ims_sip::Relay::Way;

    int route(resip::SipMessage& m, Way& way);
    int in_dialog(resip::SipMessage& m, const std::string& token, Way& way);
    int originating(resip::SipMessage& m, const std::string& route_user, Way& way);
    int terminating(resip::SipMessage& m, Way& way);
    std::string start_odi(Odi odi);
    int next_step(resip::SipMessage& m, const std::string& odi, Way& way);
    int to_as(resip::SipMessage& m, const std::string& odi, const sbi_gen::Ifc& ifc, Way& way);
    int to_icscf(resip::SipMessage& m, const Odi& odi, Way& way);
    int to_contact(resip::SipMessage& m, const Odi& odi, Way& way);
    Way make_way(const resip::SipMessage& m);
    void edit_answer(resip::SipMessage& response,
                     const std::optional<std::string>& token,
                     std::size_t routes,
                     const Odi& odi);
    std::optional<std::string> take_own_route(resip::SipMessage& m) const;
    std::optional<std::string>
    record(resip::SipMessage& m, const Binding& binding, const std::string& impu, bool as_leg);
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
    std::map<std::string, Odi> odis_;      // by the user part of our Route entry towards an AS
    std::size_t next_icscf_ = 0;
    ims_sip::Relay::Clock::time_point next_sweep_;
};

} // namespace scscf
