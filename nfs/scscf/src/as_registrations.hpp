#pragma once

// ADR-0920: the third-party REGISTER, TS 24.229 V19.7.0 5.4.1.7: the S-CSCF tells every application
// server whose filter criteria match REGISTER that a user registered, registered again or left.
//
// One REGISTER per service profile and matching filter criterion, with the first identity of the
// profile that is not barred. An application server that does not answer, or answers 408 or 5xx:
// nothing happens with the default handling SESSION_CONTINUED (also if none is given); with
// SESSION_TERMINATED the user is deregistered.
//
// DISCLOSED: the service information of a filter criterion (5.4.1.7A) is not sent, and there is no
// registration token. The AS's address is its URI each time; no IP address is kept (5.4.0). A
// deregistration that the UE did not ask for is matched against a REGISTER made here, which has no
// header fields of the UE's.

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <unordered_map>

#include "filter_criteria.hpp"
#include "registrar.hpp"

namespace scscf {

struct AsRegistrationsConfig {
    std::string server_name;  // this S-CSCF's SIP URI
    std::string route_uri;    // where it can be reached: a name need not be in a DNS
    std::string home_network; // the type 3 orig-ioi
    SharedIfcSets shared_ifc_sets;
    std::size_t max_pending = 100'000; // REGISTERs without an answer yet
};

class AsRegistrations {
public:
    using Send = std::function<void(std::unique_ptr<resip::SipMessage>)>;
    // The default handling of a failed application server ended this registration.
    using Deregister = std::function<void(const std::string& impi)>;

    AsRegistrations(AsRegistrationsConfig config, Send send, Deregister deregister)
        : config_(std::move(config)), send_(std::move(send)), deregister_(std::move(deregister)) {}

    void changed(const Change& change);
    bool response(const resip::SipMessage& response); // false: not to a REGISTER sent here

private:
    struct Pending {
        std::string impi;
        std::string as_uri;
        bool ends_registration = false;
    };
    void tell(const Change& change, const Binding& binding, const std::string& type);

    AsRegistrationsConfig config_;
    Send send_;
    Deregister deregister_;
    std::mutex mutex_;
    std::unordered_map<std::string, Pending> pending_; // by transaction ID
};

} // namespace scscf
