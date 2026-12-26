#pragma once

// The HSS's EPC subscriber data (ADR-0796). TS 23.632 V19.2.0 4.1: the HSS reads its subscribers
// from its own EPS User Data Repository over Ud, which is not a service-based interface and is not
// built here. Instead the subscribers are configuration (config/hss.json "subscribers"), loaded at
// start into this in-memory store. DISCLOSED: nothing is persisted -- a restart reloads the
// configured values, so each SQN restarts from its configured value (the UE resynchronises,
// TS 33.102 6.3.5) and registrations, subscriptions and provisioned parameters are lost. One
// replica only: two HSS processes would hand out the same SQN.
//
// The stores are bounded (REVIEW-5ae0ef1 SUS-02, ADR-0535): the operator sets the limits.

#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "aka_crypto/milenage.hpp"

namespace hss {

// The EPC serving nodes the HSS holds for a UE (TS 23.632 6.1.3 / TS 29.563 5.4.2.2): which of an
// MME, an SGSN and an MSC/VLR are registered for it. Configured per subscriber; the HSS has no
// S6a/S6d/Gr/D interface, so nothing registers one at run time.
struct ServingNodes {
    bool mme = false;
    bool sgsn = false;
    bool msc_vlr = false;
};

// ADR-0911, what GBA needs beyond the key: the IMPI of the ISIM, the MSISDN that a Push-NAF may
// name, and the GBA User Security Settings (Guss of TS29562_Nhss_gbaSDM.yaml; null: none).
struct GbaData {
    std::string impi;
    std::string msisdn;
    nlohmann::json guss;
};

struct Subscriber {
    std::string imsi; // digits only, as TS 29.563's request bodies carry it
    aka_crypto::Key128 k{};
    aka_crypto::Key128 opc{};
    aka_crypto::Amf amf{};
    aka_crypto::Sqn sqn{};
    // UeContextInPgwData (TS29563_Nhss_SDM.yaml), as configured; absent = no PGW data.
    std::optional<nlohmann::json> ue_context_in_pgw_data;
    std::optional<std::string> imei;
    std::optional<std::string> imeisv;
    std::optional<nlohmann::json> roaming_plmn; // PlmnId of the last Roaming Status Update
    ServingNodes serving;
    // The MtcProviderInformation values allowed to provision parameters for this UE (TS 29.563
    // 5.6.2.2.1.1). Empty: every MTC provider is refused.
    std::vector<std::string> allowed_mtc_providers;
    GbaData gba;
};

// The key material and SQN for one authentication vector.
struct AvMaterial {
    aka_crypto::Key128 k{};
    aka_crypto::Key128 opc{};
    aka_crypto::Amf amf{};
    aka_crypto::Sqn sqn{};
};

enum class LookupError { UserNotFound, DataNotFound };

// What a SN Deregistration cancelled (TS 29.563 5.4.2.2.2): the serving nodes that were registered
// and are now deleted. No Cancel Location is sent; see main.cpp.
struct CancelledNodes {
    bool mme = false;
    bool sgsn = false;
    bool msc_vlr = false;
};

// SQN + n mod 2^48.
aka_crypto::Sqn sqn_add(const aka_crypto::Sqn& sqn, std::uint64_t n);

// Parses one configured subscriber. Errors name the bad key.
tl::expected<Subscriber, std::string> parse_subscriber(const nlohmann::json& j);

class SubscriberStore {
public:
    explicit SubscriberStore(std::vector<Subscriber> subscribers);

    [[nodiscard]] bool exists(const std::string& imsi) const;

    // The material for the next vector: the stored SQN, which is then advanced by one.
    std::optional<AvMaterial> next_av_material(const std::string& imsi);

    // TS 33.102 6.3.5: verify AUTS against the RAND it answered; if genuine store SQN_MS + 2^16
    // (the UDM's rule, ADR-0037). nullopt: unknown IMSI; false: AUTS did not verify.
    std::optional<bool> resynchronise(const std::string& imsi,
                                      const aka_crypto::Key128& rand,
                                      const aka_crypto::Auts& auts);

