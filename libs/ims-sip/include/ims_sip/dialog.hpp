#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <resip/stack/NameAddr.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>

namespace ims_sip {

// What a CSCF that stays in the path of a dialog keeps of it, to check later requests and to end it
// itself (TS 24.229 5.2.6.3.4, 5.2.6.4.4, 5.2.8.1.2, 5.4.5.1.2).
class Dialog {
public:
    enum class Party { kCaller, kCallee };

    // `request` made the dialog and is as it is sent on, with our entry on top of Record-Route.
    explicit Dialog(const resip::SipMessage& request);

    void answered(const resip::SipMessage& response);        // 101 to 299 to that request
    Party sender_of(const resip::SipMessage& request) const; // by its From tag
    // A later request: keeps its CSeq and, of a target refresh, its Contact.
    void requested(const resip::SipMessage& request);

    // The Route list from here towards this party.
    const resip::NameAddrs& route_to(Party party) const { return side(party).route; }
    bool confirmed() const { return confirmed_; } // a 2xx has passed
    const resip::Data& invite_id() const { return invite_id_; }

    // A request as if the other party had sent it; its Contact is that party's. If more requests of
    // that party follow, their CSeq has to go up by one for each of these.
    std::unique_ptr<resip::SipMessage> make_request(resip::MethodTypes method, Party to);
    // The ACK for a 2xx to an INVITE of make_request.
    std::unique_ptr<resip::SipMessage> make_ack(const resip::SipMessage& invite, Party to) const;
    // A target refresh of ours was answered: this party's Contact.
    void refreshed(const resip::SipMessage& response, Party by);

    // A BYE as if the other party had sent it.
    std::unique_ptr<resip::SipMessage> make_bye(Party to, const resip::Token& reason);

private:
    struct Side {
        resip::NameAddr address; // From or To, with the tag
        resip::Uri contact;
        std::uint32_t cseq = 0; // of the last request this party sent
        resip::NameAddrs route; // from here to the party
    };
    Side& side(Party party) { return party == Party::kCaller ? caller_ : callee_; }
    const Side& side(Party party) const { return party == Party::kCaller ? caller_ : callee_; }

    Side caller_;
    Side callee_;
    resip::CallID call_id_;
    resip::Data invite_id_;  // our server transaction
    std::size_t routes_ = 0; // Record-Route entries in the request, ours included
    bool confirmed_ = false;
};

// Puts our own entry, which was on top of the `routes` Record-Route entries of the request, anew in
// its response; the others stay as they are.
void set_own_route(resip::SipMessage& response, std::size_t routes, const resip::NameAddr& own);

// A Reason header value with a SIP status code (RFC 3326).
resip::Token sip_reason(int code, const std::string& text);

} // namespace ims_sip
