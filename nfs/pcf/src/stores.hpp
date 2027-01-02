#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "nf_config/kept_map.hpp"

// Private to nfs/pcf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. With a StateMap the entries are there after a restart (ADR-1111).
// See docs/DECISIONS.md ADR-0028.
//
// Both stores hold plain nlohmann::json rather than a generated struct: PolicyAssociation and
// SmPolicyControl are large DTOs (dozens of optional fields each) and every route handler already
// builds/reads the full JSON representation directly (matching nfs/udm's SdmSubscriptionStore/
// AuthEventStore precedent for exactly this shape of resource), so a typed store would just add a
// second, redundant place these fields could drift out of sync with the wire format.

namespace pcf {

// Backs Npcf_AMPolicyControl's individual AM Policy Association resource. Keyed by a PCF-generated
// polAssoId. Value is a full `PolicyAssociation` (TS29507) serialized as JSON.
class AmPolicyStore {
public:
    explicit AmPolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : associations_(state), next_id_(first_id) {}

    std::string create(nlohmann::json policy_association);
    std::optional<nlohmann::json> get(const std::string& pol_asso_id);
    // Returns false if pol_asso_id doesn't exist.
    bool put(const std::string& pol_asso_id, nlohmann::json policy_association);
    bool remove(const std::string& pol_asso_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> associations_;
    std::uint64_t next_id_;
};

// Backs Npcf_SMPolicyControl's individual SM Policy resource. Keyed by a PCF-generated
// smPolicyId. Value is a full `SmPolicyControl` (TS29512, i.e. {context, policy} together) --
// GetSMPolicy returns both; Create/Update only return `policy`, so callers slice what they need.
class SmPolicyStore {
public:
    explicit SmPolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1);

    std::string create(nlohmann::json sm_policy_control);
    std::optional<nlohmann::json> get(const std::string& sm_policy_id);
    bool put(const std::string& sm_policy_id, nlohmann::json sm_policy_control);
    bool remove(const std::string& sm_policy_id);
    std::vector<std::string> ids();                                                   // ADR-0883
    std::vector<std::string> ids_of(const std::string& supi, const std::string& dnn); // ADR-0885
    // ADR-0526, TS 29.513 / TS 29.514 4.2.2.2 session binding: the SM policy whose context has
    // the UE address `ue_ip` (its ipv4Address, or in its ipv6AddressPrefix) and, when given, the
    // same `dnn` and `sliceInfo` ("all attributes must match, if provided"). std::nullopt when none
    // (or more than one) matches.
    std::optional<std::string> find_binding(const std::string& ue_ip,
                                            const std::optional<std::string>& dnn,
                                            const std::optional<nlohmann::json>& slice);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> policies_;
    std::unordered_map<std::string, std::set<std::string>> ids_by_supi_;
    std::uint64_t next_id_;
};

// ADR-0526: which Individual Application Session Context is bound to which SM policy (session
// binding). Kept apart from the stored AppSessionContext so nothing outside TS 29.514 appears in
// its GET representation.
class AppSessionBindings {
public:
    explicit AppSessionBindings(nf_config::StateMap* bound = nullptr,
                                nf_config::StateMap* rules = nullptr);

    void bind(const std::string& app_session_id, const std::string& sm_policy_id);
    void unbind_app(const std::string& app_session_id);
    // Removes and returns every app session bound to `sm_policy_id`.
    std::vector<std::string> unbind_sm_policy(const std::string& sm_policy_id);

    // ADR-0837: replaces the PCC rules the app session has on its SM policy with `wanted` (empty:
    // none). `policy_rules` is the SM policy's own decision. Returns the SM policy and the update
    // for its SMF, std::nullopt when the app session is not bound or nothing changes. The new state
    // is recorded at once, so two AF sessions never pick the same precedence.
    struct RuleUpdate {
        std::string sm_policy_id;
        nlohmann::json decision;
        nlohmann::json before; // the app session's rules until now, for restore_rules
    };
    std::optional<std::string> sm_policy_of(const std::string& app_session_id);
    std::optional<RuleUpdate> change_rules(const std::string& app_session_id,
                                           nlohmann::json wanted,
                                           const nlohmann::json& policy_rules);
    // ADR-0883: the SMF did not take an update; the app session has its rules of before again.
    void restore_rules(const std::string& app_session_id, nlohmann::json before);

private:
    void forget(const std::string& app_session_id); // under mutex_

