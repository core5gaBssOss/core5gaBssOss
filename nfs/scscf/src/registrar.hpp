#pragma once

// The S-CSCF's registrar: TS 24.229 V19.7.0 5.4.1.2 (registration and authentication with IMS
// AKA), 5.4.1.4 (user-initiated deregistration) and 5.4.1.5 (network-initiated deregistration, as
// far as the registration state goes). No sockets and no clock of its own, so every branch can be
// tested.
//
// DISCLOSED, not built yet:
//   * Security other than IMS AKA: SIP digest, TLS, NASS and GPRS bundled authentication get 403.
//   * Multiple registrations (RFC 5626: "reg-id" is ignored and one contact is kept per private
//     identity), GRUUs, "bnc" contacts and the restoration procedures of TS 23.380.
//   * Registrations are held in memory: after a restart a UE's next protected REGISTER gets 500
//     (5.4.1.2.3A) and it registers again.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/NameAddr.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <unordered_map>
#include <utility>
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
    // What the reg event package reports about the binding (RFC 3680 5.1).
    std::string contact_id; // the same as long as the contact stays bound
    std::string registered; // the identity in the REGISTER; the others came with it
    bool refreshed = false; // registered again since it was created
    std::string call_id;    // of the last REGISTER
    std::uint32_t cseq = 0;
};

// Why a binding ended: the RFC 3680 events of the same names.
enum class End { kUnregistered, kExpired, kDeactivated, kRejected };

// One change of a user's registration state. `ended` holds bindings as they were before it; an
// identity that the user still has bound to the same contact has not ended.
struct Change {
    std::string impi;
    std::vector<std::pair<Binding, End>> ended;
    std::optional<Binding> bound{};             // what a REGISTER bound or refreshed
    const resip::SipMessage* request = nullptr; // the REGISTER, if one made the change
};

class Registrar {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    using Observer = std::function<void(const Change&)>;

    Registrar(RegistrarConfig config, Hss& hss, Now now = Clock::now);

    // Called after every change, in order for each user, with that user's requests waiting. Set it
    // before the first request.
    void on_change(Observer observer) { observer_ = std::move(observer); }

    // The response to a REGISTER. Blocks on the HSS; thread-safe, one request at a time per
    // private identity.
    std::unique_ptr<resip::SipMessage> handle(const resip::SipMessage& request);

    // Nhss_imsUECM DeregistrationNotification: the HSS has already changed its own state.
    // Returns how many registration sets were removed.
    std::size_t deregistered_by_hss(const std::vector<std::string>& impis,
                                    End reason = End::kDeactivated);

    // 5.4.1.5 with this S-CSCF as the one that decides. Blocks on the HSS.
    std::size_t deregister(const std::string& impi);

    // Ends registrations and authentications that ran out. Blocks on the HSS.
    std::size_t expire();

    std::optional<Binding> find(const std::string& impu) const; // a live, not barred identity
    std::vector<Binding> sets_of(const std::string& impi) const;
    std::vector<std::string> impis_of(const std::string& impu) const; // who has it registered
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
    Response bind(const Request& request, bool authenticated, Change& change);
    void report(const Change& change) const;
    Response unbind(const Request& request);
    Response respond(const Request& request, int code, const std::string& reason = "") const;
    Response
    success(const Request& request, const Binding& binding, std::chrono::seconds expires) const;

    std::optional<Challenge> pending(const std::string& impi) const;
    bool knows(const std::string& impi) const;
    std::optional<Binding> binding_of(const std::string& impi, const std::string& impu) const;
    void tell_hss(const std::string& impi, const std::string& impu, Assignment assignment);
    void remove(const std::string& impi, const std::string& default_impu);
    std::size_t end_all(const std::string& impi, End reason, bool hss_knows);

    std::mutex& user_lock(const std::string& impi);

    RegistrarConfig config_;
    Hss& hss_;
    Now now_;
    Observer observer_;
    // Serialises the requests of one user across its HSS calls; taken before mutex_.
    std::array<std::mutex, 256> user_locks_;
    mutable std::mutex mutex_; // guards the maps; never held across an HSS call
    std::unordered_map<std::string, Challenge> challenges_;              // by IMPI
    std::unordered_map<std::string, std::vector<Binding>> bindings_;     // by IMPI
    std::unordered_map<std::string, std::vector<std::string>> impis_of_; // by IMPU
};

} // namespace scscf
