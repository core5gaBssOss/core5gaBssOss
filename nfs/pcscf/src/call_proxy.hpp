#pragma once

// The P-CSCF's part in calls and every other request but REGISTER: TS 24.229 V19.7.0 5.2.6.3 (from
// the UE), 5.2.6.4 (to the UE), 5.2.7.2, 5.2.7.3, 5.2.8.1.4, 5.2.8.2 and 5.2.9. No sockets, threads
// or clock of its own.
//
// DISCLOSED, not built:
//   * N5 to the PCF: no dedicated voice QoS flow is asked for, and the P-CSCF does not release a
//     call itself when the bearer is lost (5.2.8.1.1, 5.2.8.1.2). No charging either.
//   * Emergency calls (5.2.10): a "urn:service:sos" request takes the normal path and the S-CSCF
//     refuses it.
//   * Requests go to the UE over UDP only, large ones too (the IP layer fragments them). A UE may
//     send over TCP and gets its answers there.
//   * Media: the SDP passes unread, with no IMS-ALG, NAT traversal or early media policy
//     (P-Early-Media). No session timer of its own (RFC 4028), so it finds out that a call is over
//     by the BYE or the end of the registration.
//   * Privileged senders, private network traffic, GRUUs, "fe-identifier", premium rate numbers,
//     signalling logging (RFC 8497), priority, and roaming (IBCF, ATCF, "iotl").

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/NameAddr.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>

#include "ims_sip/dialog.hpp"
#include "ims_sip/relay.hpp"
#include "register_proxy.hpp"

namespace pcscf {

struct CallConfig {
    std::string protected_address; // of Gm, with the port below
    std::uint16_t protected_port = 0;
    std::string core_uri; // our SIP URI towards the core
    std::string network;  // type 1 orig-ioi and term-ioi
    std::size_t max_transactions = 100'000;
    std::size_t max_dialogs = 100'000;
};

class CallProxy {
public:
    using Message = std::unique_ptr<resip::SipMessage>;
    using Answered = std::function<void(const std::string& method, int code)>;

    CallProxy(CallConfig config,
              RegisterProxy& registers,
              Sip& sip,
              Answered answered = {},
              ims_sip::Relay::Now now = ims_sip::Relay::Clock::now);

    void from_ue(Message message);
    // `trusted`: the sender is in the trust domain.
    void from_core(Message request, bool trusted);
    // A response from the core. False if it does not answer a request sent here.
    bool response_from_core(const resip::SipMessage& response);
    void tick();
    std::size_t dialogs() const;

private:
    struct Entry { // one UE's part in a dialog; a call between two UEs here has two
        Entry(const resip::SipMessage& request, UeRef owner, ims_sip::Dialog::Party party)
            : dialog(request), ue(std::move(owner)), ue_party(party),
              call(request.method() == resip::INVITE) {}
        ims_sip::Dialog dialog;
        UeRef ue;
        ims_sip::Dialog::Party ue_party;
        bool call;
        std::string icid;
        std::string orig_ioi; // received from the core
    };
    using Way = ims_sip::Relay::Way;

    int originating(resip::SipMessage& m, const UeRef& ue, Way& way);
    int originating_in_dialog(resip::SipMessage& m, const UeRef& ue, Way& way);
    int terminating(resip::SipMessage& m, Way& way);
    int terminating_in_dialog(resip::SipMessage& m, const std::string& token, Way& way);
    int send_to_ue(resip::SipMessage& m, const UeRef& ue, Way& way);
    std::optional<std::string> take_own_route(resip::SipMessage& m, const resip::Uri& own) const;
    resip::NameAddr own_route(const resip::Uri& own, const std::string& token, bool outbound) const;
    void track(const std::string& token, const resip::SipMessage& request, Way& way);
    void end(const std::string& token) { dialogs_.erase(token); }
    void refuse(const resip::SipMessage& request, int code, bool to_ue);
    void count(const resip::SipMessage& request, int code) const;

    CallConfig config_;
    RegisterProxy& registers_;
    Sip& sip_;
    Answered answered_;
    ims_sip::Relay::Now now_;
    resip::Uri gm_;
    resip::Uri core_;

    mutable std::mutex mutex_; // taken before that of registers_
    ims_sip::Relay relay_;
    std::map<std::string, Entry> dialogs_; // by the user part of our Record-Route entry
    ims_sip::Relay::Clock::time_point next_sweep_;
};

} // namespace pcscf
