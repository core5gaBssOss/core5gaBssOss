#pragma once

// The P-CSCF's subscription to the registration state of its users: TS 24.229 V19.7.0 5.2.3 and
// 5.2.5.2, RFC 3680, RFC 6665. This is how it learns that the network ended a registration.
//
// DISCLOSED, not built: 5.2.4 (identities registered beside the one in the REGISTER are taken from
// P-Associated-URI only), <messagingPriority>, and unsubscribing when the user goes on over another
// P-CSCF. A lost partial notification is not asked for again: the S-CSCF here sends full state.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "register_proxy.hpp"

namespace pcscf {

// What a reginfo document says has ended. nullopt if it is not one.
std::optional<std::vector<EndedIdentity>> parse_reginfo(const std::string& document);

struct RegWatchConfig {
    std::string core_uri; // our SIP URI towards the core
    std::string network;  // type 1 orig-ioi and term-ioi
    std::vector<std::string> icscfs;
};

class RegWatch {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    RegWatch(RegWatchConfig config, RegisterProxy& registers, Sip& sip, Now now = Clock::now);

    void registered(const std::string& impi, const Registration& r, std::chrono::seconds life);
    bool notify(const resip::SipMessage& request);    // false: not for a subscription made here
    bool response(const resip::SipMessage& response); // false: not to a SUBSCRIBE sent here
    void tick();
    std::size_t subscriptions() const;

private:
    struct Subscription {
        std::string impi;
        std::string path; // our Path entry of the registration
        resip::Uri resource;
        std::string tag;
        std::string icid;
        std::chrono::seconds wanted{0};
        std::uint32_t cseq = 0;
        std::uint32_t notified = 0;            // the last NOTIFY's CSeq
        std::optional<resip::NameAddr> remote; // with its tag, once there is a dialog
        resip::Uri target;
        resip::NameAddrs routes;
        Clock::time_point refresh_at; // or try again
        Clock::time_point expires_at;
    };
    void subscribe(const std::string& call_id, Subscription& s);
    static void start_over(Subscription& s);
    void lasts(Subscription& s, std::chrono::seconds expires) const;
    int handle(const resip::SipMessage& request, std::vector<EndedIdentity>& ended);

    RegWatchConfig config_;
    RegisterProxy& registers_;
    Sip& sip_;
    Now now_;
    mutable std::mutex mutex_;                          // never held while calling registers_
    std::map<std::string, Subscription> subscriptions_; // by Call-ID
    std::map<std::string, std::string> call_id_of_;     // by private identity
    std::size_t next_icscf_ = 0;
};

} // namespace pcscf
