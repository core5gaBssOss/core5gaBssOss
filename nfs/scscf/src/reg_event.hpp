#pragma once

// The S-CSCF as notifier of the registration-state event package: TS 24.229 V19.7.0 5.4.2.1.1 and
// 5.4.2.1.2, RFC 3680 (the package and its document) and RFC 6665 (subscriptions). The UE and its
// P-CSCF subscribe, and learn of a deregistration by the network this way (5.4.1.5).
//
// DISCLOSED, not built yet:
//   * Application servers as subscribers: the profile kept here has no filter criteria, so they
//     get 403.
//   * GRUUs (RFC 5628), wildcarded identities and the policies of 7.10.3 in the document. The
//     registrar supports none of them.
//   * The rate limit RFC 3680 4.10 recommends (one notification every 5 seconds).
//   * Subscriptions are held in memory, like the registrations they report.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "registrar.hpp"

namespace scscf {

struct RegEventConfig {
    std::string route_uri;    // where this instance receives SIP
    std::string home_network; // the orig-ioi and term-ioi
    std::chrono::seconds max_expires{600'000};
    std::size_t max_per_user = 20; // subscriptions to one user's registration state
};

class RegEvents {
public:
    using Send = std::function<void(std::unique_ptr<resip::SipMessage>)>; // must not block

    RegEvents(RegEventConfig config,
              const Registrar& registrar,
              Send send,
              Registrar::Now now = Registrar::Clock::now);

    // Answers a SUBSCRIBE and, if it is accepted, notifies. Returns the status code sent.
    int subscribe(const resip::SipMessage& request);
    void changed(const Change& change);               // the registrar's observer
    void answered(const resip::SipMessage& response); // the response to a NOTIFY
    std::size_t expire();                             // ends subscriptions not refreshed
    std::size_t subscriptions() const;

private:
    struct Subscription {
        std::string key;
        std::string impi; // the user whose registrations are reported
        resip::NameAddr local;
        resip::NameAddr remote;
        resip::CallID call_id;
        resip::Uri target; // the subscriber's Contact
        resip::NameAddrs routes;
        resip::NameAddr contact; // ours
        resip::Token event;
        std::string icid;
        std::uint32_t remote_cseq = 0;
        std::uint32_t local_cseq = 0;
        std::uint32_t version = 0;
        Registrar::Clock::time_point expires_at;
    };

    int answer(const resip::SipMessage& request,
               int code,
               const std::string& tag = "",
               std::optional<std::chrono::seconds> expires = std::nullopt,
               const resip::NameAddr* contact = nullptr) const;
    std::optional<std::string> subject(const resip::SipMessage& request) const;
    void notify(Subscription& subscription, const Change* change, const std::string& ended);
    std::string document(const Subscription& subscription, const Change* change) const;
    void erase(const std::string& key);

    RegEventConfig config_;
    const Registrar& registrar_;
    Send send_;
    Registrar::Now now_;
    // Held while a NOTIFY is made and handed over, so that their versions follow the state. The
    // registrar's own lock is taken inside it, never the other way round.
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Subscription> subscriptions_; // by Call-ID and our tag
    std::unordered_map<std::string, std::unordered_set<std::string>> keys_of_; // by IMPI
};

} // namespace scscf
