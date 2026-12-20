#pragma once

// The S-CSCF's registrar: TS 24.229 V19.7.0 5.4.1.2 (registration and authentication with IMS
// AKA), 5.4.1.4 (user-initiated deregistration) and 5.4.1.5 (network-initiated deregistration, as
// far as the registration state goes). No sockets and no clock of its own, so every branch can be
// tested.
//
// DISCLOSED, not built yet:
//   * The reg event package (SUBSCRIBE/NOTIFY, 5.4.2.1), third-party REGISTER to application
//     servers (5.4.1.7) and the release of dialogs on deregistration (5.4.5.1.2): there are no
//     dialogs yet.
//   * Security other than IMS AKA: SIP digest, TLS, NASS and GPRS bundled authentication get 403.
//   * Multiple registrations (RFC 5626: "reg-id" is ignored and one contact is kept per private
//     identity), GRUUs, "bnc" contacts and the restoration procedures of TS 23.380.
//   * Registrations are held in memory: after a restart a UE's next protected REGISTER gets 500
//     (5.4.1.2.3A) and it registers again.

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/NameAddr.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <unordered_map>
#include <vector>

#include "hss_client.hpp"
#include "ims_sip/digest_aka.hpp"

namespace scscf {

struct RegistrarConfig {
    std::string server_name;  // this S-CSCF's SIP URI, e.g. "sip:scscf.example.org"
    std::string route_uri;    // where this instance receives SIP; the base of its Service-Route
    std::string home_network; // the term-ioi, and what P-Visited-Network-ID is compared with
    std::chrono::seconds min_expires{600};
    std::chrono::seconds max_expires{600'000};
    std::size_t max_users = 1'000'000; // registered, and separately being authenticated
};

// One implicit registration set of one private identity, bound to one contact address.
struct Binding {
    std::string impi;
    Profile profile;
    resip::NameAddr contact;           // as received, without "expires"
    std::vector<resip::NameAddr> path; // the preloaded Route towards the UE, in order
    std::string service_route_user;    // the user part that makes the Service-Route unique
    std::string icid;
    std::string orig_ioi;
    std::chrono::steady_clock::time_point expires_at;
};

class Registrar {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    Registrar(RegistrarConfig config, Hss& hss, Now now = Clock::now);

    // The response to a REGISTER. Blocks on the HSS; thread-safe, one request at a time per
    // private identity.
    std::unique_ptr<resip::SipMessage> handle(const resip::SipMessage& request);

    // Nhss_imsUECM DeregistrationNotification: the HSS has already changed its own state.
    // Returns how many registration sets were removed.
    std::size_t deregistered_by_hss(const std::vector<std::string>& impis);

    // Ends registrations and authentications that ran out. Blocks on the HSS.
    std::size_t expire();

    std::optional<Binding> find(const std::string& impu) const; // a live, not barred identity
    std::size_t registered_sets() const;

private:
    struct Challenge { // timer reg-await-auth runs until expires_at
        std::string impu;
        std::string call_id;
        AuthVector vector;
        ims_sip::AkaAlgorithm algorithm = ims_sip::AkaAlgorithm::kAkaV1Md5;
        std::string nonce;
        int sent = 0; // challenges sent for this Call-ID
        Clock::time_point expires_at;
    };
    struct Request; // the checked REGISTER

    using Response = std::unique_ptr<resip::SipMessage>;
    Response challenge(const Request& request, const std::optional<Resynchronisation>& resync);
    Response authenticate(const Request& request, const Challenge& pending);
    Response bind(const Request& request, bool authenticated);
    Response unbind(const Request& request);
    Response respond(const Request& request, int code, const std::string& reason = "") const;
    Response
    success(const Request& request, const Binding& binding, std::chrono::seconds expires) const;

    std::optional<Challenge> pending(const std::string& impi) const;
    bool knows(const std::string& impi) const;
    std::optional<Binding> binding_of(const std::string& impi, const std::string& impu) const;
    void tell_hss(const std::string& impi, const std::string& impu, Assignment assignment);
    void remove(const std::string& impi, const std::string& default_impu);

    std::mutex& user_lock(const std::string& impi);

    RegistrarConfig config_;
    Hss& hss_;
    Now now_;
    // Serialises the requests of one user across its HSS calls; taken before mutex_.
    std::array<std::mutex, 256> user_locks_;
    mutable std::mutex mutex_; // guards the maps; never held across an HSS call
    std::unordered_map<std::string, Challenge> challenges_;              // by IMPI
    std::unordered_map<std::string, std::vector<Binding>> bindings_;     // by IMPI
    std::unordered_map<std::string, std::vector<std::string>> impis_of_; // by IMPU
};

// A public identity from a SIP or tel URI, without port, parameters and display name, the host in
// lower case (TS 24.229 5.4.1.2.1). Empty for another scheme.
std::string public_identity(const resip::Uri& uri);

bool valid_sip_uri(const std::string& text);

} // namespace scscf
