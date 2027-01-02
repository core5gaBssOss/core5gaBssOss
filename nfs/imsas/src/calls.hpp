#pragma once

// ADR-0920: the IMS AS on ISC (TS 24.229 V19.7.0 5.7, TS 23.228 V19.8.0 AD.2.5.2): it stays in the
// path of its users' calls as a proxy and sees when a data channel is opened or closed.
//
// A channel is established when both sides agreed on it and the call is answered, and released when
// a later agreement has it no more, or the call ends. Each side of a call that this IMS AS serves
// is a call of its own here, so an event is reported for the user it was subscribed for.
//
// ADR-1105: it can also offer media of its own to one side of a call, and start a call itself (TS
// 23.228 AG.2). From then on that side has one more media description than the other knows of; what
// passes is changed so that both see a call that fits (own_media.hpp), and the CSeq numbers of the
// requests towards it go up by those that were sent here.
//
// DISCLOSED: calls are held in memory, and one whose BYE never comes stays until the restart. A
// session description inside a multipart body is not read.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <set>
#include <string>
#include <vector>

#include "channels.hpp"
#include "events.hpp"
#include "ims_sip/dialog.hpp"
#include "ims_sip/relay.hpp"
#include "own_media.hpp"

namespace imsas {

class Sip {
public:
    using Message = std::unique_ptr<resip::SipMessage>;
    virtual ~Sip() = default;
    virtual void send(Message message) = 0; // by its Route or Request-URI, or a response
    virtual void cancel(const resip::Data& branch, const resip::Tokens* reasons) = 0;
};

// The session description of a message, and another one in its place.
std::optional<std::string> sdp_of(const resip::SipMessage& m);
void set_sdp(resip::SipMessage& m, const std::string& sdp);

struct CallsConfig {
    std::string route_uri; // where this AS receives SIP
    // ADR-0925: data channels need the DCSF's consent (control.hpp). It is asked about the offers
    // in requests, so an offer in a response loses its data channels here.
    bool controlled = false;
    std::size_t max_calls = 100'000;
    std::size_t max_transactions = 100'000;
};

class Calls {
public:
    using Message = Sip::Message;
    using Report = std::function<void(const Happening&)>;

    Calls(CallsConfig config,
          Sip& sip,
          Report report,
          ims_sip::Relay::Now now = ims_sip::Relay::Clock::now);

    // From the S-CSCF, but no REGISTER. `session`: the ID for a call that it starts, empty for a
    // new one.
    void request(Message message, const std::string& session = {});
    bool response(const resip::SipMessage& response); // false: not to a request sent here
    void tick();
    std::size_t size() const;

    struct Known {
        Happening about; // all but the event and the applications
        bool originating = true;
        std::set<Channel> open;
    };
    // The call a request within a dialog belongs to, by our entry on its Route.
    std::optional<Known> call_of(const resip::SipMessage& request) const;
    // The channels that are open, as ..._ESTABLISHMENT: of one user, or of all.
    std::vector<Happening> open(const std::optional<std::string>& user) const;

    // --- of this IMS AS itself ---
    using Changes = std::map<std::string, std::optional<std::string>>; // own_media.hpp
    struct Outcome {
        int code = 0; // the final response; 491: try again in a moment; 481: the call is over
        // By the ID of our descriptions: what the side said, and its address.
        std::map<std::string, std::string> media = {};
        std::string session = {}; // what stands before its media
    };
    using Done = std::function<void(const Outcome&)>;
    std::optional<Known> known(const std::string& session) const;
    // Offers these descriptions to the served user of this call, or to the other side.
    void offer(const std::string& session, bool to_served, const Changes& changes, Done done);
    // A call from here to `to`, as if `from` called; `via`: the S-CSCF of `to`.
    void start(const std::string& session,
               const std::string& from,
               const std::string& to,
               const resip::Uri& via,
               const Changes& media,
               Done done);
    bool stop(const std::string& session); // such a call; false: there is none
    // Told when a call ends, or when a side closes one of our descriptions (`media`).
    struct Ended {
        std::string session;
        std::string media = {}; // empty: the whole call
        bool by_served = false;
    };
    void on_ended(std::function<void(const Ended&)> tell) { tell_ended_ = std::move(tell); }

private:
    using Party = ims_sip::Dialog::Party;
    struct Call {
        Happening about; // all but the event and the applications
        bool originating = true;
        std::set<Channel> agreed;
        std::set<Channel> open;
        bool answered = false;
        std::optional<ims_sip::Dialog> dialog;
        SideSdp caller, callee;
        std::uint32_t to_caller = 0, to_callee = 0; // requests of our own towards them
        // An offer that passes, until its final response and, of an INVITE, its ACK.
        std::optional<ims_sip::Relay::Clock::time_point> passing;
        bool offering = false;                         // one of our own is open
        std::map<std::string, std::set<Channel>> ours; // by the ID of our descriptions
        bool own_call = false;                         // started here: there is no caller

        SideSdp& sdp(Party party) { return party == Party::kCaller ? caller : callee; }
        std::uint32_t& added(Party to) { return to == Party::kCaller ? to_caller : to_callee; }
    };
    struct Own { // a transaction of our own
        std::string session;
        Party to = Party::kCallee;
        std::unique_ptr<resip::SipMessage> invite;
        std::set<std::string> ids;
        Done done;
        std::unique_ptr<resip::SipMessage> ack; // for a 2xx that comes again
        ims_sip::Relay::Clock::time_point until;
    };
    static Party other(Party party) {
        return party == Party::kCaller ? Party::kCallee : Party::kCaller;
    }
    static std::optional<std::string>
    pass(Call& call, Party from, const std::string& sdp, bool offer);
    bool own_response(const resip::SipMessage& response);
    void own_request(Message message, const std::string& token); // within a call from here
    void send_own(Message invite, Own own);
    void look(const std::string& token, Call& call); // what a side closed
    void end(const std::string& token);
    using Way = ims_sip::Relay::Way;

    void initial_invite(Message message, const std::string& session);
    void in_dialog(Message message, const std::string& token);
    void forward(Message message, Way way);
    Way plain_way();
    Way way_for(const resip::SipMessage& request);
    void check_offer(bool offered, resip::SipMessage& response) const;
    void respond(const resip::SipMessage& request, int code);
    std::optional<std::string> own_token(const resip::SipMessage& m) const;
    resip::NameAddr own_route(const std::string& token) const;
    void answer(const std::string& token, bool offered, resip::SipMessage& response);
    void apply(Call& call, std::set<Channel> channels);
    void finish(std::unique_lock<std::mutex>& lock);

    CallsConfig config_;
    Sip& sip_;
    Report report_;
    resip::Uri self_;
    mutable std::mutex mutex_;
    ims_sip::Relay relay_;
    std::map<std::string, Call> calls_; // by the user part of our Record-Route entry
    std::vector<Happening> happened_;   // filled under the lock, reported after it
    std::vector<std::function<void()>> later_;
    std::function<void(const Ended&)> tell_ended_;
    std::map<std::string, Own> own_; // by the branch of our Via
    ims_sip::Relay::Now now_;
};

} // namespace imsas