    std::mutex mutex_;
    nf_config::KeptMap<std::string> sm_policy_of_;
    std::unordered_map<std::string, std::set<std::string>> apps_of_; // the other way round
    nf_config::KeptMap<nlohmann::json> rules_of_;                    // ADR-0837: by app session
};

// ADR-0072 (gap-closure: real N28 end-to-end). Backs PCF's own real subscription lifecycle with
// CHF's Nchf_SpendingLimitControl -- keyed by the smPolicyId this subscription was opened for (so
// DeleteSMPolicy can find and unsubscribe it, and the real statusNotification callback, PCF's own
// notifUri target, can find which SM policy a pushed SpendingLimitStatus belongs to). In-memory
// only, same disclosed simplification as every other PCF store (see this file's own header).
class SpendingLimitTrackingStore {
public:
    explicit SpendingLimitTrackingStore(nf_config::StateMap* state = nullptr) : entries_(state) {}

    struct Entry {
        std::string chf_subscription_id;
        std::string supi;
        nlohmann::json last_status;    // most recent real SpendingLimitStatus (initial subscribe
                                       // response, updated by later statusNotification pushes)
        nlohmann::json own_sess_rules; // ADR-0833: the session rules before any policy-counter
                                       // action, given back when no action applies any more

        NLOHMANN_DEFINE_TYPE_INTRUSIVE(
            Entry, chf_subscription_id, supi, last_status, own_sess_rules)
    };

