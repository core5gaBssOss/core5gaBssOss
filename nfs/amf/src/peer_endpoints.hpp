#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "equipment_check.hpp"
#include "mns_core/live.hpp"
#include "n26.hpp"
#include "nas_algorithm_selection.hpp"
#include "radio_capability.hpp"
#include "reachability.hpp"
#include "registration_charging.hpp"
#include "session_releases.hpp"
#include "slice_admission.hpp"
#include "slice_authentication.hpp"
#include "smf_selection.hpp"
#include "subscriptions.hpp"
#include "told_messages.hpp"
#include "udm_registration.hpp"
#include "ue_context_backup.hpp"
#include "ue_context_transfer.hpp"
#include "ue_policy_reports.hpp"
#include "uuaa.hpp"

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #109, ADR-0077): AMF's peer NF base URLs,
// loaded from config/amf.json instead of being compile-time literals in ngap_task.cpp and
// ngap_handover.cpp.
//
// Why one struct rather than four more parameters: run_ngap_lifecycle already takes 12, and the
// handlers it dispatches to take 8 or more each. Four separate strings would be threaded through
// every one of them, at every call site. One const& carries the same information and matches the
// "shared by reference across threads" convention run_ngap_lifecycle's own header comment states
// for the stores. It is deliberately a plain aggregate: read-only after construction in main(),
// so it needs no synchronisation of its own.
//
// Deliberately NOT in scope for task #109, so the next reader knows it was decided rather than
// missed: kMcc/kMnc/kSst/kSd stay duplicated between the two translation units. Those are this
// lab's PLMN/slice identity, not a deployment endpoint, and the TU split that forces the
// duplication exists for a real CI compiler-memory reason (see ngap_handover.hpp's own header).
namespace amf {
class AmfReallocation;
class UeArrivals;
class SliceAvailability;
class AiotRelay;
class WarningRelay;
class BroadcastRelay;
} // namespace amf

namespace amf::ngap {

struct PeerEndpoints {
    ToldMessages::Told told; // ADR-1046: what a price wants of the NGAP messages
    std::string ausf_base;
    std::string pcf_base;
    std::string smf_base;

    // ADR-0277: NSACF, for Network Slice Admission Control during Registration
    // (TS 23.501 §5.15.11, TS 23.502 §4.2.2.2.2).
    std::string nsacf_base;

    // ADR-0486: SMSF, for Nsmsf_SMService_Activate during Registration (TS 23.502 §4.13.3.1).
    // Empty disables SMS over NAS: RegistrationAccept then always says "SMS over NAS not allowed".
    std::string smsf_base;

    // AMF's OWN advertised base, not a peer. It is derived in main() from the same address and
    // port AMF registers with NRF rather than given its own config key -- a fifth key would have
    // to be kept in sync with `port` by hand, which is the exact drift this task removes.
    std::string self_base;

    // ADR-0818: operator policy, not a peer -- "IMS voice over PS session supported over 3GPP
    // access" in every REGISTRATION ACCEPT (TS 23.501 5.16.3.2). Carried here because every
    // registration path already has this struct.
    bool ims_voice_over_ps_3gpp = false;

    // ADR-0864: operator policy -- the NAS algorithms allowed, in priority order (TS 33.501
    // 6.7.1.1).
    amf::NasAlgorithmPriority nas_algorithm_priority;

    // ADR-0870: set when `smf_selection` is "nrf"; null, every session goes to smf_base.
    std::string amf_instance_id;
    std::shared_ptr<amf::SmfSelector> smf_selector;

    // ADR-0871: the slices of this network that this AMF serves, told to every gNB at NG Setup.
    // Never empty. A manager can change them while the AMF runs (ADR-0935).
    std::shared_ptr<mns::Live<amf::Nssai>> supported_slices;
    std::string default_dnn; // for a PDU session request without one (ADR-0873); may be empty
    // Set when `slice_admission` is "subscription"; null, every UE may use supported_slices.
    std::shared_ptr<amf::SliceSubscriptions> slice_subscriptions;