    tl::expected<nlohmann::json, LookupError> ue_context_in_pgw_data(const std::string& imsi) const;

    // Applies the TS 29.563 5.4.2.2.2 table for `reason`. nullopt: unknown IMSI.
    std::optional<CancelledNodes> deregister_serving_nodes(const std::string& imsi,
                                                           const std::string& reason);

    // TS 29.563 5.4.2.3: stores the new IMEI or IMEISV. The outer nullopt: unknown IMSI. The inner
    // value: the previously stored (imei, imeisv), or nullopt when none was stored.
    std::optional<std::optional<std::pair<std::optional<std::string>, std::optional<std::string>>>>
    update_imei(const std::string& imsi,
                const std::optional<std::string>& imei,
                const std::optional<std::string>& imeisv);

    bool update_roaming_plmn(const std::string& imsi, const nlohmann::json& plmn_id);

    [[nodiscard]] std::optional<nlohmann::json> roaming_plmn(const std::string& imsi) const;
    [[nodiscard]] std::optional<ServingNodes> serving_nodes(const std::string& imsi) const;
    [[nodiscard]] std::optional<std::vector<std::string>>
    allowed_mtc_providers(const std::string& imsi) const;

    // nullopt: unknown.
    [[nodiscard]] std::optional<GbaData> gba_of(const std::string& imsi) const;
    [[nodiscard]] std::optional<std::string> imsi_of_impi(const std::string& impi) const;
    [[nodiscard]] std::optional<std::string> imsi_of_msisdn(const std::string& msisdn) const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, Subscriber> by_imsi_;
    std::map<std::string, std::string> imsi_by_impi_;
    std::map<std::string, std::string> imsi_by_msisdn_;
};

// Subscriptions of Nhss_SDM (TS 29.563 5.3.2.3-5.3.2.6) and Nhss_EE (5.5.2.2-5.5.2.5), one store
// per API, keyed by subscriptionId; each belongs to the ueId in its resource URI.
struct Subscription {
    std::string ue_id;   // the {ueId} path segment it was created under
    nlohmann::json data; // SubscriptionData / EeSubscription, as created and modified
};

class SubscriptionStore {
public:
    explicit SubscriptionStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    // A new subscriptionId, or the refusal.
    tl::expected<std::string, sbi_core::Refusal> create(const std::string& consumer,
                                                        Subscription subscription);
    std::optional<Subscription> get(const std::string& ue_id, const std::string& id) const;
    // (subscriptionId, data) of every subscription of `ue_id`.
    std::vector<std::pair<std::string, nlohmann::json>> of_ue(const std::string& ue_id) const;
    bool replace(const std::string& ue_id, const std::string& id, nlohmann::json data);
    bool remove(const std::string& ue_id, const std::string& id);

private:
    mutable std::mutex mutex_;
    sbi_core::StoreQuota quota_;
    std::map<std::string, Subscription> by_id_;
};

// Nhss_PP entries (TS 29.563 5.6), keyed by (ueId, afInstanceId).
class PpDataStore {
public:
    explicit PpDataStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    // true: created, false: replaced an existing entry; the refusal when the store is full.
    tl::expected<bool, sbi_core::Refusal> put(const std::string& consumer,
                                              const std::string& ue_id,
                                              const std::string& af_instance_id,
                                              nlohmann::json entry);
    std::optional<nlohmann::json> get(const std::string& ue_id,
                                      const std::string& af_instance_id) const;
    bool remove(const std::string& ue_id, const std::string& af_instance_id);

private:
    static std::string key(const std::string& ue_id, const std::string& af_instance_id);
    mutable std::mutex mutex_;
    sbi_core::StoreQuota quota_;
    std::map<std::string, nlohmann::json> entries_;
};

} // namespace hss