    void put(const std::string& sm_policy_id, Entry entry);
    std::optional<Entry> get(const std::string& sm_policy_id);
    // Updates last_status only (used by the statusNotification callback) -- no-op, returns false,
    // if sm_policy_id isn't tracked.
    bool update_status(const std::string& sm_policy_id, nlohmann::json status);
    // Removes and returns the entry (so the caller can still read chf_subscription_id to issue the
    // real DELETE to CHF) -- std::nullopt if nothing was tracked for this smPolicyId (a real,
    // valid case: not every SM policy subscribes to spending limits).
    std::optional<Entry> remove(const std::string& sm_policy_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<Entry> entries_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #103, ADR-0080). Backs
// Npcf_PolicyAuthorization's individual Application Session Context resource. Keyed by a
// PCF-generated appSessionId. Value is a full `AppSessionContext` (TS29514, i.e. {ascReqData,
// ascRespData, evsNotif} together) serialized as JSON -- same nlohmann::json-store precedent as
// AmPolicyStore/SmPolicyStore above (a large DTO whose route handlers already build/read the full
// JSON directly).
class AppSessionStore {
public:
    explicit AppSessionStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : sessions_(state), next_id_(first_id) {}

    std::string create(nlohmann::json app_session_context);
    std::optional<nlohmann::json> get(const std::string& app_session_id);
    // Returns false if app_session_id doesn't exist.
    bool put(const std::string& app_session_id, nlohmann::json app_session_context);
    bool remove(const std::string& app_session_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> sessions_;
    std::uint64_t next_id_;
};

// ADR-0204 (gap-closure task #163). Backs Npcf_UEPolicyControl's individual UE Policy Association
// resource (TS29525). Keyed by a PCF-generated polAssoId -- a distinct id space from
// AmPolicyStore's own polAssoId above (different resource, different YAML, same real 3GPP naming
// convention for the path parameter). Value is a full `PolicyAssociation_Npcf_UEPolicyControl`
// serialized as JSON, same store-shape precedent as AmPolicyStore/SmPolicyStore above.
class UePolicyStore {
public:
    explicit UePolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : associations_(state), next_id_(first_id) {}

    std::string create(nlohmann::json policy_association);
    std::optional<nlohmann::json> get(const std::string& pol_asso_id);
    bool put(const std::string& pol_asso_id, nlohmann::json policy_association);
    bool remove(const std::string& pol_asso_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> associations_;
    std::uint64_t next_id_;
};

// ADR-0204 (gap-closure task #163). Backs Npcf_EventExposure's individual Policy Control Events
// Subscription resource (TS29523). Keyed by a PCF-generated subscriptionId. Value is a full
// `PcEventExposureSubsc` serialized as JSON, same store-shape precedent as the stores above.
class PcEventExposureStore {
public:
    explicit PcEventExposureStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id) {}

    std::string create(nlohmann::json subscription);
    std::optional<nlohmann::json> get(const std::string& subscription_id);
    bool put(const std::string& subscription_id, nlohmann::json subscription);
    bool remove(const std::string& subscription_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> subscriptions_;
    std::uint64_t next_id_;
};

// ADR-0205 (gap-closure task #163, second PCF slice). Backs Npcf_AMPolicyAuthorization's
// individual Application AM Context resource (TS29534). Keyed by a PCF-generated appAmContextId.
// The `events-subscription` subresource (`updateAmEventsSubsc`/`DeleteAmEventsSubsc`) is stored
// nested inside the context's own `evSubsc` field, same real approach the pre-existing
// `Npcf_PolicyAuthorization` app-sessions events-subscription routes already use on
// `AppSessionStore`.
class AppAmContextStore {
public:
    explicit AppAmContextStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : contexts_(state), next_id_(first_id) {}

    std::string create(nlohmann::json context);
    std::optional<nlohmann::json> get(const std::string& app_am_context_id);
    bool put(const std::string& app_am_context_id, nlohmann::json context);
    bool remove(const std::string& app_am_context_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> contexts_;
    std::uint64_t next_id_;
};

// ADR-0205 (gap-closure task #163, second PCF slice). Backs Npcf_MBSPolicyAuthorization's
// individual MBS Application Session Context resource (TS29537). Keyed by a PCF-generated
// contextId.
class MbsAppSessionStore {
public:
    explicit MbsAppSessionStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : contexts_(state), next_id_(first_id) {}

    std::string create(nlohmann::json context);
    std::optional<nlohmann::json> get(const std::string& context_id);
    bool put(const std::string& context_id, nlohmann::json context);
    // The one for a session, and for a part of it if the session depends on the place.
    std::optional<nlohmann::json> of_session(const nlohmann::json& mbs_session_id,
                                             const nlohmann::json& area_policy_id);
    bool remove(const std::string& context_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> contexts_;
    std::uint64_t next_id_;
};

// ADR-0205 (gap-closure task #163, second PCF slice). Backs Npcf_MBSPolicyControl's individual
// MBS Policy resource (TS29537). Keyed by a PCF-generated mbsPolicyId.
class MbsPolicyStore {
public:
    explicit MbsPolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : policies_(state), next_id_(first_id) {}

    std::string create(nlohmann::json policy);
    std::optional<nlohmann::json> get(const std::string& mbs_policy_id);
    bool put(const std::string& mbs_policy_id, nlohmann::json policy);
    bool remove(const std::string& mbs_policy_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> policies_;
    std::uint64_t next_id_;
};

// ADR-0206 (gap-closure task #163, third and final PCF slice). Backs Npcf_PDTQPolicyControl's
// individual PDTQ policy resource (TS29543). Keyed by a PCF-generated pdtqPolicyId.
class PdtqPolicyStore {
public:
    explicit PdtqPolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : policies_(state), next_id_(first_id) {}

    std::string create(nlohmann::json policy);
    std::optional<nlohmann::json> get(const std::string& pdtq_policy_id);
    bool put(const std::string& pdtq_policy_id, nlohmann::json policy);
    bool remove(const std::string& pdtq_policy_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> policies_;
    std::uint64_t next_id_;
};

// ADR-0206 (gap-closure task #163, third and final PCF slice). Backs Npcf_BDTPolicyControl's
// individual BDT policy resource (TS29554). Keyed by a PCF-generated bdtPolicyId.
class BdtPolicyStore {
public:
    explicit BdtPolicyStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : policies_(state), next_id_(first_id) {}

    std::string create(nlohmann::json policy);
    std::optional<nlohmann::json> get(const std::string& bdt_policy_id);
    bool put(const std::string& bdt_policy_id, nlohmann::json policy);
    bool remove(const std::string& bdt_policy_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> policies_;
    std::uint64_t next_id_;
};

} // namespace pcf