    // ADR-0907: set when `slice_authentication` is on and slice_subscriptions is there.
    std::shared_ptr<amf::SliceAuthentication> slice_authentication;

    // UUAA-MM (TS 23.256 5.2.2). The client is null when `uas` is off; the settings hold always.
    amf::UuaaSettings uuaa;
    std::shared_ptr<uas::UavAuthentication> uav_authentication;

    // ADR-0909: set when `radio_capability_ids` is on; null, there are no UE Radio Capability IDs.
    std::shared_ptr<amf::RadioCapabilities> radio_capabilities;
    amf::WarningRelay* warnings = nullptr;     // ADR-0910, N50
    amf::BroadcastRelay* broadcasts = nullptr; // ADR-1096, N11mb
    amf::AiotRelay* aiot = nullptr;            // ADR-0980, the AIOTF; main() owns both
    // N1N2MessageSubscribe (ADR-0976: of the PCF, for UE policies). main() owns it.
    amf::UeN1N2SubscriptionStore* n1n2_subscriptions = nullptr;
    // ADR-0932: null when `nssf_slices.report_availability` is off. main() owns it.
    amf::SliceAvailability* slice_availability = nullptr;
    // ADR-0933: both null when `nssf_slices.ask_at_registration` is off. main() owns them.
    amf::AmfReallocation* reallocation = nullptr;
    amf::UeArrivals* arrivals = nullptr;
    std::string amf_name = "5gc-r19-amf"; // a gNB tells its AMFs apart by it (TS 38.413 9.3.3.21)

    // ADR-0894: set when `equipment_check` is on; null, no phone is asked for its IMEISV.
    std::shared_ptr<amf::EquipmentCheck> equipment_check;

    // ADR-0895: set when `registration_charging` is on; null, no CHF hears of a registration.
    std::shared_ptr<amf::RegistrationCharging> registration_charging;

    // ADR-0896: the AMF's registration at the UDM. Null: the UDM is not told.
    std::shared_ptr<amf::UdmRegistration> udm_registration;

    // ADR-0960: null when `reachability` is off.
    std::shared_ptr<amf::IdlePhones> idle_phones;
    std::optional<std::uint8_t> t3512; // for the REGISTRATION ACCEPT

    std::shared_ptr<amf::UePolicyReports> ue_policy_reports; // ADR-0998: null only in tests

    // ADR-0962: null only in tests.
    std::shared_ptr<amf::SessionReleases> session_releases;

    // ADR-0903: null when `context_transfer` is off.
    std::shared_ptr<amf::OldAmf> old_amf;

    // ADR-0930, N26: null when `n26` is off. main() owns it.
    amf::N26* n26 = nullptr;

    // ADR-0905: null when `context_backup` is off. main() owns it.
    amf::UeContextBackup* context_backup = nullptr;

    // ADR-0877: how many messages of different UEs are handled at the same time; as many requests
    // for new PDU sessions run beside them.
    std::size_t ngap_workers = 64;

    // ADR-0882: how long the source gNB keeps its UE context after the UE has arrived at the target
    // (TS 23.502 4.9.1.3.3 steps 2b and 14a), to forward what it still has.
    std::chrono::milliseconds handover_source_release{2000};
};

inline constexpr const char* kSmContextsPath = "/nsmf-pdusession/v1/sm-contexts";

// The URI of an SM context the AMF stored for a session: the whole URI for an SMF that was
// selected (ADR-0870), else the reference at the configured SMF.
inline std::string sm_context_uri(const PeerEndpoints& peers, const std::string& stored) {
    return stored.starts_with("https://") || stored.starts_with("http://")
               ? stored
               : peers.smf_base + kSmContextsPath + "/" + stored;
}

} // namespace amf::ngap
