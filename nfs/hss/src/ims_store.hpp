#pragma once

// The HSS's IMS subscriptions and their registration state (ADR-0819): the data behind the
// Nhss_imsUECM, Nhss_imsSDM and Nhss_imsUEAU services of TS 29.562 V19.6.0. Same disclosed limits
// as hss_store.hpp: configured (config/hss.json "ims_subscriptions"), in memory, one replica.
//
// One subscription holds one private identity (IMPI) and one implicit registration set (IRS), so
// every public identity (IMPU) of it shares one registration state and one S-CSCF (TS 29.562
// 5.2.2.4.2: deregistering one IMPU deregisters its IRS). DISCLOSED: several IMPIs per
// subscription, shared IMPUs, several IRSs, wildcarded identities and PSIs are not supported.

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace hss {

// ImsRegistrationState of TS29562_Nhss_imsSDM.yaml.
enum class ImsState { NotRegistered, AuthenticationPending, Registered, RegisteredUnregServices };
const char* to_string(ImsState s);

struct ImsPublicIdentity {
    std::string impu; // "sip:..." or "tel:+..."
    bool barred = false;
};

struct ImsSubscription {
    std::string impi;
    std::string imsi; // whose K/OPc/SQN in SubscriberStore answer the IMS AKA
    std::vector<ImsPublicIdentity> impus;
    std::vector<std::string> allowed_visited_networks; // visitedNetworkIdentifier values
    nlohmann::json scscf_selection; // ScscfSelectionAssistanceInformation, for a first registration
    nlohmann::json profile;         // ImsProfileData
};

tl::expected<ImsSubscription, std::string> parse_ims_subscription(const nlohmann::json& j);

// The application errors of TS 29.562 Table 6.1.7.3-1, plus the two refusals of Authorize that the
// table gives no cause for (5.2.2.5.2 step 2a: 403, "UE does not have required subscription data").
enum class ImsError {
    UserNotFound,
    IdentitiesDoNotMatch,
    ErrorInRegistrationType,
    IdentityAlreadyRegistered,
    NotAuthorized,
    DataNotFound,
};

struct ImsFailure {
    ImsError error;
    std::string detail;
    std::string current_scscf; // IdentityAlreadyRegistered: the assigned server
};

struct ImsAuthorization {
    bool subsequent = false;        // SUBSEQUENT_REGISTRATION, else FIRST_REGISTRATION
    std::string scscf_name;         // set when subsequent
    nlohmann::json scscf_selection; // set when first
};

// A notification the HSS owes a previous S-CSCF (TS 29.562 5.2.2.3.2).
struct ImsDeregistrationNotice {
    std::string callback_uri;
    std::string impi;
    std::string reason_code; // DeregistrationReasonCode
    std::string reason_text;
};

struct ImsRegistrationOutcome {
    bool created = false;        // 201, else 200
    nlohmann::json registration; // the stored ScscfRegistration; null after a deregistration
    std::optional<ImsDeregistrationNotice> notice;
};

class ImsStore {
public:
    explicit ImsStore(std::vector<ImsSubscription> subscriptions);

    // Authorize (5.2.2.5). `impu` is the bare identity.
    tl::expected<ImsAuthorization, ImsFailure>
    authorize(const std::string& impu,
              const std::optional<std::string>& impi,
              const std::string& authorization_type,
              const std::optional<std::string>& visited_network,
              bool emergency) const;

    // Registration, Deregistration and Update (5.2.2.2.2, 5.2.2.4.2): one PUT, told apart by
    // imsRegistrationType. `identity` is the {imsUeId} path segment (impu-..., impi-...);
    // `registration` a valid ScscfRegistration.
    tl::expected<ImsRegistrationOutcome, ImsFailure>
    put_registration(const std::string& identity, const nlohmann::json& registration);

    // HSS-initiated deregistration (5.2.2.3.2): clears the state and returns whom to notify.
    // nullopt: unknown IMPI, or no S-CSCF with a callback is registered.
    std::optional<ImsDeregistrationNotice> deregister(const std::string& impi,
                                                      const std::string& reason_code,
                                                      const std::string& reason_text);

    // IMS AKA request from `scscf_name`: the IMSI whose key material to use, and the note that this
    // S-CSCF is authenticating the user.
    tl::expected<std::string, ImsFailure> begin_authentication(const std::string& impi,
                                                               const std::string& scscf_name);

    // S-CSCF restoration information (5.2.2.6 to 5.2.2.8).
    tl::expected<bool, ImsFailure> put_restoration(const std::string& identity,
                                                   nlohmann::json info); // true: created
    tl::expected<nlohmann::json, ImsFailure> restoration(const std::string& identity) const;
    tl::expected<void, ImsFailure> delete_restoration(const std::string& identity);

    // Reads for Nhss_imsSDM.
    tl::expected<ImsState, ImsFailure> state(const std::string& identity) const;
    tl::expected<std::string, ImsFailure> scscf_name(const std::string& identity) const;
    tl::expected<ImsSubscription, ImsFailure> subscription(const std::string& identity) const;

private:
    struct Entry {
        ImsSubscription sub;
        ImsState state = ImsState::NotRegistered;
        std::string scscf_name;
        nlohmann::json registration;
        nlohmann::json restoration;
    };
    Entry* find(const std::string& identity);
    const Entry* find(const std::string& identity) const;

    mutable std::mutex mutex_;
    std::map<std::string, Entry> by_impi_;
    std::map<std::string, std::string> impi_of_impu_;
};

} // namespace hss
