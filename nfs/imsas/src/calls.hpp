#pragma once

// ADR-0920: the IMS AS on ISC (TS 24.229 V19.7.0 5.7, TS 23.228 V19.8.0 AD.2.5.2): it stays in the
// path of its users' calls as a proxy and sees when a data channel is opened or closed.
//
// A channel is established when both sides agreed on it and the call is answered, and released when
// a later agreement has it no more, or the call ends. Each side of a call that this IMS AS serves
// is a call of its own here, so an event is reported for the user it was subscribed for.
//
// DISCLOSED: calls are held in memory, and one whose BYE never comes stays until the restart. A
// session description inside a multipart body is not read.

#include <cstddef>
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
#include "ims_sip/relay.hpp"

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

private:
    struct Call {
        Happening about; // all but the event and the applications
        bool originating = true;
        std::set<Channel> agreed;
        std::set<Channel> open;
        bool answered = false;
    };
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
    resip::Uri own_;
    mutable std::mutex mutex_;
    ims_sip::Relay relay_;
    std::map<std::string, Call> calls_; // by the user part of our Record-Route entry
    std::vector<Happening> happened_;   // filled under the lock, reported after it
};

} // namespace imsas
