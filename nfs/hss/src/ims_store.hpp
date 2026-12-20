#pragma once

// The HSS's IMS subscriptions and their registration state (ADR-0819): the data behind the
// Nhss_imsUECM, Nhss_imsSDM and Nhss_imsUEAU services of TS 29.562 V19.6.0. The registration rules
// are those of the same procedures over Cx, TS 29.228 V19.2.0 6.1, 6.3 and 6.5, which TS 29.562
// does not repeat. Same disclosed limits as hss_store.hpp: configured (config/hss.json
// "ims_subscriptions"), in memory, one replica.
//
// A subscription holds private identities (IMPI) and implicit registration sets (IRS) of public
// identities (IMPU). All IMPUs of a set share one registration state, and each IMPI registers the
// set separately (6.1.2.1). One S-CSCF serves the whole subscription (6.1.1.1 step 6).
// DISCLOSED: no wildcarded identities, no Public Service Identities, no emergency registration
// state, no P-CSCF restoration indication toward the AMF/SMF.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace hss {

// ImsRegistrationState of TS29562_Nhss_imsSDM.yaml.
enum class ImsState { NotRegistered, AuthenticationPending, Registered, RegisteredUnregServices };
const char* to_string(ImsState s);

struct ImsPrivateIdentity {
    std::string impi;
    std::string imsi; // whose K/OPc/SQN in SubscriberStore answer the IMS AKA
};

struct ImsPublicIdentity {
    std::string impu; // "sip:..." or "tel:+..."
    bool barred = false;
};

struct ImsRegistrationSet {
    std::vector<ImsPublicIdentity> impus;
    std::set<std::string> impis; // the private identities that may register this set
    nlohmann::json profile;      // ImsProfileData
};

struct ImsSubscription {
    std::vector<ImsPrivateIdentity> impis;
    std::vector<ImsRegistrationSet> sets;
    std::set<std::string> allowed_visited_networks; // visitedNetworkIdentifier values
    nlohmann::json scscf_selection;                 // ScscfSelectionAssistanceInformation
};

tl::expected<ImsSubscription, std::string> parse_ims_subscription(const nlohmann::json& j);

enum class ImsError {
    UserNotFound,              // USER_NOT_FOUND
    IdentitiesDoNotMatch,      // IDENTITIES_DO_NOT_MATCH
    ErrorInRegistrationType,   // ERROR_IN_REGISTRATION_TYPE
    IdentityAlreadyRegistered, // IDENTITY_ALREADY_REGISTERED
    ImpiMissing,               // several IMPIs fit and the request names none
    NotAuthorized,             // 403 of TS 29.562 5.2.2.5.2 2a, for which it defines no cause
    DataNotFound,
};

struct ImsFailure {
    ImsError error;
    std::string detail;
    std::string current_scscf; // IdentityAlreadyRegistered: the assigned server
};

struct ImsAuthorization {
    bool subsequent = false;        // SUBSEQUENT_REGISTRATION, else FIRST_REGISTRATION
    std::string scscf_name;         // when subsequent
    nlohmann::json scscf_selection; // when first
};

// A DeregistrationNotification the HSS owes a previous S-CSCF (TS 29.562 5.2.2.3.2).
struct ImsDeregistrationNotice {
    std::string callback_uri;
    std::string impi;
    std::string reason_code; // DeregistrationReasonCode
    std::string reason_text;
};

struct ImsRegistrationOutcome {
    bool created = false;        // 201, else 200
    nlohmann::json registration; // the stored ScscfRegistration; null after a deregistration
    std::vector<ImsDeregistrationNotice> notices;
    std::vector<std::string> changed; // every IMPU whose registration state changed
};

// What Nhss_imsSDM reads about one identity.
struct ImsView {
    ImsState state = ImsState::NotRegistered;
    std::string scscf_name; // empty: none
    ImsSubscription subscription;
    std::size_t set = 0; // the identity's set in subscription.sets (an IMPI: its first one)
};

class ImsStore {
public:
    // An IMPI or IMPU that occurs twice is an error.
    static tl::expected<ImsStore, std::string> create(std::vector<ImsSubscription> subscriptions);
    ImsStore(ImsStore&& other) noexcept
        : subs_(std::move(other.subs_)), impi_index_(std::move(other.impi_index_)),
          impu_index_(std::move(other.impu_index_)) {}

    // Authorize (TS 29.562 5.2.2.5, TS 29.228 6.1.1.1). `impu` is the bare identity.
    tl::expected<ImsAuthorization, ImsFailure>
    authorize(const std::string& impu,
              const std::optional<std::string>& impi,
              bool deregistration,
              const std::optional<std::string>& visited_network,
              bool emergency) const;

    // Registration, Update and Deregistration (TS 29.562 5.2.2.2.2, 5.2.2.4.2; TS 29.228 6.1.2.1):
    // one PUT, told apart by imsRegistrationType. `identity` is the {imsUeId} path segment.
    tl::expected<ImsRegistrationOutcome, ImsFailure>
    put_registration(const std::string& identity, const nlohmann::json& registration);

    // An IMS AKA request from S-CSCF `scscf_name` (TS 29.228 6.3.1): sets the authentication
    // pending flag and returns the IMSI whose key material to use. With `resync`, the S-CSCF must
    // be the stored one.
    tl::expected<std::string, ImsFailure>
    begin_authentication(const std::string& impi, const std::string& scscf_name, bool resync);

    // S-CSCF restoration information, one ScscfRestorationInfo per IMPI (5.2.2.6 to 5.2.2.8).
    tl::expected<bool, ImsFailure> put_restoration(const std::string& identity,
                                                   nlohmann::json info); // true: created
    tl::expected<nlohmann::json, ImsFailure> restoration(const std::string& identity) const;
    tl::expected<void, ImsFailure> delete_restoration(const std::string& identity);

    tl::expected<ImsView, ImsFailure> view(const std::string& identity) const;

private:
    struct SetState {
        std::map<std::string, nlohmann::json> registrations; // by IMPI
        std::map<std::string, nlohmann::json> restorations;  // by IMPI
        std::set<std::string> authentication_pending;        // IMPIs
        nlohmann::json unregistered; // the ScscfRegistration of an UNREGISTERED_USER, or null
        ImsState state() const;
    };
    struct Entry {
        ImsSubscription sub;
        std::vector<SetState> sets;
        std::string scscf_name;
        // TS 29.228 6.1.2.1: the name goes when no set is registered, unregistered or pending.
        void clear_unused_name();
    };
    struct Ref {
        std::size_t entry = 0;
        std::optional<std::size_t> set; // nullopt: the identity is an IMPI
        std::string impi;               // when it is an IMPI
    };
    ImsStore() = default;
    std::optional<Ref> find(const std::string& identity) const;
    tl::expected<Ref, ImsFailure> find_set(const std::string& identity) const;

    mutable std::mutex mutex_;
    std::vector<Entry> subs_;
    std::map<std::string, std::size_t> impi_index_;
    std::map<std::string, std::pair<std::size_t, std::size_t>> impu_index_;
};

} // namespace hss
