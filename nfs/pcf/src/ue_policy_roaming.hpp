#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/roaming.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "ue_policy_delivery.hpp"

// N24 (ADR-0918): the PCF of the visited network and the PCF of the subscriber's network, for the
// UE policies. TS 23.502 4.16.11 to 4.16.13, TS 29.525 4.2.2 to 4.2.5.
namespace pcf::updp {

// The network of a SUPI among the partners; nullptr: a subscriber of none of them.
const sbi_core::roaming::Partner* home_of(const sbi_core::roaming::Settings& networks,
                                          const std::string& supi);

// The role of the visited PCF: it has an association with the home PCF for each visitor's
// association with the AMF, passes the home network's policies on to the UE and the UE's answers
// back. The PTIs towards the UE are its own (TS 29.525 4.2.2.2.1.0).
class VisitorPolicies {
public:
    using Partners = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::roaming::Partner&, sbi_core::http2::ClientRequest)>;
    // Sends the AMF the PolicyUpdate or, at the `/terminate` URI, the TerminationNotification.
    using TellAmf = std::function<void(const std::string& url, const nlohmann::json& body)>;

    VisitorPolicies(const sbi_core::roaming::Settings& networks,
                    Partners partners,
                    DeliveryDeps& deps,
                    DeliveryStore& store,
                    sbi_core::BoundedWorker& worker,
                    TellAmf tell_amf,
                    std::string api_root)
        : networks_(networks), partners_(std::move(partners)), deps_(deps), store_(store),
          worker_(worker), tell_amf_(std::move(tell_amf)), api_root_(std::move(api_root)) {}

    // Npcf_UEPolicyControl_Create at the home PCF for the AMF's PolicyAssociationRequest. What the
    // home PCF answered; nullopt when it gave no association (the visitor has no home policies).
    std::optional<nlohmann::json> create(const std::string& id,
                                         const nlohmann::json& request,
                                         const sbi_core::roaming::Partner& home);
    bool knows(const std::string& id) const;
    // The AMF's PolicyAssociationUpdateRequest; the home PCF's PolicyUpdate.
    std::optional<nlohmann::json> update(const std::string& id, nlohmann::json request);
    void remove(const std::string& id);

    // A PolicyUpdate or the end of the association, from the home PCF. False: unknown, or it comes
    // from another network than the visitor's. `ends`: there was a TerminationNotification.
    bool from_home(const std::string& id,
                   const std::string& network,
                   const nlohmann::json& body,
                   bool ends);
    // A UE policy delivery service message of the UE.
    void from_ue(const std::string& id, const Bytes& message);
    // The AMF did not reach the UE.
    void not_delivered(const std::string& id, const std::string& cause);

private:
    struct Visitor {
        std::string supi;
        std::string amf_uri;
        std::string serving_amf; // its NF instance ID
        const sbi_core::roaming::Partner* home = nullptr;
        std::string at_home;                       // path of the association there
        std::map<std::uint8_t, std::uint8_t> ptis; // ours to the home network's
    };
    std::optional<Visitor> get(const std::string& id) const;
    void queue(const std::string& id, std::function<void()> job);
    void pass_on(const std::string& id, const std::string& ue_policy);
    std::optional<nlohmann::json> report(const std::string& id, nlohmann::json request);
    std::optional<std::uint8_t> own_pti(const std::string& id, std::uint8_t home_pti);

    const sbi_core::roaming::Settings& networks_;
    Partners partners_;
    DeliveryDeps& deps_;
    DeliveryStore& store_;
    sbi_core::BoundedWorker& worker_;
    TellAmf tell_amf_;
    std::string api_root_; // of this PCF as other networks know it
    mutable std::mutex mutex_;
    std::map<std::string, Visitor> visitors_;
};

} // namespace pcf::updp
