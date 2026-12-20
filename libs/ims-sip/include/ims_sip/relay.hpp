#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

namespace ims_sip {

// The transaction part of a SIP proxy (RFC 3261 16.6 to 16.10): one request goes on to one place,
// its answers come back, a CANCEL follows it. What a CSCF changes in a message it does itself,
// before forward() and in Way::edit. No sockets, threads, locks or clock of its own: the caller
// serialises the calls.
class Relay {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using Message = std::unique_ptr<resip::SipMessage>;

    struct Config {
        std::chrono::seconds timer_c{185}; // RFC 3261 16.6 step 11: above 3 minutes
        std::size_t max_transactions = 100'000;
    };
    struct Way {
        std::function<void(Message)> send;    // the request, with a new topmost Via
        std::function<void(Message)> respond; // its answers
        std::function<void(const resip::Data& branch, const resip::Tokens* reasons)> cancel;
        // Changes an answer before it goes back; it may also change the status code.
        std::function<void(resip::SipMessage&)> edit;
        std::function<void(int code)> answered; // once, with the final status code
        resip::Via via; // the topmost Via, but for its branch; empty: the stack fills it in
    };

    explicit Relay(Config config, Now now = Clock::now);

    // Returns false if there is no room: nothing was sent.
    bool forward(Message request, Way way);
    // An ACK to a 2xx has no transaction (RFC 3261 16.6).
    static void forward_ack(Message ack, const Way& way);
    // A response from the side a request was sent to. False if it is not for a request sent here.
    bool response(const resip::SipMessage& message);
    // A CANCEL: cancels the request it names. False if there is none (481).
    bool cancel(const resip::SipMessage& message);
    // Ends a request from here: CANCEL onwards, `code` back (TS 24.229 5.4.5.1.1).
    bool abort(const resip::Data& server_id, int code, const resip::Tokens& reasons);
    void tick(); // timers; call it about once a second
    std::size_t size() const { return by_server_id_.size(); }

private:
    struct Transaction;
    using Ref = std::shared_ptr<Transaction>;
    void answer(const Ref& t, int code);
    void pass_back(const Ref& t, Message message);

    Config config_;
    Now now_;
    std::map<resip::Data, Ref> by_server_id_;
    std::map<resip::Data, Ref> by_branch_;
};

// RFC 3261 16.3 steps 3 and 5: takes one hop off Max-Forwards. Returns the code to refuse with, or
// 0. Proxy-Require must not name anything any more.
int check_hop(resip::SipMessage& request);

// An answer made here. A 420 lists what Proxy-Require asks for.
std::unique_ptr<resip::SipMessage> make_answer(const resip::SipMessage& request, int code);

} // namespace ims_sip
