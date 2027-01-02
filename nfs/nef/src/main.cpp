// nfs/nef: NEF (Network Exposure Function), Nnef_PFDmanagement service (one of NEF's real
// services -- see this file's own "In scope" section for why only this one, not all 14 real NEF
// YAML files, is built this turn). Source:
// specs/5G_APIs-REL-19/TS29551_Nnef_PFDmanagement.yaml (v1.4.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's eleventh NF, third built under the
// continuous move-to-next-NF process (docs/DECISIONS.md ADR-0184).
//
// In scope, agreed with the user before implementation: `docs/CAPABILITY_GAP_ANALYSIS.md`'s "still
// not done" list names NEF as one of the two remaining unbuilt Tier 1 NFs (with SCP). NEF's own
// real spec surface is 14 separate YAML files, ~52 operations total -- too large for one turn as a
// whole (Nnef_EventExposure, Nnef_SMContext, Nnef_SMService, Nnef_UEId, Nnef_Authentication,
// Nnef_TrafficInfluenceData, Nnef_DNAIMapping, Nnef_ECSAddress, Nnef_EASDeployment,
// Nnef_Inference/Training/VFLInference/VFLTraining all remain unbuilt after this turn, a real,
// disclosed deferral, not a claim of NEF completeness). `Nnef_PFDmanagement` (6 real top-level
// operations, the largest single well-defined NEF service) chosen as this turn's slice: it is the
// real, spec-documented consumer-facing counterpart to this project's own already-built UPF-side
// PFCP PFD Management (task #107/ADR-0086, TS 29.244 -- the N4 side SMF already uses to push PFDs
// to UPF), even though the two aren't wired together this turn (real, disclosed, deferred --
// SMF doesn't yet call this NEF API to source the PFDs it pushes onward).
//
// All 6 real top-level operations implemented:
//   GET    {apiRoot}/applications                  Nnef_PFDmanagement_AllFetch
//   POST   {apiRoot}/applications/partialpull       Nnef_PFDmanagement_AppFetchPartialUpdate
//   GET    {apiRoot}/applications/{appId}           Nnef_PFDmanagement_IndAppFetch
//   POST   {apiRoot}/subscriptions                  Nnef_PFDmanagement_CreateSubscr
//   PUT    {apiRoot}/subscriptions/{subscriptionId} Nnef_PFDmanagement_ModifySubscr
//   DELETE {apiRoot}/subscriptions/{subscriptionId} Nnef_PFDmanagement_Unsubscribe
//
// Real, disclosed simplifications/gaps -- stated up front, not discovered in review:
// 1. This YAML has NO operation anywhere that lets a caller WRITE PFD content into NEF -- the real
//    3GPP AF-to-NEF PFD provisioning path is genuinely out of 3GPP's own standardized SBI
//    framework scope (typically OAM/vendor-specific), not just unbuilt here (confirmed by direct
//    read of the full YAML, not assumed). `PfdCatalogStore` is therefore seed()-only, same
//    precedent as several of this project's own other "no live write path exists" stores.
// 2. Because of (1), the real `PfdChangeNotification`/`NotificationPush` callback delivery this
//    API declares (`CreateSubscr`'s own POST callbacks) has NO real trigger this project can ever
//    fire -- PFD content never changes after startup seeding, so there is no real "PFD changed"
//    event to notify about. This project does NOT build a notification-delivery function with no
//    real caller (dead code presented as if it were live infrastructure would be worse than
//    disclosing the gap plainly): `CreateSubscr`/`ModifySubscr`/`Unsubscribe` are real, live,
//    tested CRUD on the subscription resource itself, but no notification is ever sent. A real,
//    disclosed structural gap, not an oversight.
// 3. `AppFetchPartialUpdate`'s real "changed since" comparison
//    (`PfdCatalogStore::get_if_changed_since`) uses lexicographic string comparison of ISO8601 UTC
//    timestamps -- correct for this project's own generated `DateTime` string format (always
//    zero-padded, always UTC/`Z`-suffixed), a real, disclosed narrower assumption than a full
//    calendar-aware datetime comparison would need for arbitrary input formats.
//
// UPDATE (ADR-0207, gap-closure task #164, first of NEF's own remaining Tier-A slices):
// `Nnef_SMService` (TS29541, 1 op: SendSMS -- real `multipart/related` handling reusing the
// already-wired `SmsData`/`SmsDeliveryData` types from `TS29577_Nipsmgw_SMService.yaml`, same
// pattern as `nfs/smsf`'s own `SendMtSMS`, ADR-0188), `Nnef_UEId` (TS29591, 2 ops: FetchUEId,
// UEIDMappingInfoRetrieval), `Nnef_DNAIMapping` (TS29591 paths +
// `TS29522_DNAIMapping.yaml` schemas, 3 ops: create/get/delete subscription), and
// `Nnef_EASDeployment` (TS29591, 3 ops: create/get/delete subscription) added -- 4 of NEF's
// remaining 13 real Tier-A gaps (9 remain: `Nnef_SMContext`, `Nnef_ECSAddress`,
// `Nnef_EventExposure`, `Nnef_Inference`, `Nnef_TrafficInfluenceData`, `Nnef_Training`,
// `Nnef_VFLInference`, `Nnef_VFLTraining`, `Nnef_Authentication`). Real finding: unlike prior
// cross-file `$ref` cases in this project, `TS29591_Nnef_DNAIMapping.yaml` itself owns zero
// schemas (its request/response types are entirely `$ref`'d from the separate, real
// `TS29522_DNAIMapping.yaml`) -- `tools/sbi-codegen` only emits a real output file for a YAML that
// owns at least one schema, so `TS29522_DNAIMapping.yaml` needed its own, additional pilot-set
// entry for `DnaiMapSub`/`DnaiMapUpdateNotif` to actually generate; the prior "only the
// entry-point file needs adding" rule (confirmed by reading `loader.py`, ADR-0193/ADR-0201) holds
// for common-data groupings folded into `TS26510_CommonData_grp.hpp`, but not for a distinct,
// separately-numbered 3GPP schema file like this one. Disclosed: `FetchUEId`/
// `UEIDMappingInfoRetrieval` both real-`204` ("does not exist") since this NEF has no real
// roaming H-NEF/internal-UE-identity mapping database to look anything up in, matching the real
// YAML's own documented semantics for that case, not a fabricated lookup. `SendSMS` carries the
// same disclosed non-scope as `nfs/smsf`'s own `SendMtSMS`: no real TS 24.011 SMS-DELIVER-REPORT
// encoder and no real onward IP-SM-GW/SMSF relay exist in this build.
//
// UPDATE (ADR-0208, gap-closure task #164, second NEF slice): `Nnef_SMContext` (TS29541, 4 ops:
// Create/Delete(release)/Update/Deliver -- real `multipart/related` on Deliver, same disclosed
// non-scope as SendSMS above: no real onward NIDD MT/MO relay exists), `Nnef_Authentication`
// (TS29256, 1 op: UAV authentication -- was an honest fixed `403` `UAVAuthFailure` while no USS
// existed; UPDATE ADR-0798: relayed to the USS over Naf_Authentication, TS29255), and
// `Nnef_ECSAddress` (TS29591 paths + `TS29522_ECSAddress.yaml` schemas, 5 ops: subscription
// create/get/put/patch/delete, real RFC 7396 merge-patch on PATCH) added -- 3 more of NEF's
// remaining 9 real Tier-A gaps (6 remain: `Nnef_EventExposure`, `Nnef_Inference`,
// `Nnef_TrafficInfluenceData`, `Nnef_Training`, `Nnef_VFLInference`, `Nnef_VFLTraining`). Real
// finding: adding `Nnef_SMContext`/`Nnef_Authentication` to the pilot set collided not just with
// NEF's own types but with **other NFs'** already-shipping ones -- `SmContextCreateData`/
// `SmContextCreatedData`/`SmContextUpdateData`/`SmContextReleaseData`/`SmContextStatusNotification`
// (real `Nsmf_PDUSession` schemas) and `DeliverReqData` (already `_Nsmf_NIDD`-suffixed from
// ADR-0201) both picked up a new same-named collision from this slice's own `Nnef_SMContext`
// schemas; `AuthResult` (real `Nausf_UEAuthentication` schema) collided with this slice's own
// differently-valued `Nnef_Authentication` `AuthResult`. Fixed 9 bare-name references in
// `nfs/smf/src/main.cpp`, 2 in `nfs/amf/src/ngap_task.cpp`, 8 in `nfs/ausf/src/main.cpp`, and 5
// across two integration test files to the newly-suffixed real generated names -- pure renames, no
// behavioral change (see ADR-0208 for full detail and the explicit SMF/AMF/AUSF re-verification).
//
// UPDATE (ADR-0209, gap-closure task #164, third NEF slice): `Nnef_EventExposure` (TS29591, 4 ops:
// Create/Get/Replace(PUT)/Delete subscription) added -- 8 of NEF's remaining 13 real Tier-A gaps
// (5 remain: `Nnef_Inference`, `Nnef_TrafficInfluenceData`, `Nnef_Training`, `Nnef_VFLInference`,
// `Nnef_VFLTraining`). Same real, disclosed non-scope as every other EventExposure-family gap
// closed this project: the subscription resource is real, live CRUD, but no notification is ever
// actually fired (no real cross-NF event-detection pipeline exists to trigger one). Two real
// findings beyond the gap itself, both fully disclosed in ADR-0209: (1) a real `tools/sbi-codegen`
// limitation -- `TS26512_EventExposure.yaml`'s own real "abstract base (`items: {}`, deliberately
// unconstrained) narrowed by a concrete allOf subtype" pattern tripped the generator's existing
// allOf-conflict safety check (ADR-0190); fixed properly in the shared generator itself
// (`schema_to_ir.py`'s new `_is_opaque_type_ref` helper), not routed around. (2) That fix's own
// real, disclosed, project-wide consequence -- pulling in the two dependency files this required
// (`TS26512_EventExposure.yaml`, `TS29517_Naf_EventExposure.yaml`) bridged a real cyclic `$ref`
// into this project's pre-existing giant common-data SCC group, renaming its own generated file
// project-wide (`TS29122_CommonData_grp.hpp` -> `TS26510_CommonData_grp.hpp`, deterministic per
// `render.py`'s own naming rule), which broke 21 real `#include` lines across `nfs/`/`tests/`
// until fixed as a mechanical rename -- see ADR-0209 for the full file list and re-verification.
//
// UPDATE (ADR-0210, gap-closure task #164, fourth and final NEF slice): `Nnef_TrafficInfluenceData`
// (TS29591, 4 ops: Create/Get/Replace/Delete, real `anyOf: [{required:[dnns]},
// {required:[snssais]}]` constraint enforced explicitly since it isn't expressible in the generated
// struct's own required fields), `Nnef_Inference` (TS29591, 4 ops:
// Create/Update/PartialUpdate/Delete -- real, disclosed: no GET operation exists on this resource
// at all), `Nnef_Training` (TS29591, same real 4-op/no-GET shape), `Nnef_VFLInference` (TS29591, 5
// ops: Create/Get/Update/PartialUpdate/Delete), and `Nnef_VFLTraining` (TS29591, same real 5-op
// shape, real, disclosed: unlike every other NEF subscription resource this project has built, only
// `vflTrainSubs` is required here -- notifUri/notifCorrId are genuinely optional per this YAML's
// own schema) added -- **the last 5 of NEF's 13 real Tier-A gaps, closing task #164 completely: all
// 14 of NEF's own real YAML files (13 Tier-A + the original `Nnef_PFDmanagement`, ADR-0185) are now
// built.** Real finding: this slice's own dependency files (`TS29519_Application_Data.yaml`,
// `TS29530_Naf_Inference.yaml`, `TS29520_Nnwdaf_EventsSubscription.yaml`,
// `TS29530_Naf_Training.yaml`, `TS29520_Nnwdaf_VFLInference.yaml`,
// `TS29520_Nnwdaf_VFLTraining.yaml`) bridged a cyclic `$ref` that absorbed `Nnef_PFDmanagement`'s
// own schemas into the shared `TS26510_CommonData_grp.hpp` group -- its own standalone generated
// header stopped existing, breaking this file's own
// `#include "TS26510_CommonData_grp.hpp" // was TS29551_Nnef_PFDmanagement.hpp; merged into the
// group by ADR-0358's regeneration` line, fixed by removing it (the shared group header was already
// included). See ADR-0210 for the full disclosure, including two real bugs of my own caught via
// live verification (fabricated nested-object field shapes in the new test file's own bodies, and
// the resulting `400`s re-triggering the known `ASSERT`-before-cleanup leaked-process bug class
// from ADR-0204).
//
// UPDATE (ADR-0487): LI IRI-POI (li_poi.hpp), disabled unless config/nef.json li_poi.enabled --
// NEFAFSessionWithQoSProvision (TS 33.128 clause 7.7.6.1.2) on the AsSessionWithQoS
// create/update/patch/revoke handlers; the other NEF LI cases and why they wait are in ADR-0487.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "ambient_iot.hpp"
#include "area_count.hpp"
#include "background_data.hpp"
#include "capif_aef/exposer.hpp"
#include "expiry.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "mbs_broadcasts.hpp"
#include "mbs_sessions.hpp"
#include "mbs_tmgi.hpp"
#include "monitoring_mapping.hpp"
#include "qos_mapping.hpp"
#include "racs.hpp"
// TS29122_AsSessionWithQoS.hpp (ADR-0315) merged into TS26510_CommonData_grp.hpp once TS29565
// joined the codegen (ADR-0498).
#include "TS29122_ChargeableParty.hpp"        // ADR-0326
#include "TS29122_DeviceTriggering.hpp"       // ADR-0324
#include "TS29122_ECRControl.hpp"             // ADR-0327
#include "TS29122_GMDviaMBMSbyMB2.hpp"        // ADR-0327
#include "TS29122_GMDviaMBMSbyxMB.hpp"        // ADR-0327
#include "TS29122_MonitoringEvent.hpp"        // ADR-0316
#include "TS29122_NIDD.hpp"                   // ADR-0327
#include "TS29122_NpConfiguration.hpp"        // ADR-0324
#include "TS29122_ReportingNetworkStatus.hpp" // ADR-0324
#include "TS29175_Nimsas_ImsEE.hpp"
#include "TS29256_Nnef_Authentication.hpp"
#include "TS29522_5GLANParameterProvision.hpp"  // ADR-0323
#include "TS29522_ACSParameterProvision.hpp"    // ADR-0322
#include "TS29522_AIoT_grp.hpp"                 // ADR-0327
#include "TS29522_AKMA.hpp"                     // ADR-0327
#include "TS29522_ASTI.hpp"                     // ADR-0324
#include "TS29522_AddressingParamProvision.hpp" // ADR-0323
#include "TS29522_AnalyticsExposure.hpp"        // ADR-0324
#include "TS29522_ApplyingBdtPolicy.hpp"        // ADR-0326
#include "TS29522_CagInfoParamProvision.hpp"    // ADR-0323
#include "TS29522_DNAIMapping.hpp"
#include "TS29522_EASDeployment.hpp"                // ADR-0327
#include "TS29522_ECSAddress.hpp"                   // ADR-0327
#include "TS29522_EcsAddressProvision.hpp"          // ADR-0326
#include "TS29522_GroupParametersProvisioning.hpp"  // ADR-0323
#include "TS29522_IPTVConfiguration.hpp"            // ADR-0322
#include "TS29522_ImsEventExposure.hpp"             // ADR-0324
#include "TS29522_ImsParamProvision.hpp"            // ADR-0326
#include "TS29522_ImsSessionManagement.hpp"         // ADR-0326
#include "TS29522_LpiParameterProvision.hpp"        // ADR-0322
#include "TS29522_MBSGroupMsgDelivery.hpp"          // ADR-0326
#include "TS29522_MBSSession.hpp"                   // ADR-0327
#include "TS29522_MBSTMGI.hpp"                      // ADR-0327
#include "TS29522_MemberUESelectionAssistance.hpp"  // ADR-0326
#include "TS29522_MoLcsNotify.hpp"                  // ADR-0327
#include "TS29522_PDTQPolicyNegotiation.hpp"        // ADR-0326
#include "TS29522_RSLPPIParametersProvisioning.hpp" // ADR-0326
#include "TS29522_SliceParamProvision.hpp"          // ADR-0323
#include "TS29522_TimeSyncExposure.hpp"             // ADR-0327
#include "TS29522_UAVFlightAssistance.hpp"          // ADR-0327
#include "TS29522_UEAddress.hpp"                    // ADR-0327
#include "TS29522_UEId.hpp"                         // ADR-0319
#include "TS29522_VFLInference.hpp"                 // ADR-0326
#include "TS29522_VFLNFDiscovery.hpp"               // ADR-0327
#include "TS29522_VFLTraining.hpp"                  // ADR-0326
#include "TS29532_Nmbsmf_MBSSession.hpp"
#include "TS29541_Nnef_SMContext.hpp"
#include "TS29565_Ntsctsf_ASTI.hpp"
#include "TS29577_Nipsmgw_SMService.hpp"
#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp"
#include "TS29580_Nmbsf_MBSUserService.hpp"
#include "TS29591_Nnef_EASDeployment.hpp"
#include "TS29591_Nnef_ECSAddress.hpp"
#include "TS29591_Nnef_Inference.hpp"
#include "TS29591_Nnef_TrafficInfluenceData.hpp"
#include "TS29591_Nnef_Training.hpp"
#include "TS29591_Nnef_UEId.hpp"
#include "TS29591_Nnef_VFLInference.hpp"
#include "TS29591_Nnef_VFLTraining.hpp"
#include "analytics_exposure.hpp"
#include "consent.hpp"
#include "ims_events.hpp"
#include "influence.hpp"
#include "li_poi.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "slice_status.hpp"
#include "stores.hpp"
#include "time_distribution.hpp"
#include "uav_auth.hpp" // ADR-0798
#include "ue_identity.hpp"
#include "vn_group_provision.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/nef/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/nef/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "NEF";
constexpr const char* kApiRoot = "/nnef-pfdmanagement/v1";
// ADR-0207 (gap-closure task #164, first NEF slice). Real api roots confirmed from each YAML's
// own `servers:` block.
constexpr const char* kSmServiceApiRoot = "/nnef-smservice/v1";
constexpr const char* kUeIdApiRoot = "/nnef-ueid/v1";
constexpr const char* kDnaiMappingApiRoot = "/nnef-dnai-mapping/v1";
constexpr const char* kEasDeploymentApiRoot = "/nnef-eas-deployment/v1";
// ADR-0208 (gap-closure task #164, second NEF slice).
constexpr const char* kSmContextApiRoot = "/nnef-smcontext/v1";
constexpr const char* kAuthenticationApiRoot = "/nnef-authentication/v1";
constexpr const char* kEcsAddressApiRoot = "/nnef-ecs-addr-cfg-info/v1";
// ADR-0209 (gap-closure task #164, third NEF slice).
constexpr const char* kEventExposureApiRoot = "/nnef-eventexposure/v1";
// ADR-0210 (gap-closure task #164, fourth and final NEF slice).
constexpr const char* kTrafficInfluenceDataApiRoot = "/nnef-traffic-influence-data/v1";
// ADR-0302: the AF-FACING northbound API (TS 29.522), as distinct from the Nnef_* NF-facing
// services above. This is the "exposure" NEF is named for, and ADR-0294 found the whole surface
// missing.
constexpr const char* kAfTrafficInfluenceApiRoot = "/3gpp-traffic-influence/v1";
// ADR-0315: the AF-facing QoS request API (TS 29.122), second of the 57 AF-facing services.
constexpr const char* kAfAsSessionWithQosApiRoot = "/3gpp-as-session-with-qos/v1";
// ADR-0316: the AF-facing event-monitoring API (TS 29.122), third of the 57.
constexpr const char* kAfMonitoringEventApiRoot = "/3gpp-monitoring-event/v1";
// In place of a GPSI as the source of an AF's monitoring subscription (AfMonitoringSubStore).
constexpr const char* kAtNsacf = "nsacf";
// ADR-0319: the AF-facing UE identifier API (TS 29.522), fourth of the 57.
constexpr const char* kAfUeIdApiRoot = "/3gpp-ueid/v1";
// ADR-0321: the AF-facing service-parameter provisioning API (TS 29.522), fifth of the 57.
constexpr const char* kAfServiceParamApiRoot = "/3gpp-service-parameter/v1";
// ADR-0322: three more AF-facing provisioning services (TS 29.522), sixth through eighth of 57.
constexpr const char* kAfIptvApiRoot = "/3gpp-iptvconfiguration/v1";
constexpr const char* kAfLpiApiRoot = "/3gpp-lpi-pp/v1";
constexpr const char* kAfAcsApiRoot = "/3gpp-acs-pp/v1";
// ADR-0323: the four `/pp`-shaped parameter-provisioning services (TS 29.522), ninth through
// twelfth of the 57.
// ADR-0323: the `/pp` services have no {afId} in their paths, so their documents share one
// namespace rather than being invented into per-AF buckets the spec does not define.
constexpr const char* kPpNamespace = "pp";
constexpr const char* kAfCagPpApiRoot = "/3gpp-caginfo-pp/v1";
constexpr const char* kAfAddrPpApiRoot = "/3gpp-addr-pp/v1";
constexpr const char* kAfSlicePpApiRoot = "/3gpp-slice-pp/v1";
constexpr const char* kAfGroupPpApiRoot = "/3gpp-grp-pp/v1";
// ADR-0324: eight more AF-facing services (TS 29.122 and TS 29.522), thirteenth
// through twentieth of the 57.
constexpr const char* kAfDeviceTriggerApiRoot = "/3gpp-device-triggering/v1";
constexpr const char* kAfNpConfigApiRoot = "/3gpp-network-parameter-configuration/v1";
constexpr const char* kAfNetStatusApiRoot = "/3gpp-net-stat-report/v1";
constexpr const char* kAfBdtApiRoot = "/3gpp-bdt/v1";
constexpr const char* kAfAnalyticsApiRoot = "/3gpp-analyticsexposure/v1";
constexpr const char* kAfAstiApiRoot = "/3gpp-asti/v1";
// ADR-0326: fifteen more AF services. Every root below is the YAML's servers[0].url,
// checked by the api_root_conformance ctest added in ADR-0325.
constexpr const char* kAfChargeablePartyApiRoot =
    "/3gpp-chargeable-party/v1";                               // TS29122_ChargeableParty
constexpr const char* kAf5glanPpApiRoot = "/3gpp-5glan-pp/v1"; // TS29522_5GLANParameterProvision
constexpr const char* kAfAmInfluenceApiRoot = "/3gpp-am-influence/v1"; // TS29522_AMInfluence
constexpr const char* kAfApplyBdtApiRoot =
    "/3gpp-applying-bdt-policy/v1";                                    // TS29522_ApplyingBdtPolicy
constexpr const char* kAfDnaiMappingApiRoot = "/3gpp-dnai-mapping/v1"; // TS29522_DNAIMapping
constexpr const char* kAfEcsAddrProvApiRoot =
    "/3gpp-ecs-address-provision/v1";                      // TS29522_EcsAddressProvision
constexpr const char* kAfImsPpApiRoot = "/3gpp-ims-pp/v1"; // TS29522_ImsParamProvision
constexpr const char* kAfImsSmApiRoot = "/3gpp-ims-sm/v1"; // TS29522_ImsSessionManagement
constexpr const char* kAfMbsGroupMsgApiRoot =
    "/3gpp-mbs-group-msg/v1"; // TS29522_MBSGroupMsgDelivery
constexpr const char* kAfMsEventApiRoot = "/3gpp-ms-event-exposure/v1"; // TS29522_MSEventExposure
constexpr const char* kAfMusaApiRoot = "/3gpp-musa/v1"; // TS29522_MemberUESelectionAssistance
constexpr const char* kAfPdtqApiRoot =
    "/3gpp-pdtq-policy-negotiation/v1"; // TS29522_PDTQPolicyNegotiation
constexpr const char* kAfRslppiPpApiRoot =
    "/3gpp-rslppi-pp/v1"; // TS29522_RSLPPIParametersProvisioning
constexpr const char* kAfVflInferApiRoot = "/3gpp-vfl-inference/v1"; // TS29522_VFLInference
constexpr const char* kAfVflTrainApiRoot = "/3gpp-vfl-training/v1";  // TS29522_VFLTraining
// ADR-0327: the remaining multi-path AF services. Roots from servers[0].url.
constexpr const char* kAfCpProvApiRoot =
    "/3gpp-cp-parameter-provisioning/v1";                     // TS29122_CpProvisioning
constexpr const char* kAfEcrApiRoot = "/3gpp-ecr-control/v1"; // TS29122_ECRControl
constexpr const char* kAfGmdMb2ApiRoot =
    "/3gpp-group-message-delivery-mb2/v1"; // TS29122_GMDviaMBMSbyMB2
constexpr const char* kAfGmdXmbApiRoot =
    "/3gpp-group-message-delivery-xmb/v1";                       // TS29122_GMDviaMBMSbyxMB
constexpr const char* kAfNiddApiRoot = "/3gpp-nidd/v1";          // TS29122_NIDD
constexpr const char* kAfPfdApiRoot = "/3gpp-pfd-management/v1"; // TS29122_PfdManagement
constexpr const char* kAfAiotApiRoot = "/3gpp-aiot/v1";          // TS29522_AIoT
constexpr const char* kAfAkmaApiRoot = "/3gpp-akma/v1";          // TS29522_AKMA
constexpr const char* kAfAmPolicyAuthApiRoot =
    "/3gpp-am-policyauthorization/v1"; // TS29522_AMPolicyAuthorization
constexpr const char* kAfEasDeployApiRoot = "/3gpp-eas-deployment/v1"; // TS29522_EASDeployment
constexpr const char* kAfEcsAddressApiRoot = "/3gpp-ecs-address/v1";   // TS29522_ECSAddress
constexpr const char* kAfMbsSessionApiRoot = "/3gpp-mbs-session/v1";   // TS29522_MBSSession
constexpr const char* kAfMbsServiceApiRoot = "/3gpp-mbs-us/v1";        // TS29522_MBSUserService
constexpr const char* kAfMbsIngestApiRoot = "/3gpp-mbs-ud-ingest/v1";  // TS29522_MBSUserDataIngest
constexpr const char* kAfMbsTmgiApiRoot = "/3gpp-mbs-tmgi/v1";         // TS29522_MBSTMGI
constexpr const char* kAfMoLcsApiRoot = "/3gpp-mo-lcs-notify/v1";      // TS29522_MoLcsNotify
constexpr const char* kAfTimeSyncApiRoot = "/3gpp-time-sync/v1";       // TS29522_TimeSyncExposure
constexpr const char* kAfUavFaApiRoot = "/3gpp-uav-fa/v1";         // TS29522_UAVFlightAssistance
constexpr const char* kAfUeAddressApiRoot = "/3gpp-ue-address/v1"; // TS29522_UEAddress
constexpr const char* kAfVflDiscApiRoot = "/3gpp-vfl-nf-discovery/v1"; // TS29522_VFLNFDiscovery
constexpr const char* kAfImsEventApiRoot = "/3gpp-ims-ee/v1";
constexpr const char* kInferenceApiRoot = "/nnef-inference/v1";
constexpr const char* kTrainingApiRoot = "/nnef-training/v1";
constexpr const char* kVflInferenceApiRoot = "/nnef-vfl-inference/v1";
constexpr const char* kVflTrainingApiRoot = "/nnef-vfl-training/v1";

// 404 causes (SBI-03, ADR-0601). An unknown Individual ... Subscription resource (YAML tag) answers
// SUBSCRIPTION_NOT_FOUND (TS 29.500 table 5.2.7.2-1), on GET too, as ADR-0589/ADR-0590 did; so
// does a monitoring notification for an unknown subscription. Nnef_SMContext release/update/
// deliver answer CONTEXT_NOT_FOUND (TS 29.541 table 6.1.7.3-1). An unknown Individual MBS Session
// answers MBS_SESSION_CONTEXT_NOT_FOUND (TS 29.522 table 5.20.7.3-1). The other 404s keep no cause:
// their APIs define none for an unknown resource.

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Real, illustrative seed data -- see this file's own top comment, simplification 1, for why no
// live write path exists to populate this instead.
void seed_pfd_catalog(nef::PfdCatalogStore& store) {
    sbi_gen::PfdContent content;
    content.pfdId = "pfd1";
    content.urls = std::vector<std::string>{"^https://video\\.example\\.com/.*$"};

    sbi_gen::PfdDataForApp app1;
    app1.applicationId = "app-video-streaming";
    app1.pfds = std::vector<sbi_gen::PfdContent>{content};
    app1.pfdTimestamp = "2026-01-01T00:00:00Z";
    store.seed("app-video-streaming", json(app1));
}

// ADR-0302: an AF's TrafficInfluSub becomes a real TS 29.519 TrafficInfluData in UDR.
//
// This is the whole point of the feature. ADR-0294's finding was that this NEF's only outbound
// HTTP was NRF registration -- everything else landed in an in-process map. Traffic-influence data
// that never reaches UDR influences nothing: SMF reads it from UDR, and an in-process copy is
// invisible to it. free5GC's own NEF does the same thing (AppDataInfluenceDataPut).
//
// Real, disclosed field mapping -- only fields present in BOTH schemas are carried, nothing is
// synthesised:
//   afAppId, dnn, snssai, ethTrafficFilters, trafficFilters (-> TrafficInfluData's own
//   `trafficFilters`), trafficRoutes, appReloInd, supi/gpsi/ipv4Addr/ipv6Addr, externalGroupId
//   (-> interGroupId), trafficDataSets.
// TrafficInfluSub fields with no TrafficInfluData counterpart (afServiceId, afTransId,
// subscribedEvents, notificationDestination, the geo/temporal validity sets) stay in NEF's own
// copy of the subscription and are NOT invented into the UDR record.
sbi_gen::TrafficInfluData
to_traffic_influ_data(const sbi_gen::TrafficInfluSub_TrafficInfluence& s) {
    sbi_gen::TrafficInfluData d{};
    d.afAppId = s.afAppId;
    d.appReloInd = s.appReloInd;
    d.dnn = s.dnn;
    d.snssai = s.snssai;
    d.ethTrafficFilters = s.ethTrafficFilters;
    d.trafficFilters = s.trafficFilters;
    d.trafficRoutes = s.trafficRoutes;
    d.ipv4Addr = s.ipv4Addr;
    d.ipv6Addr = s.ipv6Addr;
    d.trafficDataSets = s.trafficDataSets;
    d.sfcIdDl = s.sfcIdDl;
    d.sfcIdUl = s.sfcIdUl;
    d.metadata = s.metadata;
    d.candDnaiInd = s.candDnaiInd;
    d.tempValidities = s.tempValidities;
    d.subscribedEvents = s.subscribedEvents;
    // NOT mapped, each for a real reason rather than an oversight:
    //   * `gpsi` and `anyUeInd`: nef::influence::Broker puts the SUPI from the UDM, or "AnyUE",
    //     in the record (ADR-0883).
    //   * `externalGroupId` (an External-Group-Id) is not `interGroupId` (an Internal-Group-Id):
    //     the broker asks the UDM for that one (Nudm_SDM GroupIdentifiers).
    return d;
}

sbi_core::http2::Response no_traffic_influence_subscription() {
    return sbi_core::http2::problem_response(
        404, "Not Found", "No such traffic influence subscription", "SUBSCRIPTION_NOT_FOUND");
}

// ADR-0315: an AF's QoS request becomes a real PCF application session.
//
// This is the AsSessionWithQoS analogue of ADR-0302's traffic-influence brokering, and the same
// principle decides it: a NEF that records an AF's QoS request and tells nobody has authorised
// nothing. PCF is what actually installs QoS, via Npcf_PolicyAuthorization app-sessions -- an
// endpoint this project already implements.
//
// ADR-0519 (TS 23.502 4.15.6.6 steps 3 and 6): the request carries the AF's UE address, dnn,
// slice, flows and QoS reference as one media component, and subscribes the resource-allocation
// events plus the AF's own `events` (nef::app_session_request, qos_mapping.hpp, for the mapping).
// Not mapped: `ethFlowInfo` (Ethernet flows), `sponsorInfo`, alternative QoS and the TS 29.122
// R19 extended-QoS members; `gpsi`/`extGroupId` go through the TSCTSF (ADR-0498), not here.
std::optional<std::string>
create_pcf_app_session(sbi_core::http2::Client& pcf_client,
                       const std::string& pcf_base_url,
                       const std::string& nef_callback_uri,
                       const sbi_gen::AsSessionWithQoSSubscription& sub) {
    sbi_gen::AppSessionContext context{};
    context.ascReqData = nef::app_session_request(sub, nef_callback_uri);
    for (const auto& event : nef::pcf_events_for(sub).not_subscribed) {
        spdlog::warn("nef: AF event {} is not subscribed at the PCF (not mapped in this build)",
                     event);
    }

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = pcf_base_url + "/npcf-policyauthorization/v1/app-sessions";
    http_req.headers.emplace("content-type", "application/json");
    http_req.body = nlohmann::json(context).dump();
    auto resp = pcf_client.send(http_req);
    if (!resp.has_value() || resp->status >= 300) {
        spdlog::warn("nef: PCF app-session creation failed (status={}) -- the AF's QoS request is "
                     "recorded at NEF but NOTHING has authorised it",
                     resp.has_value() ? resp->status : 0);
        return std::nullopt;
    }
    // The app-session id comes back in Location; it is what DELETE needs later.
    if (const auto location = resp->headers.find("location"); location != resp->headers.end()) {
        const auto slash = location->second.rfind('/');
        if (slash != std::string::npos) {
            const auto id = location->second.substr(slash + 1);
            spdlog::info("nef: PCF app-session {} created for an AF QoS request", id);
            return id;
        }
    }
    spdlog::warn("nef: PCF accepted the app-session but returned no Location -- it cannot be "
                 "deleted later, so it is treated as not created");
    return std::nullopt;
}

// ADR-0519 (TS 23.502 4.15.6.6a steps 3-4): an AF update reaches the PCF as
// Npcf_PolicyAuthorization_Update -- a merge patch of AppSessionContextUpdateData from what the
// AF's old subscription asked for to what the new one asks for, so a removed flow or QoS
// reference is removed at the PCF too. Disclosed, as for create: a PCF failure is logged and the
// AF's update still stands at the NEF.
void update_pcf_app_session(sbi_core::http2::Client& pcf_client,
                            const std::string& pcf_base_url,
                            const std::string& app_session_id,
                            const sbi_gen::AsSessionWithQoSSubscription& before,
                            const sbi_gen::AsSessionWithQoSSubscription& after) {
    const auto patch = nef::pcf_update_patch(before, after);
    if (patch.empty()) {
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "PATCH";
    req.url = pcf_base_url + "/npcf-policyauthorization/v1/app-sessions/" + app_session_id;
    req.headers.emplace("content-type", "application/merge-patch+json");
    req.body = json{{"ascReqData", patch}}.dump();
    auto resp = pcf_client.send(req);
    if (!resp.has_value() || resp->status >= 300) {
        spdlog::warn("nef: PCF app-session {} was not updated (status={}) -- the AF's update is "
                     "recorded at NEF but the PCF still holds the previous request",
                     app_session_id,
                     resp.has_value() ? resp->status : 0);
    }
}

void delete_pcf_app_session(sbi_core::http2::Client& pcf_client,
                            const std::string& pcf_base_url,
                            const std::string& app_session_id) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST"; // real Npcf_PolicyAuthorization: delete is a POST to .../delete
    req.url =
        pcf_base_url + "/npcf-policyauthorization/v1/app-sessions/" + app_session_id + "/delete";
    req.headers.emplace("content-type", "application/json");
    req.body = "{}";
    auto resp = pcf_client.send(req);
    if (!resp.has_value() || resp->status >= 300) {
        spdlog::warn("nef: PCF app-session {} could not be deleted (status={}) -- the QoS "
                     "authorisation may outlive the AF subscription that created it",
                     app_session_id,
                     resp.has_value() ? resp->status : 0);
    }
}

// ADR-0316: the AF's MonitoringType -> the Nudm_EE EventType UDM actually understands.
//
// These are two DIFFERENT enums for overlapping concepts, and the differences are the whole
// reason this needs a function rather than a cast:
//
//   * `CHANGE_OF_IMSI_IMEI_ASSOCIATION` (TS 29.122, EPC naming) is
//     `CHANGE_OF_SUPI_PEI_ASSOCIATION` in Nudm_EE (5GC naming). Same event, different era's
//     vocabulary.
//   * `UE_REACHABILITY` is ONE value for the AF but splits into `UE_REACHABILITY_FOR_DATA` and
//     `UE_REACHABILITY_FOR_SMS` in Nudm_EE. The AF schema carries the discriminator itself --
//     `reachabilityType` (SMS|DATA) -- so this is resolved from the request rather than guessed.
//     An AF that asks for reachability without saying which gets DATA, which is what the field's
//     own absence conventionally means for a data-oriented exposure API; that default is stated
//     here rather than buried.
//   * Everything else is name-identical and mapped 1:1.
//
// A MonitoringType with no Nudm_EE counterpart returns nullopt and the subscription is REJECTED
// rather than silently created with a wrong event type -- a monitoring subscription that reports
// the wrong event is worse than one that was refused.
std::optional<std::string>
monitoring_type_to_ee_event(const sbi_gen::MonitoringEventSubscription& sub) {
    const auto& type = sub.monitoringType.value;
    if (type == sbi_gen::MonitoringType::UE_REACHABILITY) {
        const bool sms = sub.reachabilityType.has_value() &&
                         sub.reachabilityType->value == sbi_gen::ReachabilityType::SMS;
        return sms ? sbi_gen::EventType_Nudm_EE::UE_REACHABILITY_FOR_SMS
                   : sbi_gen::EventType_Nudm_EE::UE_REACHABILITY_FOR_DATA;
    }
    if (type == sbi_gen::MonitoringType::CHANGE_OF_IMSI_IMEI_ASSOCIATION) {
        return sbi_gen::EventType_Nudm_EE::CHANGE_OF_SUPI_PEI_ASSOCIATION;
    }
    if (type == sbi_gen::MonitoringType::LOSS_OF_CONNECTIVITY ||
        type == sbi_gen::MonitoringType::LOCATION_REPORTING ||
        type == sbi_gen::MonitoringType::ROAMING_STATUS ||
        type == sbi_gen::MonitoringType::PDN_CONNECTIVITY_STATUS ||
        type == sbi_gen::MonitoringType::COMMUNICATION_FAILURE ||
        type == sbi_gen::MonitoringType::AVAILABILITY_AFTER_DDN_FAILURE) {
        return type; // name-identical in both enums
    }
    return std::nullopt;
}

// ADR-0316: which UE this subscription monitors, in the form UDM's Nudm_EE path expects.
//
// The AF identifies a UE by EXTERNAL identifier (`externalId`, an NAI) or `msisdn`; Nudm_EE's
// `{ueIdentity}` takes a GPSI. `externalId` IS a GPSI in its `extid-` form and an MSISDN is a GPSI
// in its `msisdn-` form, so this is a real formatting rule rather than an invented mapping.
//
// A group subscription (`externalGroupId`) is NOT translated: Nudm_EE subscribes per UE, and
// expanding a group needs a membership lookup this route does not perform. Such a request is
// stored at NEF and reported as not brokered, rather than silently monitoring nobody.
std::optional<std::string> af_target_to_gpsi(const sbi_gen::MonitoringEventSubscription& sub) {
    if (sub.externalId.has_value() && !sub.externalId->empty()) {
        return "extid-" + *sub.externalId;
    }
    if (sub.msisdn.has_value() && !sub.msisdn->empty()) {
        return "msisdn-" + *sub.msisdn;
    }
    return std::nullopt;
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& nef_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client http_client(std::move(client_tls));

    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }

    // ADR-0499 phase 3: every client of this NF sends each API's token from here on; until the
    // NRF issues one (after NFRegister, TS 33.501 13.4.1.1.2) requests go without.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", nef_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", nef_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + nef_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("nef: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("nef: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = nef_instance_id,
                                   .profile = profile,
                                   .log_name = "nef",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0623): TrafficInfluDataSub (TS29591_Nnef_
// TrafficInfluenceData.yaml) needs one of dnns / snssais; both are absent, so both are named.
std::vector<sbi_core::InvalidParam> dnns_or_snssais_missing() {
    constexpr const char* kReason = "absent; one of dnns and snssais is required";
    return {sbi_core::invalid_body_ie(json::json_pointer("/dnns"), kReason),
            sbi_core::invalid_body_ie(json::json_pointer("/snssais"), kReason)};
}

// ADR-0536 (REVIEW-5ae0ef1 SUS-02): the answer to a create a store's bound refused. TS 29.122
// Table 5.2.6-1 makes TS 29.500 5.2.7.2's causes apply to the northbound APIs, so a full store is
// 500 INSUFFICIENT_RESOURCES ("The request is rejected due to insufficient resources") on every
// API. A consumer over its own share is the same, except where the API defines a cause for it:
// `quota_exceeded_defined` for the two TS 29.122 creates whose procedure says "if the SCS/AS has
// exceeded its quota ... 403 Forbidden ... QUOTA_EXCEEDED" (4.4.5.3.1 MT NIDD, 4.4.8.2 Network
// Status Reporting).
sbi_core::http2::Response nef_store_refused(const sbi_core::http2::Request& req,
                                            sbi_core::Refusal why,
                                            bool quota_exceeded_defined = false) {
    const auto path = req.path.substr(0, req.path.find('?'));
    if (why == sbi_core::Refusal::consumer_full && quota_exceeded_defined) {
        return sbi_core::http2::problem_response(
            403,
            "Forbidden",
            path + ": the SCS/AS has reached its quota of resources at this NEF",
            "QUOTA_EXCEEDED");
    }
    return sbi_core::http2::problem_response(
        500,
        "Internal Server Error",
        path + (why == sbi_core::Refusal::store_full
                    ? ": this NEF's store limit is reached"
                    : ": this consumer's share of this NEF's store is reached"),
        "INSUFFICIENT_RESOURCES");
}

} // namespace

int main() {
    sbi_core::init_logging("nef");
    sbi_core::init_tracing("nef");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/nef.json, with an env var override per key still available.
    const auto config = nf_config::load("nef", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "NEF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "nef",
        nf_config::require<std::string>(config, "advertised_ipv4", "NEF_ADVERTISED_IPV4"),
        nrf_base);
    // ADR-0302: NEF's first real downstream NF. Until now its only outbound HTTP was NRF
    // registration -- see ADR-0294.
    const auto udr_base_url =
        nf_config::require<std::string>(config, "udr_base_url", "NEF_UDR_BASE_URL");
    // ADR-0315: NEF's second real downstream NF -- PCF, for AF QoS authorisation.
    const auto pcf_base_url =
        nf_config::require<std::string>(config, "pcf_base_url", "NEF_PCF_BASE_URL");
    // ADR-0315: this NEF's own externally-reachable base, so PCF is told to notify NEF rather than
    // the AF directly. Present in config/nef.json since the file was written; read here for the
    // first time, because nothing before now needed to tell another NF where to find this one.
    const auto self_base_url =
        nf_config::require<std::string>(config, "self_base_url", "NEF_SELF_BASE_URL");
    // ADR-0316: UDM, for Nudm_EE event-monitoring subscriptions.
    const auto udm_base_url =
        nf_config::require<std::string>(config, "udm_base_url", "NEF_UDM_BASE_URL");
    // ADR-0496: the AAnF for TS 29.522 AKMA (3gpp-akma) requests; absent = not offered (501).
    std::optional<std::string> aanf_base_url;
    if (config.contains("aanf_base_url")) {
        aanf_base_url = config.at("aanf_base_url").get<std::string>();
    }
    // ADR-0883: the BSF, which knows the PCF of a UE address (TS 29.522 4.4.7.2); absent = that is
    // always the PCF of pcf_base_url.
    const std::string bsf_base_url = config.value("bsf_base_url", std::string{});
    // ADR-0498: the TSCTSF, for AF requested QoS for a UE identified by GPSI only (TS 29.522
    // 4.4.9.3: "No direct interactions between the NEF and the PCF shall take place").
    const std::string tsctsf_base_url = config.value("tsctsf_base_url", std::string{});
    // ADR-0536 (REVIEW-5ae0ef1 SUS-02): bounds on every store a request can add to -- operator
    // configuration, not code.
    // ADR-0798: the USS for UUAA (TS 23.256 5.2.2.2 step 2) -- operator configuration: a USS FQDN
    // (authServerAddress) -> base URL map, and a default base URL (empty = none).
    nef::uav::UssRouting uss_routing;
    uss_routing.base_url_by_fqdn = nf_config::optional<std::map<std::string, std::string>>(
                                       config, "uss_base_urls", "NEF_USS_BASE_URLS")
                                       .value_or(std::map<std::string, std::string>{});
    uss_routing.default_base_url =
        nf_config::optional<std::string>(config, "uss_default_base_url", "NEF_USS_DEFAULT_BASE_URL")
            .value_or(std::string{});
    uss_routing.certificate_name_by_base_url =
        nf_config::optional<std::map<std::string, std::string>>(
            config, "uss_certificate_names", "NEF_USS_CERTIFICATE_NAMES")
            .value_or(std::map<std::string, std::string>{});
    // TS 29.256 5.2.2.2.1: no response from the USS within this time is 504 PEER_NOT_RESPONDING.
    const auto uss_response_timeout = std::chrono::milliseconds(
        nf_config::optional<std::int64_t>(
            config, "uss_response_timeout_ms", "NEF_USS_RESPONSE_TIMEOUT_MS")
            .value_or(5000));
    const sbi_core::StoreLimits store_limits{
        .max_entries =
            nf_config::require<std::size_t>(config, "store_max_entries", "NEF_STORE_MAX_ENTRIES"),
        .max_per_consumer = nf_config::require<std::size_t>(
            config, "store_max_entries_per_consumer", "NEF_STORE_MAX_ENTRIES_PER_CONSUMER"),
    };
    // ADR-0538 (REVIEW-5ae0ef1 SUS-02): the latest expiry the NEF confirms for a proposed
    // monitorExpireTime / monDur / time-sync expiry, and how often expired resources are swept.
    const std::chrono::seconds subscription_max_lifetime{nf_config::require<std::int64_t>(
        config, "subscription_max_lifetime_seconds", "NEF_SUBSCRIPTION_MAX_LIFETIME_SECONDS")};
    const std::chrono::seconds store_sweep_interval{nf_config::require<std::int64_t>(
        config, "store_sweep_interval_seconds", "NEF_STORE_SWEEP_INTERVAL_SECONDS")};
    if (subscription_max_lifetime.count() <= 0 || store_sweep_interval.count() <= 0) {
        nf_config::fatal("nef: subscription_max_lifetime_seconds and store_sweep_interval_seconds "
                         "must be positive");
    }
    // ADR-0538: the proposed expiry at `pointer`, capped (TS 29.591 4.2.2.2.2 / TS 29.522
    // 5.15.4.3.2: the one confirmed is no later than the one requested).
    const auto confirm_expiry = [subscription_max_lifetime](json& doc, const char* pointer) {
        nef::confirm_proposed_expiry(
            doc, json::json_pointer(pointer), nef::Clock::now(), subscription_max_lifetime);
    };

    sbi_core::init_metrics(metrics_bind_address);

    // ADR-1101. Its own ID too: the MBSF gives a broadcast only to the one who made it.
    std::optional<nf_config::NfState> mbs_state;
    if (auto valkey = nf_config::state_valkey(config, "NEF", "nef")) {
        mbs_state.emplace(std::move(valkey),
                          nf_config::optional<std::string>(config, "state_name", "NEF_STATE_NAME")
                              .value_or("nef"));
    } else {
        spdlog::warn("nef: redis_url is empty: after a restart application functions cannot change "
                     "their planned broadcasts any more");
    }
    const std::string nef_instance_id = mbs_state.has_value()
                                            ? mbs_state->instance_id(sbi_core::generate_uuid_v4())
                                            : sbi_core::generate_uuid_v4();
    spdlog::info("nef: starting, nfInstanceId={}", nef_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // LI IRI-POI (ADR-0487), disabled unless config/nef.json's li_poi.enabled is true; nullptr
    // keeps the NEF's behaviour unchanged, the convention of every POI in this project.
    std::unique_ptr<nef::NefLiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"nef-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", nef_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"NEF-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/nef/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/nef/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        li_poi = std::make_unique<nef::NefLiPoi>(std::move(poi_cfg));
        li_poi->start();
    }
    // TS 33.128 clause 7.7.6.1.2: NEFAFSessionWithQoSProvision once the NEF has its response to
    // the AF. Only a subscription that names a GPSI can be reported (gPSI is mandatory; ADR-0487).
    const auto report_qos_provision = [&li_poi](const std::optional<json>& sub_for_gpsi,
                                                const std::string& af_id,
                                                li_core::xiri::AfSessionWithQosOpType op,
                                                const std::optional<json>& subscription,
                                                const std::optional<json>& patch,
                                                int status) {
        if (!li_poi || !sub_for_gpsi || !sub_for_gpsi->contains("gpsi") ||
            !sub_for_gpsi->at("gpsi").is_string()) {
            return;
        }
        li_poi->report_af_session_with_qos_provision(
            sub_for_gpsi->at("gpsi").get<std::string>(), af_id, op, subscription, patch, status);
    };

    nef::AfTrafficInfluenceSubStore af_traffic_influence_subs{store_limits};
    nef::AfQosSubStore af_qos_subs{store_limits};
    nef::AfMonitoringSubStore af_monitoring_subs{store_limits};
    nef::AfUeIdMappingStore af_ueid_mappings{store_limits};
    nef::AfServiceParamSubStore af_service_param_subs{store_limits};
    nef::AfDocumentStore af_iptv_configs{store_limits};
    nef::AfDocumentStore af_lpi_provisionings{store_limits};
    nef::AfDocumentStore af_acs_subscriptions{store_limits};
    nef::AfDocumentStore af_cag_pp{store_limits};
    nef::AfDocumentStore af_addr_pp{store_limits};
    nef::AfDocumentStore af_slice_pp{store_limits};
    nef::AfDocumentStore af_group_pp{store_limits};
    nef::AfDocumentStore af_device_trigger{store_limits};
    nef::AfDocumentStore af_np_config{store_limits};
    nef::AfDocumentStore af_racs{store_limits};
    nef::AfDocumentStore af_net_status{store_limits};
    nef::AfDocumentStore af_bdt{store_limits};
    nef::AfDocumentStore af_analytics{store_limits};
    nef::AfDocumentStore af_asti{store_limits};
    nef::AfDocumentStore af_ims_event{store_limits};
    nef::AfDocumentStore af_cp_prov{store_limits};
    nef::AfDocumentStore af_ecr{store_limits};
    nef::AfDocumentStore af_gmd_mb2{store_limits};
    nef::AfDocumentStore af_gmd_xmb{store_limits};
    nef::AfDocumentStore af_nidd{store_limits};
    nef::AfDocumentStore af_pfd{store_limits};
    nef::AfDocumentStore af_aiot{store_limits};
    nef::AfDocumentStore af_akma{store_limits};
    nef::AfDocumentStore af_am_policy_auth{store_limits};
    nef::AfDocumentStore af_eas_deploy{store_limits};
    nef::AfDocumentStore af_ecs_address{store_limits};
    nef::AfDocumentStore af_mbs_session{store_limits};
    nef::AfDocumentStore af_mbs_tmgi{store_limits};
    nef::AfDocumentStore af_mo_lcs{store_limits};
    nef::AfDocumentStore af_time_sync{store_limits};
    nef::AfDocumentStore af_uav_fa{store_limits};
    nef::AfDocumentStore af_ue_address{store_limits};
    nef::AfDocumentStore af_vfl_disc{store_limits};
    nef::AfDocumentStore af_chargeable_party{store_limits};
    nef::AfDocumentStore af_5glan_pp{store_limits};
    nef::AfDocumentStore af_am_influence{store_limits};
    nef::AfDocumentStore af_apply_bdt{store_limits};
    nef::AfDocumentStore af_dnai_mapping{store_limits};
    nef::AfDocumentStore af_ecs_addr_prov{store_limits};
    nef::AfDocumentStore af_ims_pp{store_limits};
    nef::AfDocumentStore af_ims_sm{store_limits};
    nef::AfDocumentStore af_mbs_group_msg{store_limits};
    nef::AfDocumentStore af_ms_event{store_limits};
    nef::AfDocumentStore af_musa{store_limits};
    nef::AfDocumentStore af_pdtq{store_limits};
    nef::AfDocumentStore af_rslppi_pp{store_limits};
    nef::AfDocumentStore af_vfl_infer{store_limits};
    nef::AfDocumentStore af_vfl_train{store_limits};
    // One client per thread is this project's standing contract for http2::Client (libcurl's own
    // per-easy-handle single-thread requirement); the server runs its handlers on a single
    // io_context thread, so one client shared by those handlers is correct here -- the same shape
    // every other NF's route-handler client already uses.
    sbi_core::http2::TlsConfig udr_client_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client udr_client(std::move(udr_client_tls));
    sbi_core::http2::TlsConfig pcf_client_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client pcf_client(std::move(pcf_client_tls));
    // ADR-0883: what an AF asks for traffic routing, at the PCF or in the UDR.
    nef::influence::Broker influence({.bsf_base_url = bsf_base_url,
                                      .pcf_base_url = pcf_base_url,
                                      .udr_base_url = udr_base_url,
                                      .udm_base_url = udm_base_url,
                                      .self_base_url = self_base_url},
                                     pcf_client);
    // ADR-0898: TS 29.522 4.4.2, network slice status, N82.
    const auto nsacf_base_url = config.value("nsacf_base_url", std::string{});
    // ADR-0899: the AMFs that count UEs in an area, N51.
    const auto amf_base_urls = config.value("amf_base_urls", std::vector<std::string>{});
    const auto af_services =
        nef::slice_status::parse_af_services(config.value("af_services", json::object()));
    if (!af_services.has_value()) {
        nf_config::fatal("nef: af_services: " + af_services.error());
    }
    // A request to the NSACF; its answer, nothing when it did not take it.
    const auto ask_nsacf = [&udr_client, nsacf_base_url](const std::string& method,
                                                         const std::string& id,
                                                         const json& body = {}) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url =
            nsacf_base_url + "/nnsacf-slice-ee/v1/subscriptions" + (id.empty() ? "" : "/") + id;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        auto resp = udr_client.send(req);
        if (!resp.has_value() || resp->status >= 300) {
            spdlog::warn("nef: the NSACF did not take {} of slice event subscription {}: {}",
                         method,
                         id,
                         resp ? std::to_string(resp->status) + " " + resp->body : resp.error());
            return std::optional<sbi_core::http2::ClientResponse>{};
        }
        return std::optional(std::move(*resp));
    };
    // Ends what an AF's monitoring subscription has at the UDM or the NSACF.
    const auto end_monitoring = [&udr_client, &ask_nsacf, udm_base_url](const std::string& source,
                                                                        const std::string& id) {
        if (source == kAtNsacf) {
            return ask_nsacf("DELETE", id).has_value();
        }
        sbi_core::http2::ClientRequest del;
        del.method = "DELETE";
        // ADR-0606: `source` is the GPSI (encoded); `id` is the last segment of the UDM's own
        // Location, already in URI form, so it is used as given.
        del.url = udm_base_url + "/nudm-ee/v1/" + sbi_core::uri::encode_path_segment(source) +
                  "/ee-subscriptions/" + id;
        const auto resp = udr_client.send(del);
        return resp.has_value() && resp->status < 300;
    };
    // After what its jobs use, so it ends first.
    sbi_core::BoundedWorker influence_worker(1024);
    // ADR-0317: notifications go OUT to Application Functions, which are not NFs in this
    // project's PKI. Its own client, so an AF's TLS behaviour cannot disturb the NF-facing ones.
    sbi_core::http2::TlsConfig af_client_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client af_client(std::move(af_client_tls));

    // ADR-0897: TS 32.254 5.4, N44.
    const auto charging_settings = exposure_charging::parse_exposure_charging(
        config.value("exposure_charging", json::object()));
    if (!charging_settings.has_value()) {
        nf_config::fatal("nef: exposure_charging: " + charging_settings.error());
    }
    // ADR-1065: whether a customer agrees to be located.
    const auto consent_settings = config.value("location_consent", json::object());
    nef::Consent consent(
        {.for_location = consent_settings.value("required", false),
         .edge_servers = consent_settings.value("edge_servers", std::set<std::string>{})},
        influence,
        udm_base_url);
    // Whom an AF identifier belongs to.
    // ADR-1063: who may ask for the identifier of a phone, by the NF instance ID in the token.
    const auto ue_identity_callers = config.value("ue_identity_callers", std::set<std::string>{});
    const auto application_functions = exposure_charging::parse_application_functions(
        config.value("application_functions", json::object()));
    if (!application_functions.has_value()) {
        nf_config::fatal("nef: application_functions: " + application_functions.error());
    }
    if (charging_settings->enabled && application_functions->empty()) {
        spdlog::warn("nef: application_functions is empty: any caller can name any AF, and that AF "
                     "pays for the call");
    }
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (charging_settings->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *charging_settings,
            "nef",
            nef_instance_id,
            nrf_base,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/nef/cert.pem",
                .key_path = CERTS_DIR "/nef/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }
    // ADR-1005: a report that says where somebody is goes out with a record that the AF can show to
    // others: a JWS (RFC 7515) of the whole notification, for the AF, in a header of our own. The
    // notification itself is that of TS 29.122.
    std::unique_ptr<sbi_core::jwt::Issuer> proofs;
    if (const auto wanted = config.value("signed_location_reports", json::object());
        wanted.value("enabled", false)) {
        proofs = std::make_unique<sbi_core::jwt::Issuer>(
            std::string(CERTS_DIR) + "/" + wanted.at("private_key_file").get<std::string>(),
            wanted.at("issuer").get<std::string>());
    }
    // Sends `body` to the AF, charged when that is switched on.
    const auto notify_af = [&af_client, &charging, &proofs](const std::string& af_id,
                                                            std::string_view api_root,
                                                            const std::string& destination,
                                                            const std::string& body,
                                                            const std::string& what,
                                                            bool has_result = true) {
        const auto deliver = [&] {
            sbi_core::http2::ClientRequest out;
            out.method = "POST";
            out.url = destination;
            out.headers.emplace("content-type", "application/json");
            out.body = body;
            if (proofs != nullptr && api_root == kAfMonitoringEventApiRoot) {
                const auto told = json::parse(body);
                const auto reports = told.value("monitoringEventReports", json::array());
                if (std::ranges::any_of(
                        reports, [](const json& one) { return one.contains("locationInfo"); })) {
                    constexpr auto kKept = std::chrono::hours(24 * 365 * 10);
                    out.headers.emplace(
                        "location-proof",
                        proofs
                            ->issue(af_id, af_id, "location-proof", kKept, {{"notification", told}})
                            .token);
                }
            }
            const auto resp = af_client.send(out);
            const int status = resp.has_value() ? resp->status : 0;
            if (status < 200 || status >= 300) {
                spdlog::warn("nef: delivering a {} to AF {} at {} failed (status={})",
                             what,
                             af_id,
                             destination,
                             status);
            } else {
                spdlog::info("nef: {} delivered to AF {}", what, af_id);
            }
            return status;
        };
        if (!charging) {
            deliver();
            return;
        }
        exposure_charging::ApiEvent event;
        event.af_id = af_id;
        event.api = api_root.substr(1, api_root.find('/', 1) - 1);
        event.direction = "NOTIFICATION";
        event.operation = "POST";
        event.resource = what;
        event.has_result = has_result;
        if (!charging->on_notification(event, deliver)) {
            spdlog::warn("nef: {} for AF {} not delivered: not granted by the CHF", what, af_id);
        }
    };
    // ADR-0920: IMS events, N91 and N92.
    const sbi_core::http2::TlsConfig ims_tls{.cert_path = CERTS_DIR "/nef/cert.pem",
                                             .key_path = CERTS_DIR "/nef/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"};
    sbi_core::ImsAsClient ims_application_servers(ims_tls, nrf_base, "NEF");
    sbi_core::http2::Client hss_client(ims_tls);
    sbi_core::BoundedWorker ims_notifier(10'000);
    nef::ImsEvents ims_events(
        nf_config::require<std::string>(config, "hss_base_url", "NEF_HSS_BASE_URL"),
        self_base_url,
        af_ims_event,
        ims_application_servers,
        [&hss_client](const std::string& method,
                      const std::string& url,
                      const std::string& body) -> std::optional<sbi_core::http2::ClientResponse> {
            sbi_core::http2::ClientRequest out;
            out.method = method;
            out.url = url;
            if (!body.empty()) {
                out.headers.emplace("content-type", "application/json");
                out.body = body;
            }
            auto resp = hss_client.send(out);
            return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
        },
        [&](const std::string& af_id, const std::string& url, const json& notification) {
            if (!ims_notifier.try_post([&notify_af, af_id, url, body = notification.dump()] {
                    notify_af(af_id, kAfImsEventApiRoot, url, body, "IMS event notification");
                })) {
                spdlog::warn("nef: IMS event notification for AF {} dropped: queue full", af_id);
            }
        });
    // ADR-0937: analytics of the NWDAF.
    const auto analytics_config = config.value("analytics_exposure", json::object());
    sbi_core::http2::Client nwdaf_client(ims_tls);
    sbi_core::BoundedWorker analytics_notifier(10'000);
    nef::AnalyticsExposure analytics_exposure(
        {.nwdaf_base =
             nf_config::optional<std::string>(config, "nwdaf_base_url", "NEF_NWDAF_BASE_URL")
                 .value_or(""),
         .udm_base = udm_base_url,
         .self_base = self_base_url,
         .hide_dnn_and_slice = analytics_config.value("hide_dnn_and_slice", true),
         .hide_network_area = analytics_config.value("hide_network_area", true),
         .network_area_consumers =
             analytics_config.value("network_area_consumers", std::set<std::string>{})},
        af_analytics,
        [&nwdaf_client](const std::string& method,
                        const std::string& url,
                        const std::string& body) -> std::optional<sbi_core::http2::ClientResponse> {
            sbi_core::http2::ClientRequest out;
            out.method = method;
            out.url = url;
            if (!body.empty()) {
                out.headers.emplace("content-type", "application/json");
                out.body = body;
            }
            auto resp = nwdaf_client.send(out);
            return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
        },
        [&](const std::string& af_id, const std::string& url, const json& notification) {
            if (!analytics_notifier.try_post([&notify_af, af_id, url, body = notification.dump()] {
                    notify_af(af_id, kAfAnalyticsApiRoot, url, body, "analytics notification");
                })) {
                spdlog::warn("nef: analytics notification for AF {} dropped: queue full", af_id);
            }
        });
    // ADR-0921: network time over the radio, by the TSCTSF.
    sbi_core::http2::Client tsctsf_client(ims_tls);
    nef::TimeDistribution time_distribution(
        tsctsf_base_url,
        self_base_url,
        af_asti,
        [&tsctsf_client](const std::string& method, const std::string& url, const std::string& body)
            -> std::optional<sbi_core::http2::ClientResponse> {
            sbi_core::http2::ClientRequest out;
            out.method = method;
            out.url = url;
            if (!body.empty()) {
                out.headers.emplace("content-type", "application/json");
                out.body = body;
            }
            auto resp = tsctsf_client.send(out);
            return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
        },
        [&](const std::string& af_id, const std::string& url, const json& notification) {
            if (!ims_notifier.try_post([&notify_af, af_id, url, body = notification.dump()] {
                    notify_af(af_id, kAfAstiApiRoot, url, body, "time distribution notification");
                })) {
                spdlog::warn("nef: time distribution notification for AF {} dropped: queue full",
                             af_id);
            }
        });
    // ADR-1094: group identities of multicast and broadcast services, by an MB-SMF.
    sbi_core::http2::Client mbsmf_client(ims_tls);
    mbsmf_client.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    const nef::MbsTmgis::Send to_mbsmf =
        [&mbsmf_client](const std::string& method,
                        const std::string& url,
                        const std::string& body) -> std::optional<sbi_core::http2::ClientResponse> {
        sbi_core::http2::ClientRequest out;
        out.method = method;
        out.url = url;
        if (!body.empty()) {
            out.headers.emplace("content-type",
                                method == "PATCH" ? "application/json-patch+json"
                                                  : "application/json");
            out.body = body;
        }
        auto resp = mbsmf_client.send(out);
        return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
    };
    const auto tell_mbs = [&](const char* api, const char* what) -> nef::MbsTmgis::Notify {
        return [&, api, what](
                   const std::string& af_id, const std::string& url, const json& notification) {
            if (!ims_notifier.try_post(
                    [&notify_af, api, what, af_id, url, body = notification.dump()] {
                        notify_af(af_id, api, url, body, what);
                    })) {
                spdlog::warn("nef: {} for AF {} dropped: queue full", what, af_id);
            }
        };
    };
    nef::MbsTmgis mbs_tmgis(
        nrf_base, store_limits, to_mbsmf, tell_mbs(kAfMbsTmgiApiRoot, "TMGI expiry notification"));
    // ADR-1095: their sessions.
    nef::MbsSessions mbs_sessions(self_base_url,
                                  store_limits,
                                  mbs_tmgis,
                                  to_mbsmf,
                                  tell_mbs(kAfMbsSessionApiRoot, "MBS session notification"));
    // ADR-1101: planned broadcasts, by an MBSF. They can last for months: they are kept in Valkey.
    struct Nothing : nf_config::StateMap {
        void put(const std::string&, const std::string&) override {}
        void remove(const std::string&) override {}
        std::vector<std::pair<std::string, std::string>> load() override { return {}; }
    } nothing_kept;
    const auto mbs_kept = mbs_state.has_value() ? mbs_state->map("mbs-broadcasts") : nullptr;
    const nef::MbsTmgis::Send to_mbsf =
        [&mbsmf_client](const std::string& method,
                        const std::string& url,
                        const std::string& body) -> std::optional<sbi_core::http2::ClientResponse> {
        sbi_core::http2::ClientRequest out;
        out.method = method;
        out.url = url;
        if (!body.empty()) {
            out.headers.emplace("content-type",
                                method == "PATCH" ? "application/merge-patch+json"
                                                  : "application/json");
            out.body = body;
        }
        auto resp = mbsmf_client.send(out);
        return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
    };
    std::optional<nef::MbsBroadcasts> mbs_broadcasts;
    try {
        mbs_broadcasts.emplace(
            mbs_kept != nullptr ? *mbs_kept : static_cast<nf_config::StateMap&>(nothing_kept),
            nef::MbsBroadcasts::Settings{
                .self_base = self_base_url,
                .nrf_base = nrf_base,
                .most = static_cast<std::size_t>(store_limits.max_entries),
                .most_of_one = static_cast<std::size_t>(store_limits.max_per_consumer)},
            to_mbsf,
            tell_mbs(kAfMbsIngestApiRoot, "MBS ingest session notification"),
            [&application_functions](const std::string& caller,
                                     const std::string& wanted) -> std::optional<std::string> {
                if (application_functions->empty()) {
                    return wanted.empty() ? caller : wanted; // not checked, as elsewhere
                }
                auto who = caller;
                std::ranges::transform(
                    who, who.begin(), [](unsigned char c) { return std::tolower(c); });
                const auto it = application_functions->find(who);
                if (it == application_functions->end() || it->second.empty()) {
                    return std::nullopt;
                }
                if (wanted.empty()) {
                    return *it->second.begin();
                }
                return it->second.contains(wanted) ? std::optional(wanted) : std::nullopt;
            });
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("nef: the planned broadcasts cannot be read: ") + e.what());
    }
    // ADR-1016: background data transfer, by the PCF and the UDR. Off: only kept, as before.
    std::optional<nef::BackgroundData> background_data;
    if (nf_config::require<bool>(config, "background_data_at_pcf")) {
        background_data.emplace(
            nef::BackgroundData::Bases{
                .pcf = pcf_base_url, .udm = udm_base_url, .udr = udr_base_url},
            af_bdt,
            af_apply_bdt,
            [&udr_client, &pcf_client, pcf_base_url](
                const std::string& method,
                const std::string& url,
                const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
                sbi_core::http2::ClientRequest out;
                out.method = method;
                out.url = url;
                if (!body.is_null()) {
                    out.headers.emplace("content-type",
                                        method == "PATCH" ? "application/merge-patch+json"
                                                          : "application/json");
                    out.body = body.dump();
                }
                auto resp = (url.starts_with(pcf_base_url) ? pcf_client : udr_client).send(out);
                return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
            });
    }
    // ADR-1088: an AF's 5G VN groups are made at the UDM. Off: only kept, as before.
    std::optional<nef::VnGroupProvision> vn_groups;
    if (nf_config::require<bool>(config, "vn_groups_at_udm", "NEF_VN_GROUPS_AT_UDM")) {
        vn_groups.emplace(
            udm_base_url,
            af_5glan_pp,
            [&udr_client](const std::string& method,
                          const std::string& url,
                          const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
                sbi_core::http2::ClientRequest out;
                out.method = method;
                out.url = url;
                if (!body.is_null()) {
                    out.headers.emplace("content-type",
                                        method == "PATCH" ? "application/merge-patch+json"
                                                          : "application/json");
                    out.body = body.dump();
                }
                auto resp = udr_client.send(out);
                return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
            });
    }
    // ADR-0981: Ambient IoT, by the AIOTFs.
    const auto ambient_iot_settings =
        nef::parse_ambient_iot(config.value("ambient_iot", json::object()));
    if (!ambient_iot_settings.has_value()) {
        nf_config::fatal("nef: ambient_iot: " + ambient_iot_settings.error());
    }
    sbi_core::http2::Client aiotf_client(ims_tls);
    nef::AmbientIot ambient_iot(
        *ambient_iot_settings,
        self_base_url + "/nnef-callback/v1/aiot-notify",
        [&aiotf_client](const std::string& url,
                        const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
            sbi_core::http2::ClientRequest out;
            out.method = "POST";
            out.url = url;
            out.headers.emplace("content-type", "application/json");
            out.body = body.dump();
            auto resp = aiotf_client.send(out);
            return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
        },
        [&notify_af](const std::string& af_id, const std::string& url, const json& notification) {
            const auto devices = notification.value("devicesRepData", json::array());
            const bool answered = std::ranges::any_of(
                devices, [](const json& one) { return !one.contains("failCause"); });
            notify_af(af_id,
                      kAfAiotApiRoot,
                      url,
                      notification.dump(),
                      "AIoT operations notification",
                      answered);
        });
    // ADR-0798: towards the USS (Naf_Authentication) and back to the consumer's
    // authNotificationURI. Its own client with the USS response timeout. The USS is not an NF of
    // this PKI's NRF: no access token is sent (the YAML allows none, `security: - {}`; TS 33.256
    // USS security is out of scope, disclosed).
    sbi_core::http2::TlsConfig uss_client_tls{
        .cert_path = CERTS_DIR "/nef/cert.pem",
        .key_path = CERTS_DIR "/nef/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client uss_client(std::move(uss_client_tls));
    uss_client.set_timeouts(std::chrono::milliseconds(2000), uss_response_timeout);
    nef::uav::ContextStore uuaa_contexts{store_limits.max_entries};
    // ADR-0496: the NEF's token towards the AAnF -- with the SUPI-access scope, because the NEF
    // translates the SUPI to a GPSI itself (TS 33.535 6.3 step 4-5).
    sbi_core::OAuth2Client aanf_oauth(udr_client,
                                      nrf_base + "/oauth2/token",
                                      nef_instance_id,
                                      "naanf-akma naanf-akma:applicationkeyget "
                                      "naanf-akma:applicationkeyget:supi-access",
                                      "AANF");

    nef::PfdCatalogStore pfd_catalog;
    seed_pfd_catalog(pfd_catalog);
    nef::PfdSubscriptionStore subscriptions{store_limits};
    nef::DnaiMapSubStore dnai_map_subs{store_limits};
    nef::EasDeploySubStore eas_deploy_subs{store_limits};
    nef::SmContextStore sm_contexts{store_limits};
    nef::EcsAddrCfgInfoSubStore ecs_addr_subs{store_limits};
    nef::NefEventExposureSubStore event_exposure_subs{store_limits};
    nef::TrafficInfluDataSubStore traffic_influence_subs{store_limits};
    nef::InferEventSubStore inference_subs{store_limits};
    nef::TrainEventsSubStore training_subs{store_limits};
    nef::VflInferSubStore vfl_inference_subs{store_limits};
    nef::NefVflTrainSubStore vfl_training_subs{store_limits};

    auto meter = sbi_core::get_meter("nef");
    auto all_fetch_counter = meter->CreateUInt64Counter("nef_pfd_all_fetch_total",
                                                        "Total Nnef_PFDmanagement_AllFetch calls");
    auto partial_fetch_counter = meter->CreateUInt64Counter(
        "nef_pfd_partial_fetch_total", "Total Nnef_PFDmanagement_AppFetchPartialUpdate calls");
    auto ind_fetch_counter = meter->CreateUInt64Counter(
        "nef_pfd_ind_fetch_total", "Total Nnef_PFDmanagement_IndAppFetch calls");
    auto sub_create_counter = meter->CreateUInt64Counter(
        "nef_pfd_sub_create_total", "Total Nnef_PFDmanagement_CreateSubscr calls");
    auto sub_modify_counter = meter->CreateUInt64Counter(
        "nef_pfd_sub_modify_total", "Total Nnef_PFDmanagement_ModifySubscr calls");
    auto sub_delete_counter = meter->CreateUInt64Counter(
        "nef_pfd_sub_delete_total", "Total Nnef_PFDmanagement_Unsubscribe calls");
    auto send_sms_counter =
        meter->CreateUInt64Counter("nef_send_sms_total", "Total Nnef_SMService SendSMS calls");
    auto fetch_ueid_counter =
        meter->CreateUInt64Counter("nef_fetch_ueid_total", "Total Nnef_UEId FetchUEId calls");
    auto ueid_mapping_counter = meter->CreateUInt64Counter(
        "nef_ueid_mapping_total", "Total Nnef_UEId UEIDMappingInfoRetrieval calls");
    auto dnai_map_create_counter = meter->CreateUInt64Counter(
        "nef_dnai_map_create_total", "Total Nnef_DNAIMapping CreateIndividualSubcription calls");
    auto dnai_map_delete_counter = meter->CreateUInt64Counter(
        "nef_dnai_map_delete_total", "Total Nnef_DNAIMapping DeleteIndividualSubcription calls");
    auto eas_deploy_create_counter =
        meter->CreateUInt64Counter("nef_eas_deploy_create_total",
                                   "Total Nnef_EASDeployment CreateIndividualSubcription calls");
    auto eas_deploy_delete_counter =
        meter->CreateUInt64Counter("nef_eas_deploy_delete_total",
                                   "Total Nnef_EASDeployment DeleteIndividualSubcription calls");
    auto sm_context_create_counter = meter->CreateUInt64Counter(
        "nef_smcontext_create_total", "Total Nnef_SMContext Create calls");
    auto sm_context_release_counter = meter->CreateUInt64Counter(
        "nef_smcontext_release_total", "Total Nnef_SMContext Delete (release) calls");
    auto sm_context_update_counter = meter->CreateUInt64Counter(
        "nef_smcontext_update_total", "Total Nnef_SMContext Update calls");
    auto sm_context_deliver_counter = meter->CreateUInt64Counter(
        "nef_smcontext_deliver_total", "Total Nnef_SMContext Deliver calls");
    auto uav_auth_counter = meter->CreateUInt64Counter(
        "nef_uav_authentication_total", "Total Nnef_Authentication UAV authentication calls");
    auto ecs_addr_create_counter = meter->CreateUInt64Counter(
        "nef_ecs_addr_sub_create_total", "Total Nnef_ECSAddress CreateIndividualSubcription calls");
    auto ecs_addr_put_counter = meter->CreateUInt64Counter(
        "nef_ecs_addr_sub_put_total", "Total Nnef_ECSAddress ReplaceIndividualSubcription calls");
    auto ecs_addr_patch_counter = meter->CreateUInt64Counter(
        "nef_ecs_addr_sub_patch_total", "Total Nnef_ECSAddress ModifyIndividualSubcription calls");
    auto ecs_addr_delete_counter = meter->CreateUInt64Counter(
        "nef_ecs_addr_sub_delete_total", "Total Nnef_ECSAddress DeleteIndividualSubcription calls");
    auto event_exposure_create_counter =
        meter->CreateUInt64Counter("nef_event_exposure_sub_create_total",
                                   "Total Nnef_EventExposure CreateIndividualSubcription calls");
    auto event_exposure_put_counter =
        meter->CreateUInt64Counter("nef_event_exposure_sub_put_total",
                                   "Total Nnef_EventExposure ReplaceIndividualSubcription calls");
    auto event_exposure_delete_counter =
        meter->CreateUInt64Counter("nef_event_exposure_sub_delete_total",
                                   "Total Nnef_EventExposure DeleteIndividualSubcription calls");
    auto traffic_influence_create_counter = meter->CreateUInt64Counter(
        "nef_traffic_influence_sub_create_total",
        "Total Nnef_TrafficInfluenceData CreateIndividualSubcription calls");
    auto traffic_influence_put_counter = meter->CreateUInt64Counter(
        "nef_traffic_influence_sub_put_total",
        "Total Nnef_TrafficInfluenceData ReplaceIndividualSubcription calls");
    auto traffic_influence_delete_counter = meter->CreateUInt64Counter(
        "nef_traffic_influence_sub_delete_total",
        "Total Nnef_TrafficInfluenceData DeleteIndividualSubcription calls");
    auto inference_create_counter = meter->CreateUInt64Counter(
        "nef_inference_sub_create_total", "Total Nnef_Inference CreateInferenceSubcription calls");
    auto inference_put_counter = meter->CreateUInt64Counter(
        "nef_inference_sub_put_total", "Total Nnef_Inference UpdateInferenceSubcription calls");
    auto inference_patch_counter =
        meter->CreateUInt64Counter("nef_inference_sub_patch_total",
                                   "Total Nnef_Inference PartialUpdateInferenceSubcription calls");
    auto inference_delete_counter = meter->CreateUInt64Counter(
        "nef_inference_sub_delete_total", "Total Nnef_Inference DeleteInferenceSubcription calls");
    auto training_create_counter = meter->CreateUInt64Counter(
        "nef_training_sub_create_total", "Total Nnef_Training CreateTrainingSubcription calls");
    auto training_put_counter = meter->CreateUInt64Counter(
        "nef_training_sub_put_total", "Total Nnef_Training UpdateTrainingSubcription calls");
    auto training_patch_counter =
        meter->CreateUInt64Counter("nef_training_sub_patch_total",
                                   "Total Nnef_Training PartialUpdateTrainingSubcription calls");
    auto training_delete_counter = meter->CreateUInt64Counter(
        "nef_training_sub_delete_total", "Total Nnef_Training DeleteTrainingSubcription calls");
    auto vfl_inference_create_counter =
        meter->CreateUInt64Counter("nef_vfl_inference_sub_create_total",
                                   "Total Nnef_VFLInference CreateVFLInferenceSubcription calls");
    auto vfl_inference_put_counter =
        meter->CreateUInt64Counter("nef_vfl_inference_sub_put_total",
                                   "Total Nnef_VFLInference UpdateVFLInferenceSubcription calls");
    auto vfl_inference_patch_counter = meter->CreateUInt64Counter(
        "nef_vfl_inference_sub_patch_total",
        "Total Nnef_VFLInference PartialUpdateVFLInferenceSubcription calls");
    auto vfl_inference_delete_counter =
        meter->CreateUInt64Counter("nef_vfl_inference_sub_delete_total",
                                   "Total Nnef_VFLInference DeleteVFLInferenceSubcription calls");
    auto vfl_training_create_counter =
        meter->CreateUInt64Counter("nef_vfl_training_sub_create_total",
                                   "Total Nnef_VFLTraining CreateNEFVFLTrainingSubcription calls");
    auto vfl_training_put_counter =
        meter->CreateUInt64Counter("nef_vfl_training_sub_put_total",
                                   "Total Nnef_VFLTraining UpdateNEFVFLTrainingSubcription calls");
    auto vfl_training_patch_counter =
        meter->CreateUInt64Counter("nef_vfl_training_sub_patch_total",
                                   "Total Nnef_VFLTraining ModifyNEFVFLTrainingSubcription calls");
    auto vfl_training_delete_counter =
        meter->CreateUInt64Counter("nef_vfl_training_sub_delete_total",
                                   "Total Nnef_VFLTraining DeleteNEFVFLTrainingSubcription calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    // ADR-0994: the API invokers of CAPIF beside the AFs with a token of the NRF.
    std::unique_ptr<capif::Exposer> capif_exposer;
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "nef", {"/3gpp-"}, server_tls);
    } catch (const std::exception& e) {
        nf_config::fatal(e.what());
    }
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) unless
    // `oauth2_required` is false -- the nnef-* SBI APIs also need their scope; the northbound
    // 3gpp-* APIs declare none in their YAMLs (`scopes: {}`), so only the token is checked there
    // (NRF-issued in this lab, not CAPIF's TS 33.122 token: decided by the user, 2026-10-17; both
    // since ADR-0994, when the setting `capif` is on). The
    // two /nnef-callback notification routes are exempt (below).
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "NEF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = nef_instance_id,
            .first = [&capif_exposer](const sbi_core::http2::Request& req)
                -> std::optional<sbi_core::http2::Authorization> {
                return capif_exposer ? capif_exposer->authorize(req) : std::nullopt;
            },
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // --- Nnef_PFDmanagement: applications ---

    server.add_route("GET",
                     std::string(kApiRoot) + "/applications",
                     [&pfd_catalog, &all_fetch_counter](const sbi_core::http2::Request& req) {
                         auto ids_it = req.query_params.find("application-ids");
                         if (ids_it == req.query_params.end()) {
                             return sbi_core::http2::problem_response(
                                 400,
                                 "Missing mandatory query parameter",
                                 "application-ids is required",
                                 "MANDATORY_QUERY_PARAM_MISSING",
                                 {sbi_core::invalid_query_param("application-ids", "missing")});
                         }
                         all_fetch_counter->Add(1);
                         const auto ids = sbi_core::http2::split_form_array(ids_it->second);
                         json results = json::array();
                         for (const auto& pfd_data : pfd_catalog.get_many(ids)) {
                             results.push_back(pfd_data);
                         }
                         return sbi_core::http2::Response::json(200, results.dump());
                     });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/applications/partialpull",
        [&pfd_catalog, &partial_fetch_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<std::vector<sbi_gen::ApplicationForPfdRequest>>(
                    req, err);
            if (!body.has_value()) {
                return err;
            }
            partial_fetch_counter->Add(1);

            json changed = json::array();
            for (const auto& request_item : *body) {
                std::optional<std::string> since;
                if (request_item.pfdTimestamp.has_value()) {
                    since = *request_item.pfdTimestamp;
                }
                if (auto pfd_data =
                        pfd_catalog.get_if_changed_since(request_item.applicationId, since);
                    pfd_data.has_value()) {
                    changed.push_back(*pfd_data);
                }
            }
            if (changed.empty()) {
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            }
            return sbi_core::http2::Response::json(200, changed.dump());
        });

    server.add_route(
        "GET",
        std::string(kApiRoot) + "/applications/{appId}",
        [&pfd_catalog, &ind_fetch_counter](const sbi_core::http2::Request& req) {
            const auto app_id = req.path_params.at("appId");
            auto pfd_data = pfd_catalog.get(app_id);
            if (!pfd_data.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No PFDs for application " + app_id, std::nullopt);
            }
            ind_fetch_counter->Add(1);
            return sbi_core::http2::Response::json(200, pfd_data->dump());
        });

    // --- Nnef_PFDmanagement: subscriptions ---

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/subscriptions",
        [&subscriptions, &sub_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PfdSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }

            sub_create_counter->Add(1);
            json j = *body;
            const auto id_created = subscriptions.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PUT",
        std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
        [&subscriptions, &sub_modify_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PfdSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!subscriptions.put(id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            sub_modify_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
                     [&subscriptions, &sub_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!subscriptions.remove(id)) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No subscription " + id,
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sub_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nnef_SMService (ADR-0207, gap-closure task #164, first NEF slice) ---

    server.add_route(
        "POST",
        std::string(kSmServiceApiRoot) + "/sm-contexts/{supi}/sendsms",
        [&send_sms_counter](const sbi_core::http2::Request& req) {
            const auto content_type_it = req.headers.find("content-type");
            if (content_type_it == req.headers.end()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "Content-Type header is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_header("Content-Type", "missing")});
            }
            auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
            if (!parts.has_value() || parts->empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "Malformed multipart/related body",
                                                         "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::SmsData_Nipsmgw_SMService jsonData;
            try {
                jsonData = json::parse((*parts)[0].body).get<sbi_gen::SmsData_Nipsmgw_SMService>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            bool found_payload = false;
            for (const auto& part : *parts) {
                if (part.content_id.has_value() &&
                    *part.content_id == jsonData.smsPayload.contentId) {
                    found_payload = true;
                    break;
                }
            }
            if (!found_payload) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "smsPayload binary part not found",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }

            send_sms_counter->Add(1);
            // Real, disclosed simplification -- same class of gap as nfs/smsf's own
            // SendMtSMS (ADR-0188): no real TS 24.011 SMS-DELIVER-REPORT encoder exists in this
            // build, so the binary delivery-report part is an honest empty placeholder, not a
            // fabricated PDU. This NEF also has no real onward IP-SM-GW/SMSF relay wired -- the
            // real ack is NEF-level acceptance only, same disclosed non-scope.
            sbi_gen::SmsDeliveryData_Nipsmgw_SMService resp_json;
            resp_json.smsPayload.contentId = "smsPayload";

            sbi_core::multipart::Part json_part;
            json_part.content_type = "application/json";
            json_part.body = json(resp_json).dump();
            sbi_core::multipart::Part bin_part;
            bin_part.content_type = "application/vnd.3gpp.sms";
            bin_part.content_id = "smsPayload";
            const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", encoded.content_type_header);
            resp.body = encoded.body;
            return resp;
        });

    // --- Nnef_UEId (ADR-0207, gap-closure task #164, first NEF slice) ---

    server.add_route("POST",
                     std::string(kUeIdApiRoot) + "/fetch",
                     [&fetch_ueid_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::UeIdReq_Nnef_UEId>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         fetch_ueid_counter->Add(1);
                         // Real, disclosed gap: this NEF has no real roaming
                         // H-NEF/internal-UE-identity mapping database to look anything up in --
                         // real 204 "does not exist", matching the real YAML's own documented
                         // semantics for this case, not a fabricated lookup.
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route("POST",
                     std::string(kUeIdApiRoot) + "/get-ueid-mapping",
                     [&ueid_mapping_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::MapUeIdInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         ueid_mapping_counter->Add(1);
                         // Same real, disclosed gap as FetchUEId above -- no real UE ID mapping
                         // database.
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nnef_DNAIMapping (ADR-0207, gap-closure task #164, first NEF slice) ---

    server.add_route(
        "POST",
        std::string(kDnaiMappingApiRoot) + "/subscriptions",
        [&dnai_map_subs, &dnai_map_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::DnaiMapSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = dnai_map_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            dnai_map_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kDnaiMappingApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kDnaiMappingApiRoot) + "/subscriptions/{subscriptionId}",
                     [&dnai_map_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = dnai_map_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No DNAI mapping subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kDnaiMappingApiRoot) + "/subscriptions/{subscriptionId}",
        [&dnai_map_subs, &dnai_map_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!dnai_map_subs.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No DNAI mapping subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            dnai_map_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_EASDeployment (ADR-0207, gap-closure task #164, first NEF slice) ---

    server.add_route(
        "POST",
        std::string(kEasDeploymentApiRoot) + "/subscriptions",
        [&eas_deploy_subs, &eas_deploy_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EasDeploySubData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = eas_deploy_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            eas_deploy_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEasDeploymentApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kEasDeploymentApiRoot) + "/subscriptions/{subscriptionId}",
                     [&eas_deploy_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = eas_deploy_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No EAS deployment subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kEasDeploymentApiRoot) + "/subscriptions/{subscriptionId}",
        [&eas_deploy_subs, &eas_deploy_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!eas_deploy_subs.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No EAS deployment subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            eas_deploy_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_SMContext (ADR-0208, gap-closure task #164, second NEF slice) ---

    server.add_route(
        "POST",
        std::string(kSmContextApiRoot) + "/sm-contexts",
        [&sm_contexts, &sm_context_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SmContextCreateData_Nnef_SMContext>(req,
                                                                                              err);
            if (!body.has_value()) {
                return err;
            }
            sm_context_create_counter->Add(1);

            // Real, disclosed simplification: echoes only the fields the real
            // SmContextCreatedData shares with the create request (supi/pduSessionId/dnn/
            // snssai/nefId) -- rdsSupport/extBufSupport/supportedFeatures/maxPacketSize are left
            // unset since no real small-data-rate/feature-negotiation logic exists in this build.
            sbi_gen::SmContextCreatedData_Nnef_SMContext created;
            created.supi = body->supi;
            created.pduSessionId = body->pduSessionId;
            created.dnn = body->dnn;
            created.snssai = body->snssai;
            created.nefId = body->nefId;
            json j = created;
            const auto id_created = sm_contexts.create(json(*body), req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kSmContextApiRoot) + "/sm-contexts/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kSmContextApiRoot) + "/sm-contexts/{smContextId}/release",
        [&sm_contexts, &sm_context_release_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("smContextId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SmContextReleaseData_Nnef_SMContext>(req,
                                                                                               err);
            if (!body.has_value()) {
                return err;
            }
            if (!sm_contexts.remove(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No SM context " + id, "CONTEXT_NOT_FOUND");
            }
            sm_context_release_counter->Add(1);
            // Real, disclosed simplification: no real small-data-rate-control tracking exists to
            // report back in a SmContextReleasedData body -- honest 204, not a fabricated 200 with
            // an empty-but-typed body.
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kSmContextApiRoot) + "/sm-contexts/{smContextId}/update",
        [&sm_contexts, &sm_context_update_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("smContextId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SmContextUpdateData_Nnef_SMContext>(req,
                                                                                              err);
            if (!body.has_value()) {
                return err;
            }
            if (!sm_contexts.update(id, json(*body))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No SM context " + id, "CONTEXT_NOT_FOUND");
            }
            sm_context_update_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kSmContextApiRoot) + "/sm-contexts/{smContextId}/deliver",
        [&sm_contexts, &sm_context_deliver_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("smContextId");
            if (!sm_contexts.get(id).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No SM context " + id, "CONTEXT_NOT_FOUND");
            }
            const auto content_type_it = req.headers.find("content-type");
            if (content_type_it == req.headers.end()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "Content-Type header is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_header("Content-Type", "missing")});
            }
            auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
            if (!parts.has_value() || parts->empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "Malformed multipart/related body",
                                                         "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::DeliverReqData_Nnef_SMContext json_data;
            try {
                json_data =
                    json::parse((*parts)[0].body).get<sbi_gen::DeliverReqData_Nnef_SMContext>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            bool found_payload = false;
            for (const auto& part : *parts) {
                if (part.content_id.has_value() && *part.content_id == json_data.data.contentId) {
                    found_payload = true;
                    break;
                }
            }
            if (!found_payload) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "binaryMoData part not found",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }
            sm_context_deliver_counter->Add(1);
            // Real, disclosed gap: same class as SendSMS/UEId above -- no real onward NIDD
            // MT/MO relay exists in this build, so this is NEF-level acceptance only.
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_Authentication (ADR-0208; ADR-0798: relayed to the USS) ---
    //
    // TS 29.256 V19.4.0 5.2.2.2 AuthenticateAuthorize: the NEF (UAS NF) relays each round trip to
    // the USS over Naf_Authentication (TS 29.255 V19.3.0 4.2.2.2), TS 23.256 V19.5.0 5.2.2.2 steps
    // 2-6 (UUAA-MM) and 5.2.3 (UUAA-SM). Was a fixed 403 (no USS existed). Errors, TS 29.256 table
    // 6.1.7.3-1: USS 403 -> 403 AUTHENTICATION_FAILURE with uasResourceRelease; no USS answer ->
    // 504 PEER_NOT_RESPONDING. Our choices, disclosed in ADR-0798: no USS configured for the
    // request -> 403 SERVICE_NOT_ALLOWED; any other USS failure -> 500 SYSTEM_FAILURE.
    const auto header_of = [](const auto& headers, const std::string& name) -> std::string {
        for (const auto& [k, v] : headers) {
            if (k.size() == name.size() &&
                std::equal(k.begin(), k.end(), name.begin(), [](char x, char y) {
                    return std::tolower(static_cast<unsigned char>(x)) ==
                           std::tolower(static_cast<unsigned char>(y));
                })) {
                return v;
            }
        }
        return {};
    };
    const auto uav_failure = [](int status,
                                const std::string& cause,
                                const std::string& detail,
                                std::optional<bool> release) {
        sbi_gen::UAVAuthFailure failure;
        failure.error.status = status;
        failure.error.title = status == 504 ? "Gateway Timeout" : "UAV Authentication Failure";
        failure.error.detail = detail;
        failure.error.cause = cause;
        failure.uasResourceRelease = release;
        sbi_core::http2::Response r;
        r.status = status;
        r.headers.emplace("content-type", "application/problem+json");
        r.body = json(failure).dump();
        return r;
    };
    server.add_route(
        "POST",
        std::string(kAuthenticationApiRoot) + "/uav-authentications",
        [&uav_auth_counter,
         &uss_client,
         &uuaa_contexts,
         &uss_routing,
         self_base_url,
         header_of,
         uav_failure](const sbi_core::http2::Request& req) {
            const auto content_type = header_of(req.headers, "content-type");
            if (content_type.empty()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "Content-Type header is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_header("Content-Type", "missing")});
            }
            if (!sbi_core::multipart::is_multipart_related(content_type) &&
                content_type.rfind("application/json", 0) != 0) {
                return sbi_core::http2::problem_response(
                    415, "Unsupported Media Type", content_type, std::nullopt);
            }
            auto in_msg = nef::uav::decode(content_type, req.body);
            if (!in_msg.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", in_msg.error(), "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::UAVAuthInfo_Nnef_Authentication info;
            try {
                info = in_msg->root.get<sbi_gen::UAVAuthInfo_Nnef_Authentication>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            uav_auth_counter->Add(1);

            const auto ongoing =
                uuaa_contexts.find(info.gpsi, info.serviceLevelId, info.authNotificationURI);
            const auto known = uuaa_contexts.find_any(info.gpsi, info.serviceLevelId);
            const bool only_c2 = nef::uav::only_c2(info);
            if (only_c2 && (!known.has_value() || !known->authorized)) {
                // TS 23.256 5.2.5.2.3 step 3: only a UAV with a valid UUAA.
                return uav_failure(403,
                                   "AUTHENTICATION_FAILURE",
                                   "C2 authorization of a UAV without a valid UUAA",
                                   std::nullopt);
            }
            const auto uss = nef::uav::resolve_uss(
                uss_routing,
                info.authServerAddress,
                ongoing.has_value() ? std::optional<std::string>(ongoing->uss_base_url)
                : known.has_value() ? std::optional<std::string>(known->uss_base_url)
                                    : std::nullopt);
            if (!uss.has_value()) {
                return uav_failure(403,
                                   "SERVICE_NOT_ALLOWED",
                                   "no USS is configured for this UAV (authServerAddress " +
                                       info.authServerAddress.value_or("absent") + ")",
                                   std::nullopt);
            }
            nef::uav::Context ctx;
            if (ongoing.has_value() && ongoing->uss_base_url == *uss) {
                ctx = *ongoing;
            } else {
                ctx.notify_corr_id = sbi_core::generate_uuid_v4();
                ctx.uss_base_url = *uss;
                ctx.gpsi = info.gpsi;
                ctx.service_level_id = info.serviceLevelId;
            }
            ctx.nf_type = info.nfType.value;
            ctx.consumer_notify_uri = info.authNotificationURI;
            // A refused C2 authorization leaves the UUAA of the same PDU session as it is.
            const bool keeps_uuaa = only_c2 && ctx.authorized;

            nef::uav::Message out_msg;
            out_msg.root = json(nef::uav::to_uss_request(
                info, self_base_url + "/nnef-callback/v1/uav-auth-notify", ctx.notify_corr_id));
            out_msg.binary_parts = in_msg->binary_parts;
            const auto encoded = nef::uav::encode(out_msg);
            sbi_core::http2::ClientRequest uss_req;
            uss_req.method = "POST";
            uss_req.url = *uss + "/naf-auth/v1/request-auth";
            uss_req.headers.emplace("content-type", encoded.content_type);
            uss_req.body = encoded.body;
            const auto uss_resp = uss_client.send(uss_req);
            if (!uss_resp.has_value()) {
                spdlog::warn("nef: USS {} did not answer UUAA for {}: {}",
                             *uss,
                             info.gpsi,
                             uss_resp.error());
                return uav_failure(504,
                                   "PEER_NOT_RESPONDING",
                                   "no response from the USS: " + uss_resp.error(),
                                   std::nullopt);
            }
            if (uss_resp->status == 403) {
                if (!keeps_uuaa) {
                    uuaa_contexts.erase(ctx);
                }
                const auto problem = json::parse(uss_resp->body, nullptr, false);
                std::optional<bool> release;
                if (problem.is_object() && problem.contains("uasResRelInd") &&
                    problem.at("uasResRelInd").is_boolean()) {
                    release = problem.at("uasResRelInd").get<bool>();
                }
                return uav_failure(403,
                                   "AUTHENTICATION_FAILURE",
                                   "the USS rejected the UAV authentication",
                                   release);
            }
            if (uss_resp->status != 200) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "the USS answered HTTP " +
                                                             std::to_string(uss_resp->status),
                                                         "SYSTEM_FAILURE");
            }
            auto uss_msg =
                nef::uav::decode(header_of(uss_resp->headers, "content-type"), uss_resp->body);
            sbi_gen::UAVAuthResponse_Naf_Authentication uss_answer;
            try {
                if (!uss_msg.has_value()) {
                    throw std::runtime_error(uss_msg.error());
                }
                uss_answer = uss_msg->root.get<sbi_gen::UAVAuthResponse_Naf_Authentication>();
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         std::string("malformed USS response: ") +
                                                             e.what(),
                                                         "SYSTEM_FAILURE");
            }
            const auto result = nef::uav::final_auth_result(uss_answer);
            if (result.has_value() &&
                *result != sbi_gen::AuthResult_Naf_Authentication::AUTH_SUCCESS) {
                // TS 29.256 5.2.2.2.1 2b: a failed UAV authentication is a 403.
                if (!keeps_uuaa) {
                    uuaa_contexts.erase(ctx);
                }
                return uav_failure(403,
                                   "AUTHENTICATION_FAILURE",
                                   "the USS returned authResult " + *result,
                                   std::nullopt);
            }
            ctx.authorized = result.has_value() || keeps_uuaa;
            if (result.has_value() && uss_answer.serviceLevelId.has_value() &&
                *uss_answer.serviceLevelId != ctx.service_level_id) {
                uuaa_contexts.erase(ctx); // the UAV goes by the identity the USS gives it
                ctx.service_level_id = *uss_answer.serviceLevelId;
            }
            if (!uuaa_contexts.put(ctx)) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UUAA context store is full",
                                                         "INSUFFICIENT_RESOURCES");
            }
            nef::uav::Message answer;
            answer.root = json(nef::uav::to_consumer_response(
                uss_answer,
                info.gpsi,
                info.serviceLevelId,
                result.has_value() ? std::optional<std::string>(ctx.notify_corr_id)
                                   : std::nullopt));
            answer.binary_parts = uss_msg->binary_parts;
            const auto out = nef::uav::encode(answer);
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", out.content_type);
            resp.body = out.body;
            return resp;
        });

    // ADR-0798: the USS's reauthRevokeNotification callback (TS29255_Naf_Authentication.yaml,
    // TS 29.255 4.2.2.3), relayed to the consumer as Nnef_Authentication_AuthNotify (TS 29.256
    // 5.2.2.3.1) towards the authNotificationURI it gave. No token (TS 33.501 13.4.1.0).
    server.add_route(
        "POST",
        "/nnef-callback/v1/uav-auth-notify",
        [&uss_client, &uuaa_contexts, &uss_routing, header_of](
            const sbi_core::http2::Request& req) {
            const auto content_type = header_of(req.headers, "content-type");
            auto in_msg = nef::uav::decode(content_type, req.body);
            if (!in_msg.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", in_msg.error(), "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::ReauthRevokeNotify notify;
            try {
                notify = in_msg->root.get<sbi_gen::ReauthRevokeNotify>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            auto ctx = notify.notifyCorrId.has_value()
                           ? uuaa_contexts.find_by_corr(*notify.notifyCorrId)
                           : uuaa_contexts.find_any(notify.gpsi, notify.serviceLevelId);
            if (!ctx.has_value() || !ctx->authorized) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "no UUAA context for " + notify.gpsi, "CONTEXT_NOT_FOUND");
            }
            // ADR-1028: the same answer, so that a stranger does not learn which UAVs there are.
            if (!nef::uav::is_uss(uss_routing, ctx->uss_base_url, req.peer_cert_dns_names)) {
                spdlog::warn("nef: {} is not the USS {} and may not send {} for a UAV",
                             req.peer_cert_cn,
                             ctx->uss_base_url,
                             notify.notifyType.value);
                return sbi_core::http2::problem_response(
                    404, "Not Found", "no UUAA context for " + notify.gpsi, "CONTEXT_NOT_FOUND");
            }
            auto out = nef::uav::to_auth_notification(notify, ctx->notify_corr_id);
            if (!out.has_value()) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "unsupported notifyType " +
                                                             notify.notifyType.value,
                                                         "MANDATORY_IE_INCORRECT");
            }
            if (!ctx->consumer_notify_uri.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "the consumer gave no authNotificationURI",
                                                         "SYSTEM_FAILURE");
            }
            nef::uav::Message msg;
            msg.root = json(*out);
            msg.binary_parts = in_msg->binary_parts;
            const auto encoded = nef::uav::encode(msg);
            sbi_core::http2::ClientRequest notif;
            notif.method = "POST";
            notif.url = *ctx->consumer_notify_uri;
            notif.headers.emplace("content-type", encoded.content_type);
            notif.body = encoded.body;
            const auto delivered = uss_client.send(notif);
            if (!delivered.has_value() || delivered->status != 204) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "the AuthNotify to the consumer failed",
                                                         "SYSTEM_FAILURE");
            }
            if (out->notifType.value == sbi_gen::NotifType::REVOKE) {
                // TS 29.256 5.2.2.3.1 step 2a: on revocation the NEF removes the UUAA context.
                uuaa_contexts.erase(*ctx);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // --- Nnef_ECSAddress (ADR-0208, gap-closure task #164, second NEF slice) ---

    server.add_route(
        "POST",
        std::string(kEcsAddressApiRoot) + "/subscriptions",
        [&ecs_addr_subs, &ecs_addr_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsAddrCfgInfoSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = ecs_addr_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            ecs_addr_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEcsAddressApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kEcsAddressApiRoot) + "/subscriptions/{subscriptionId}",
                     [&ecs_addr_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = ecs_addr_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No ECS address subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kEcsAddressApiRoot) + "/subscriptions/{subscriptionId}",
        [&ecs_addr_subs, &ecs_addr_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsAddrCfgInfoSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!ecs_addr_subs.put(id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No ECS address subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            ecs_addr_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kEcsAddressApiRoot) + "/subscriptions/{subscriptionId}",
        [&ecs_addr_subs, &ecs_addr_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            // Validated against the real generated EcsAddrCfgInfoSubPatch shape first (same
            // precedent as PCF/UDR's own merge-patch routes), then applied as a real RFC 7396
            // merge patch -- matching this operation's own declared
            // application/merge-patch+json request content type exactly.
            auto typed_patch =
                sbi_core::http2::parse_json_body<sbi_gen::EcsAddrCfgInfoSubPatch>(req, err);
            if (!typed_patch.has_value()) {
                return err;
            }
            if (!ecs_addr_subs.patch(id, json(*typed_patch))) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No ECS address subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            ecs_addr_patch_counter->Add(1);
            auto updated = ecs_addr_subs.get(id);
            return sbi_core::http2::Response::json(200, updated->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kEcsAddressApiRoot) + "/subscriptions/{subscriptionId}",
        [&ecs_addr_subs, &ecs_addr_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!ecs_addr_subs.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No ECS address subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            ecs_addr_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_EventExposure (ADR-0209, gap-closure task #164, third NEF slice) ---

    server.add_route(
        "POST",
        std::string(kEventExposureApiRoot) + "/subscriptions",
        [&event_exposure_subs, &event_exposure_create_counter, confirm_expiry](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NefEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            confirm_expiry(j, "/eventsRepInfo/monDur");
            const auto id_created = event_exposure_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            event_exposure_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEventExposureApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
                     [&event_exposure_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = event_exposure_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No event exposure subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
        [&event_exposure_subs, &event_exposure_put_counter, confirm_expiry](
            const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NefEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            confirm_expiry(j, "/eventsRepInfo/monDur");
            if (!event_exposure_subs.put(id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No event exposure subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            event_exposure_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
                     [&event_exposure_subs,
                      &event_exposure_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!event_exposure_subs.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No event exposure subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         event_exposure_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- ADR-0324: eight more AF-facing services (TS 29.122 + TS 29.522) ---
    //
    // DeviceTriggering, NpConfiguration, RacsParameterProvisioning, ReportingNetworkStatus,
    // ResourceManagementOfBdt, AnalyticsExposure, ASTI and ImsEventExposure -- 46 operations.
    //
    // The method set per service is taken from each YAML rather than assumed uniform: two of the
    // eight (AnalyticsExposure, ASTI) define NO PATCH operation, so none is routed for them. A
    // sixth route added "for consistency" would answer a method the spec does not define.
    //
    // Downstream: NONE of these eight. Each belongs somewhere real -- AnalyticsExposure to NWDAF
    // (not built, Phase 5), ResourceManagementOfBdt to PCF's BDT policy, ReportingNetworkStatus to
    // NWDAF congestion analytics, DeviceTriggering to an SMS/T8 delivery path this project does
    // not have -- and wiring each is per-service work against an NF that in several cases does not
    // exist here yet. They are accepted, validated against their real generated DTOs, and stored.

    server.add_route("GET",
                     std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions",
                     [&af_device_trigger](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d :
                              af_device_trigger.list(req.path_params.at("scsAsId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions",
                     [&af_device_trigger](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::DeviceTriggering>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto af_id = req.path_params.at("scsAsId");
                         json j = *body;
                         const auto id_created = af_device_trigger.create(af_id, j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kAfDeviceTriggerApiRoot) + "/" + af_id +
                                                  "/transactions/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_device_trigger](const sbi_core::http2::Request& req) {
            auto d = af_device_trigger.get(req.path_params.at("scsAsId"),
                                           req.path_params.at("transactionId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such device triggering transaction", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_device_trigger](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::DeviceTriggering>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_device_trigger.put(
                    req.path_params.at("scsAsId"), req.path_params.at("transactionId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such device triggering transaction", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_device_trigger](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::DeviceTriggeringPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_device_trigger.merge_patch(req.path_params.at("scsAsId"),
                                                         req.path_params.at("transactionId"),
                                                         json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such device triggering transaction", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfDeviceTriggerApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_device_trigger](const sbi_core::http2::Request& req) {
            if (!af_device_trigger.remove(req.path_params.at("scsAsId"),
                                          req.path_params.at("transactionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such device triggering transaction", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations",
                     [&af_np_config](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_np_config.list(req.path_params.at("scsAsId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations",
                     [&af_np_config](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::NpConfiguration>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto af_id = req.path_params.at("scsAsId");
                         json j = *body;
                         const auto id_created = af_np_config.create(af_id, j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kAfNpConfigApiRoot) + "/" + af_id +
                                                  "/configurations/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations/{configurationId}",
        [&af_np_config](const sbi_core::http2::Request& req) {
            auto d = af_np_config.get(req.path_params.at("scsAsId"),
                                      req.path_params.at("configurationId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such network parameter configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations/{configurationId}",
        [&af_np_config](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NpConfiguration>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_np_config.put(
                    req.path_params.at("scsAsId"), req.path_params.at("configurationId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such network parameter configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations/{configurationId}",
        [&af_np_config](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NpConfigurationPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_np_config.merge_patch(req.path_params.at("scsAsId"),
                                                    req.path_params.at("configurationId"),
                                                    json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such network parameter configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfNpConfigApiRoot) + "/{scsAsId}/configurations/{configurationId}",
        [&af_np_config](const sbi_core::http2::Request& req) {
            if (!af_np_config.remove(req.path_params.at("scsAsId"),
                                     req.path_params.at("configurationId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such network parameter configuration", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0909: N56.
    nef::RacsProvisioning racs(
        nf_config::optional<std::string>(config, "ucmf_base_url", "NEF_UCMF_BASE_URL").value_or(""),
        self_base_url,
        nrf_base,
        nef_instance_id,
        udr_client,
        af_racs);
    racs.add_routes(server);

    server.add_route("GET",
                     std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_net_status](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_net_status.list(req.path_params.at("scsAsId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions",
        [&af_net_status](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::NetworkStatusReportingSubscription>(req,
                                                                                              err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("scsAsId");
            json j = *body;
            const auto id_created = af_net_status.create(af_id, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error(), true);
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfNetStatusApiRoot) + "/" + af_id +
                                     "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
                     [&af_net_status](const sbi_core::http2::Request& req) {
                         auto d = af_net_status.get(req.path_params.at("scsAsId"),
                                                    req.path_params.at("subscriptionId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such network status subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_net_status](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::NetworkStatusReportingSubscription>(req,
                                                                                              err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_net_status.put(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such network status subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_net_status](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NetStatusRepSubsPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_net_status.merge_patch(req.path_params.at("scsAsId"),
                                                     req.path_params.at("subscriptionId"),
                                                     json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such network status subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route("DELETE",
                     std::string(kAfNetStatusApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
                     [&af_net_status](const sbi_core::http2::Request& req) {
                         if (!af_net_status.remove(req.path_params.at("scsAsId"),
                                                   req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such network status subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_bdt](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_bdt.list(req.path_params.at("scsAsId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_bdt, &background_data](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::Bdt>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto af_id = req.path_params.at("scsAsId");
                         json j = *body;
                         const auto id_created = af_bdt.create(af_id, j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         if (background_data) {
                             return background_data->negotiate(af_id, id, j);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kAfBdtApiRoot) + "/" + af_id +
                                                  "/subscriptions/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_bdt](const sbi_core::http2::Request& req) {
            auto d =
                af_bdt.get(req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such BDT subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_bdt, &background_data](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::Bdt>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (background_data) {
                return background_data->replace(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j);
            }
            if (!af_bdt.put(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such BDT subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_bdt, &background_data](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::BdtPatch>(req, err).has_value()) {
                return err;
            }
            if (background_data) {
                return background_data->change(req.path_params.at("scsAsId"),
                                               req.path_params.at("subscriptionId"),
                                               json::parse(req.body));
            }
            auto patched = af_bdt.merge_patch(req.path_params.at("scsAsId"),
                                              req.path_params.at("subscriptionId"),
                                              json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such BDT subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route("DELETE",
                     std::string(kAfBdtApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
                     [&af_bdt, &background_data](const sbi_core::http2::Request& req) {
                         if (background_data) {
                             return background_data->end(req.path_params.at("scsAsId"),
                                                         req.path_params.at("subscriptionId"));
                         }
                         if (!af_bdt.remove(req.path_params.at("scsAsId"),
                                            req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such BDT subscription",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- ADR-0327: the remaining multi-path AF services ---

    // --- TS29122_CpProvisioning : /3gpp-cp-parameter-provisioning/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_cp_prov](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_cp_prov.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_cp_prov](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::CpInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_cp_prov.create(req.path_params.at("scsAsId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
                     [&af_cp_prov](const sbi_core::http2::Request& req) {
                         if (!af_cp_prov.remove(req.path_params.at("scsAsId"),
                                                req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such CP provisioning",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route(
        "GET",
        std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_cp_prov](const sbi_core::http2::Request& req) {
            auto doc =
                af_cp_prov.get(req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such CP provisioning", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_cp_prov](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::CpInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_cp_prov.put(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such CP provisioning", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route("DELETE",
                     std::string(kAfCpProvApiRoot) +
                         "/{scsAsId}/subscriptions/{subscriptionId}/cpSets/{setId}",
                     [&af_cp_prov](const sbi_core::http2::Request& req) {
                         if (!af_cp_prov.remove(req.path_params.at("scsAsId") + "/" +
                                                    req.path_params.at("subscriptionId"),
                                                req.path_params.at("setId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such CP provisioning", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfCpProvApiRoot) +
                         "/{scsAsId}/subscriptions/{subscriptionId}/cpSets/{setId}",
                     [&af_cp_prov](const sbi_core::http2::Request& req) {
                         auto doc = af_cp_prov.get(req.path_params.at("scsAsId") + "/" +
                                                       req.path_params.at("subscriptionId"),
                                                   req.path_params.at("setId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such CP provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PUT",
        std::string(kAfCpProvApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}/cpSets/{setId}",
        [&af_cp_prov](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::CpParameterSet>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_cp_prov.put(req.path_params.at("scsAsId") + "/" +
                                    req.path_params.at("subscriptionId"),
                                req.path_params.at("setId"),
                                j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such CP provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29122_ECRControl : /3gpp-ecr-control/v1 (ADR-0327) ---
    server.add_route(
        "POST", std::string(kAfEcrApiRoot) + "/configure", [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::ECRControl>(req, err).has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "ECR control: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    server.add_route(
        "POST", std::string(kAfEcrApiRoot) + "/query", [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::ECRControl>(req, err).has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "ECR control: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    // --- TS29122_GMDviaMBMSbyMB2 : /3gpp-group-message-delivery-mb2/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation",
                     [&af_gmd_mb2](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_gmd_mb2.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation",
                     [&af_gmd_mb2](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::TMGIAllocation>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_gmd_mb2.create(req.path_params.at("scsAsId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route(
        "DELETE",
        std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation/{tmgi}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            if (!af_gmd_mb2.remove(req.path_params.at("scsAsId"), req.path_params.at("tmgi"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation/{tmgi}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            auto doc = af_gmd_mb2.get(req.path_params.at("scsAsId"), req.path_params.at("tmgi"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation/{tmgi}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::TMGIAllocationPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_gmd_mb2.merge_patch(
                req.path_params.at("scsAsId"), req.path_params.at("tmgi"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation/{tmgi}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TMGIAllocation>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_gmd_mb2.put(req.path_params.at("scsAsId"), req.path_params.at("tmgi"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route("GET",
                     std::string(kAfGmdMb2ApiRoot) +
                         "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms",
                     [&af_gmd_mb2](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_gmd_mb2.list(req.path_params.at("scsAsId") +
                                                                "/" + req.path_params.at("tmgi"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route(
        "POST",
        std::string(kAfGmdMb2ApiRoot) + "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByMb2>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_gmd_mb2.create(
                req.path_params.at("scsAsId") + "/" + req.path_params.at("tmgi"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route(
        "DELETE",
        std::string(kAfGmdMb2ApiRoot) +
            "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms/{transactionId}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            if (!af_gmd_mb2.remove(req.path_params.at("scsAsId") + "/" + req.path_params.at("tmgi"),
                                   req.path_params.at("transactionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfGmdMb2ApiRoot) +
            "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms/{transactionId}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            auto doc =
                af_gmd_mb2.get(req.path_params.at("scsAsId") + "/" + req.path_params.at("tmgi"),
                               req.path_params.at("transactionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfGmdMb2ApiRoot) +
            "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms/{transactionId}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByMb2Patch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_gmd_mb2.merge_patch(req.path_params.at("scsAsId") + "/" +
                                                      req.path_params.at("tmgi"),
                                                  req.path_params.at("transactionId"),
                                                  json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfGmdMb2ApiRoot) +
            "/{scsAsId}/tmgi-allocation/{tmgi}/delivery-via-mbms/{transactionId}",
        [&af_gmd_mb2](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByMb2>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_gmd_mb2.put(req.path_params.at("scsAsId") + "/" + req.path_params.at("tmgi"),
                                req.path_params.at("transactionId"),
                                j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MB2 group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29122_GMDviaMBMSbyxMB : /3gpp-group-message-delivery-xmb/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services",
                     [&af_gmd_xmb](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_gmd_xmb.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services",
                     [&af_gmd_xmb](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::ServiceCreation>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_gmd_xmb.create(req.path_params.at("scsAsId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route(
        "DELETE",
        std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services/{serviceId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            if (!af_gmd_xmb.remove(req.path_params.at("scsAsId"),
                                   req.path_params.at("serviceId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services/{serviceId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            auto doc =
                af_gmd_xmb.get(req.path_params.at("scsAsId"), req.path_params.at("serviceId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "GET",
        std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services/{serviceId}/delivery-via-mbms",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            json out = json::array();
            for (const auto& doc : af_gmd_xmb.list(req.path_params.at("scsAsId") + "/" +
                                                   req.path_params.at("serviceId"))) {
                out.push_back(doc);
            }
            return sbi_core::http2::Response::json(200, out.dump());
        });
    server.add_route(
        "POST",
        std::string(kAfGmdXmbApiRoot) + "/{scsAsId}/services/{serviceId}/delivery-via-mbms",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByxMB>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_gmd_xmb.create(req.path_params.at("scsAsId") + "/" +
                                                          req.path_params.at("serviceId"),
                                                      j,
                                                      req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route(
        "DELETE",
        std::string(kAfGmdXmbApiRoot) +
            "/{scsAsId}/services/{serviceId}/delivery-via-mbms/{transactionId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            if (!af_gmd_xmb.remove(req.path_params.at("scsAsId") + "/" +
                                       req.path_params.at("serviceId"),
                                   req.path_params.at("transactionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfGmdXmbApiRoot) +
            "/{scsAsId}/services/{serviceId}/delivery-via-mbms/{transactionId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            auto doc = af_gmd_xmb.get(req.path_params.at("scsAsId") + "/" +
                                          req.path_params.at("serviceId"),
                                      req.path_params.at("transactionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfGmdXmbApiRoot) +
            "/{scsAsId}/services/{serviceId}/delivery-via-mbms/{transactionId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByxMBPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_gmd_xmb.merge_patch(req.path_params.at("scsAsId") + "/" +
                                                      req.path_params.at("serviceId"),
                                                  req.path_params.at("transactionId"),
                                                  json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfGmdXmbApiRoot) +
            "/{scsAsId}/services/{serviceId}/delivery-via-mbms/{transactionId}",
        [&af_gmd_xmb](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::GMDViaMBMSByxMB>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_gmd_xmb.put(req.path_params.at("scsAsId") + "/" +
                                    req.path_params.at("serviceId"),
                                req.path_params.at("transactionId"),
                                j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such xMB group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29122_NIDD : /3gpp-nidd/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_nidd.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::NiddConfiguration>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_nidd.create(req.path_params.at("scsAsId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         if (!af_nidd.remove(req.path_params.at("scsAsId"),
                                             req.path_params.at("configurationId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         auto doc = af_nidd.get(req.path_params.at("scsAsId"),
                                                req.path_params.at("configurationId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PATCH",
        std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}",
        [&af_nidd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NiddConfigurationPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_nidd.merge_patch(req.path_params.at("scsAsId"),
                                               req.path_params.at("configurationId"),
                                               json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such NIDD resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("GET",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/downlink-data-deliveries",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc :
                              af_nidd.list(req.path_params.at("scsAsId") + "/" +
                                           req.path_params.at("configurationId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route(
        "POST",
        std::string(kAfNiddApiRoot) +
            "/{scsAsId}/configurations/{configurationId}/downlink-data-deliveries",
        [&af_nidd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::NiddDownlinkDataTransfer>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_nidd.create(req.path_params.at("scsAsId") + "/" +
                                                       req.path_params.at("configurationId"),
                                                   j,
                                                   req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error(), true);
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route("DELETE",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/"
                         "downlink-data-deliveries/{downlinkDataDeliveryId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         if (!af_nidd.remove(req.path_params.at("scsAsId") + "/" +
                                                 req.path_params.at("configurationId"),
                                             req.path_params.at("downlinkDataDeliveryId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/"
                         "downlink-data-deliveries/{downlinkDataDeliveryId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         auto doc = af_nidd.get(req.path_params.at("scsAsId") + "/" +
                                                    req.path_params.at("configurationId"),
                                                req.path_params.at("downlinkDataDeliveryId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PATCH",
        std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}/"
                                      "downlink-data-deliveries/{downlinkDataDeliveryId}",
        [&af_nidd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NiddDownlinkDataTransferPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_nidd.merge_patch(req.path_params.at("scsAsId") + "/" +
                                                   req.path_params.at("configurationId"),
                                               req.path_params.at("downlinkDataDeliveryId"),
                                               json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such NIDD resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}/"
                                      "downlink-data-deliveries/{downlinkDataDeliveryId}",
        [&af_nidd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::NiddDownlinkDataTransfer>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_nidd.put(req.path_params.at("scsAsId") + "/" +
                                 req.path_params.at("configurationId"),
                             req.path_params.at("downlinkDataDeliveryId"),
                             j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such NIDD resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "GET",
        std::string(kAfNiddApiRoot) + "/{scsAsId}/configurations/{configurationId}/rds-ports",
        [&af_nidd](const sbi_core::http2::Request& req) {
            json out = json::array();
            for (const auto& doc : af_nidd.list(req.path_params.at("scsAsId") + "/" +
                                                req.path_params.at("configurationId"))) {
                out.push_back(doc);
            }
            return sbi_core::http2::Response::json(200, out.dump());
        });
    server.add_route("DELETE",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/rds-ports/{portId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         if (!af_nidd.remove(req.path_params.at("scsAsId") + "/" +
                                                 req.path_params.at("configurationId"),
                                             req.path_params.at("portId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/rds-ports/{portId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         auto doc = af_nidd.get(req.path_params.at("scsAsId") + "/" +
                                                    req.path_params.at("configurationId"),
                                                req.path_params.at("portId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such NIDD resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route("PUT",
                     std::string(kAfNiddApiRoot) +
                         "/{scsAsId}/configurations/{configurationId}/rds-ports/{portId}",
                     [&af_nidd](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::ManagePort>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         if (!af_nidd.put(req.path_params.at("scsAsId") + "/" +
                                              req.path_params.at("configurationId"),
                                          req.path_params.at("portId"),
                                          j)) {
                             // PUT on this API creates the resource when it does not yet exist; the
                             // store's put() only replaces, so fall through to create under the
                             // addressed id.
                             const auto inserted =
                                 af_nidd.create_with_id(req.path_params.at("scsAsId") + "/" +
                                                            req.path_params.at("configurationId"),
                                                        req.path_params.at("portId"),
                                                        j,
                                                        req.token_sub);
                             if (!inserted) {
                                 return nef_store_refused(req, inserted.error());
                             }
                             sbi_core::http2::Response created;
                             created.status = 201;
                             created.headers.emplace("content-type", "application/json");
                             created.body = j.dump();
                             return created;
                         }
                         return sbi_core::http2::Response::json(200, j.dump());
                     });
    // --- TS29122_PfdManagement : /3gpp-pfd-management/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_pfd.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::PfdManagement>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_pfd.create(req.path_params.at("scsAsId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         if (!af_pfd.remove(req.path_params.at("scsAsId"),
                                            req.path_params.at("transactionId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such PFD management resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         auto doc = af_pfd.get(req.path_params.at("scsAsId"),
                                               req.path_params.at("transactionId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such PFD management resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PATCH",
        std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_pfd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::PfdManagementPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_pfd.merge_patch(req.path_params.at("scsAsId"),
                                              req.path_params.at("transactionId"),
                                              json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PFD management resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_pfd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PfdManagement>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_pfd.put(
                    req.path_params.at("scsAsId"), req.path_params.at("transactionId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PFD management resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route("DELETE",
                     std::string(kAfPfdApiRoot) +
                         "/{scsAsId}/transactions/{transactionId}/applications/{appId}",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         if (!af_pfd.remove(req.path_params.at("scsAsId") + "/" +
                                                req.path_params.at("transactionId"),
                                            req.path_params.at("appId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such PFD management resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfPfdApiRoot) +
                         "/{scsAsId}/transactions/{transactionId}/applications/{appId}",
                     [&af_pfd](const sbi_core::http2::Request& req) {
                         auto doc = af_pfd.get(req.path_params.at("scsAsId") + "/" +
                                                   req.path_params.at("transactionId"),
                                               req.path_params.at("appId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such PFD management resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PATCH",
        std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}/applications/{appId}",
        [&af_pfd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::PfdData_PfdManagement>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_pfd.merge_patch(req.path_params.at("scsAsId") + "/" +
                                                  req.path_params.at("transactionId"),
                                              req.path_params.at("appId"),
                                              json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PFD management resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfPfdApiRoot) + "/{scsAsId}/transactions/{transactionId}/applications/{appId}",
        [&af_pfd](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PfdData_PfdManagement>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_pfd.put(req.path_params.at("scsAsId") + "/" +
                                req.path_params.at("transactionId"),
                            req.path_params.at("appId"),
                            j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PFD management resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29522_AIoT : /3gpp-aiot/v1 (ADR-0327) ---
    server.add_route("POST",
                     std::string(kAfAiotApiRoot) + "/request-cmd",
                     [&ambient_iot](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::CommandReq_AIoT>(req, err);
                         return body ? ambient_iot.request("request-cmd", json(*body)) : err;
                     });
    server.add_route("POST",
                     std::string(kAfAiotApiRoot) + "/request-inv",
                     [&ambient_iot](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::InventoryReq_AIoT>(req, err);
                         return body ? ambient_iot.request("request-inv", json(*body)) : err;
                     });
    server.add_route(
        "POST",
        "/nnef-callback/v1/aiot-notify/{operation}/{part}",
        [&ambient_iot](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AIoTNotif_Naiotf_AIoT>(req, err);
            return body ? ambient_iot.notified(req.path_params.at("operation"),
                                               req.path_params.at("part"),
                                               json(*body))
                        : err;
        },
        sbi_core::http2::RouteAuth::None); // TS 33.501 13.4.1.0
    // --- TS29522_AKMA : /3gpp-akma/v1 (ADR-0327) ---
    // ADR-0496, TS 33.535 6.3: the AF outside the operator's network gets KAF via the NEF. The NEF
    // asks the AAnF (Naanf_AKMA_ApplicationKey_Get) with its own token -- the SUPI comes back to
    // the NEF, never to the AF -- and, unless the AF said the UE id is not needed (anonInd),
    // returns the GPSI from Nudm_SDM (id-translation-result) instead.
    server.add_route(
        "POST",
        std::string(kAfAkmaApiRoot) + "/retrieve",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AkmaAfKeyRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!aanf_base_url) {
                return sbi_core::http2::problem_response(
                    501, "Not Implemented", "no AAnF is configured (aanf_base_url)", std::nullopt);
            }
            sbi_core::http2::ClientRequest aanf_req;
            aanf_req.method = "POST";
            aanf_req.url = *aanf_base_url + "/naanf-akma/v1/retrieve-applicationkey";
            aanf_req.headers.emplace("content-type", "application/json");
            if (auto token = aanf_oauth.get_bearer_token()) {
                aanf_req.headers.emplace("authorization", "Bearer " + *token);
            }
            sbi_gen::AkmaAfKeyRequest forward = *body;
            forward.notifUri
                .reset(); // the NEF does not relay service-disable notifications (6.8.2)
            aanf_req.body = json(forward).dump();
            const auto aanf_resp = udr_client.send(aanf_req);
            if (!aanf_resp) {
                return sbi_core::http2::problem_response(504,
                                                         "Gateway Timeout",
                                                         "AAnF not reachable: " + aanf_resp.error(),
                                                         std::nullopt);
            }
            if (aanf_resp->status != 200) {
                // K_AKMA_NOT_PRESENT and the like: the AAnF's answer, relayed as-is.
                sbi_core::http2::Response relayed;
                relayed.status = static_cast<int>(aanf_resp->status);
                relayed.headers.emplace("content-type", "application/problem+json");
                relayed.body = aanf_resp->body;
                return relayed;
            }
            sbi_gen::AkmaAfKeyData data;
            try {
                data = json::parse(aanf_resp->body).get<sbi_gen::AkmaAfKeyData>();
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(502,
                                                         "Bad Gateway",
                                                         std::string("AAnF answer malformed: ") +
                                                             e.what(),
                                                         std::nullopt);
            }
            sbi_gen::AkmaAfKeyData out;
            out.kaf = data.kaf;
            out.expiry = data.expiry;
            // "The NEF shall not send the SUPI to the AF" (6.3 step 5).
            if (!body->anonInd.value_or(false) && data.supi) {
                sbi_core::http2::ClientRequest udm_req;
                udm_req.method = "GET";
                udm_req.url = udm_base_url + "/nudm-sdm/v2/" +
                              sbi_core::uri::encode_path_segment(*data.supi) +
                              "/id-translation-result";
                if (const auto udm_resp = udr_client.send(udm_req);
                    udm_resp && udm_resp->status == 200) {
                    const auto r = json::parse(udm_resp->body, nullptr, false);
                    if (r.is_object() && r.contains("gpsi") && r.at("gpsi").is_string()) {
                        out.gpsi = r.at("gpsi").get<std::string>();
                    }
                } else {
                    spdlog::warn("nef: no GPSI for the AKMA response (UDM {})",
                                 udm_resp ? std::to_string(udm_resp->status) : udm_resp.error());
                }
            }
            return sbi_core::http2::Response::json(200, json(out).dump());
        });
    // --- TS29522_AMPolicyAuthorization : /3gpp-am-policyauthorization/v1 (ADR-0327) ---
    server.add_route("POST",
                     std::string(kAfAmPolicyAuthApiRoot) + "/{afId}/app-am-contexts",
                     [&af_am_policy_auth](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::AppAmContextExpData>(
                             req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_am_policy_auth.create(req.path_params.at("afId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route(
        "DELETE",
        std::string(kAfAmPolicyAuthApiRoot) + "/{afId}/app-am-contexts/{appAmContextId}",
        [&af_am_policy_auth](const sbi_core::http2::Request& req) {
            if (!af_am_policy_auth.remove(req.path_params.at("afId"),
                                          req.path_params.at("appAmContextId"))) {
                // TS 29.522 table 5.17.5.3-1.
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AM policy context",
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfAmPolicyAuthApiRoot) + "/{afId}/app-am-contexts/{appAmContextId}",
        [&af_am_policy_auth](const sbi_core::http2::Request& req) {
            auto doc = af_am_policy_auth.get(req.path_params.at("afId"),
                                             req.path_params.at("appAmContextId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AM policy context",
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfAmPolicyAuthApiRoot) + "/{afId}/app-am-contexts/{appAmContextId}",
        [&af_am_policy_auth](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::AppAmContextExpUpdateData>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_am_policy_auth.merge_patch(req.path_params.at("afId"),
                                                         req.path_params.at("appAmContextId"),
                                                         json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AM policy context",
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("DELETE",
                     std::string(kAfAmPolicyAuthApiRoot) +
                         "/{afId}/app-am-contexts/{appAmContextId}/events-subscription",
                     [&af_am_policy_auth](const sbi_core::http2::Request& req) {
                         if (!af_am_policy_auth.remove(req.path_params.at("afId") + "/" +
                                                           req.path_params.at("appAmContextId"),
                                                       "events-subscription")) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such AM policy context", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route(
        "PUT",
        std::string(kAfAmPolicyAuthApiRoot) +
            "/{afId}/app-am-contexts/{appAmContextId}/events-subscription",
        [&af_am_policy_auth](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AmEventsSubscData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_am_policy_auth.put(req.path_params.at("afId") + "/" +
                                           req.path_params.at("appAmContextId"),
                                       "events-subscription",
                                       j)) {
                // PUT on this API creates the resource when it does not yet exist; the store's
                // put() only replaces, so fall through to create under the addressed id.
                const auto inserted = af_am_policy_auth.create_with_id(
                    req.path_params.at("afId") + "/" + req.path_params.at("appAmContextId"),
                    "events-subscription",
                    j,
                    req.token_sub);
                if (!inserted) {
                    return nef_store_refused(req, inserted.error());
                }
                sbi_core::http2::Response created;
                created.status = 201;
                created.headers.emplace("content-type", "application/json");
                created.body = j.dump();
                return created;
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29522_EASDeployment : /3gpp-eas-deployment/v1 (ADR-0327) ---
    server.add_route(
        "POST",
        std::string(kAfEasDeployApiRoot) + "/remove-edis",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::EdiDeleteCriteria>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "EAS deployment info: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    server.add_route("GET",
                     std::string(kAfEasDeployApiRoot) + "/{afId}/eas-deployment-info",
                     [&af_eas_deploy](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_eas_deploy.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfEasDeployApiRoot) + "/{afId}/eas-deployment-info",
                     [&af_eas_deploy](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::EasDeployInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_eas_deploy.create(req.path_params.at("afId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfEasDeployApiRoot) +
                         "/{afId}/eas-deployment-info/{easDeployInfoId}",
                     [&af_eas_deploy](const sbi_core::http2::Request& req) {
                         if (!af_eas_deploy.remove(req.path_params.at("afId"),
                                                   req.path_params.at("easDeployInfoId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such EAS deployment info", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfEasDeployApiRoot) +
                         "/{afId}/eas-deployment-info/{easDeployInfoId}",
                     [&af_eas_deploy](const sbi_core::http2::Request& req) {
                         auto doc = af_eas_deploy.get(req.path_params.at("afId"),
                                                      req.path_params.at("easDeployInfoId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such EAS deployment info", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PUT",
        std::string(kAfEasDeployApiRoot) + "/{afId}/eas-deployment-info/{easDeployInfoId}",
        [&af_eas_deploy](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EasDeployInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_eas_deploy.put(
                    req.path_params.at("afId"), req.path_params.at("easDeployInfoId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such EAS deployment info", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29522_ECSAddress : /3gpp-ecs-address/v1 (ADR-0327) ---
    server.add_route(
        "POST",
        std::string(kAfEcsAddressApiRoot) + "/remove-ecsaddr",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::EcsAddrDeleteCriteria>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(501,
                                                     "Not Implemented",
                                                     "ECS address configuration: no downstream is "
                                                     "wired for this operation in this core",
                                                     std::nullopt);
        });
    server.add_route("GET",
                     std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations",
                     [&af_ecs_address](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ecs_address.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations",
                     [&af_ecs_address](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::EcsAddrInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created =
                             af_ecs_address.create(req.path_params.at("afId"), j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route(
        "DELETE",
        std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations/{configId}",
        [&af_ecs_address](const sbi_core::http2::Request& req) {
            if (!af_ecs_address.remove(req.path_params.at("afId"),
                                       req.path_params.at("configId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address configuration", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations/{configId}",
        [&af_ecs_address](const sbi_core::http2::Request& req) {
            auto doc =
                af_ecs_address.get(req.path_params.at("afId"), req.path_params.at("configId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations/{configId}",
        [&af_ecs_address](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::EcsAddrInfoPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_ecs_address.merge_patch(
                req.path_params.at("afId"), req.path_params.at("configId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfEcsAddressApiRoot) + "/{afId}/configurations/{configId}",
        [&af_ecs_address](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsAddrInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_ecs_address.put(
                    req.path_params.at("afId"), req.path_params.at("configId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29522_MBSSession : /3gpp-mbs-session/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfMbsSessionApiRoot) + "/mbs-pp",
                     [&af_mbs_session](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_mbs_session.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfMbsSessionApiRoot) + "/mbs-pp",
                     [&af_mbs_session](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::MbsPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created = af_mbs_session.create("", j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfMbsSessionApiRoot) + "/mbs-pp/{mbsPpId}",
                     [&af_mbs_session](const sbi_core::http2::Request& req) {
                         if (!af_mbs_session.remove("", req.path_params.at("mbsPpId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such MBS session resource", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfMbsSessionApiRoot) + "/mbs-pp/{mbsPpId}",
                     [&af_mbs_session](const sbi_core::http2::Request& req) {
                         auto doc = af_mbs_session.get("", req.path_params.at("mbsPpId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such MBS session resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PATCH",
        std::string(kAfMbsSessionApiRoot) + "/mbs-pp/{mbsPpId}",
        [&af_mbs_session](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::MbsPpDataPatch>(req, err).has_value()) {
                return err;
            }
            auto patched = af_mbs_session.merge_patch(
                "", req.path_params.at("mbsPpId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MBS session resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("PUT",
                     std::string(kAfMbsSessionApiRoot) + "/mbs-pp/{mbsPpId}",
                     [&af_mbs_session](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::MbsPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         if (!af_mbs_session.put("", req.path_params.at("mbsPpId"), j)) {
                             // PUT only replaces: the YAML answers 200/204, never 201
                             // (REVIEW-5ae0ef1 SPEC-07).
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such MBS session resource", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, j.dump());
                     });
    // ADR-1095: the sessions are made by an MB-SMF. Before the routes of one session: the first
    // that fits is taken.
    const auto mbs_path = std::string(kAfMbsSessionApiRoot) + "/mbs-sessions";
    server.add_route(
        "POST", mbs_path, [&mbs_sessions, mbs_path](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::MbsSessionCreateReq>(req, err);
            return body ? mbs_sessions.create(req.token_sub, mbs_path, json(*body)) : err;
        });
    server.add_route(
        "GET", mbs_path + "/subscriptions", [&mbs_sessions](const sbi_core::http2::Request& req) {
            return mbs_sessions.subscriptions(req.token_sub);
        });
    server.add_route("POST",
                     mbs_path + "/subscriptions",
                     [&mbs_sessions, mbs_path](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::MbsSessionSubsc>(req, err);
                         return body ? mbs_sessions.subscribe(
                                           req.token_sub, mbs_path + "/subscriptions", json(*body))
                                     : err;
                     });
    server.add_route("GET",
                     mbs_path + "/subscriptions/{subscriptionId}",
                     [&mbs_sessions](const sbi_core::http2::Request& req) {
                         return mbs_sessions.subscription(req.token_sub,
                                                          req.path_params.at("subscriptionId"));
                     });
    server.add_route("DELETE",
                     mbs_path + "/subscriptions/{subscriptionId}",
                     [&mbs_sessions](const sbi_core::http2::Request& req) {
                         return mbs_sessions.unsubscribe(req.token_sub,
                                                         req.path_params.at("subscriptionId"));
                     });
    server.add_route("PATCH",
                     mbs_path + "/{mbsSessionRef}",
                     [&mbs_sessions](const sbi_core::http2::Request& req) {
                         const auto changes = sbi_core::http2::parse_json_patch_body(req);
                         return changes ? mbs_sessions.update(req.token_sub,
                                                              req.path_params.at("mbsSessionRef"),
                                                              *changes)
                                        : changes.error();
                     });
    server.add_route("DELETE",
                     mbs_path + "/{mbsSessionRef}",
                     [&mbs_sessions](const sbi_core::http2::Request& req) {
                         return mbs_sessions.remove(req.token_sub,
                                                    req.path_params.at("mbsSessionRef"));
                     });
    server.add_route(
        "POST",
        "/nnef-callback/v1/mbs-session-notify/{id}",
        [&mbs_sessions](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::StatusNotifyReqData_Nmbsmf_MBSSession>(
                    req, err);
            return body ? mbs_sessions.notified(req.path_params.at("id"), json(*body)) : err;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);
    // --- TS29522_MBSUserService and TS29522_MBSUserDataIngestSession, by an MBSF (ADR-1101) ---
    const auto add_broadcasts = [&server, &mbs_broadcasts](nef::MbsBroadcasts::Kind kind,
                                                           const std::string& path,
                                                           auto type) {
        using Body = decltype(type);
        server.add_route("GET", path, [&mbs_broadcasts, kind](const sbi_core::http2::Request& req) {
            return mbs_broadcasts->list(kind, req.token_sub);
        });
        server.add_route(
            "POST", path, [&mbs_broadcasts, kind, path](const sbi_core::http2::Request& req) {
                sbi_core::http2::Response err;
                const auto body = sbi_core::http2::parse_json_body<Body>(req, err);
                return body ? mbs_broadcasts->create(kind, req.token_sub, path, json(*body)) : err;
            });
        for (const char* method : {"GET", "DELETE"}) {
            server.add_route(method,
                             path + "/{id}",
                             [&mbs_broadcasts, kind, method](const sbi_core::http2::Request& req) {
                                 return mbs_broadcasts->one(
                                     kind, method, req.token_sub, req.path_params.at("id"));
                             });
        }
        server.add_route(
            "PUT", path + "/{id}", [&mbs_broadcasts, kind](const sbi_core::http2::Request& req) {
                sbi_core::http2::Response err;
                const auto body = sbi_core::http2::parse_json_body<Body>(req, err);
                return body ? mbs_broadcasts->one(
                                  kind, "PUT", req.token_sub, req.path_params.at("id"), json(*body))
                            : err;
            });
        server.add_route(
            "PATCH", path + "/{id}", [&mbs_broadcasts, kind](const sbi_core::http2::Request& req) {
                const auto at = req.headers.find("content-type");
                if (at == req.headers.end() ||
                    !at->second.starts_with("application/merge-patch+json")) {
                    return sbi_core::http2::problem_response(
                        415,
                        "Unsupported Media Type",
                        "application/merge-patch+json is needed",
                        "UNSUPPORTED_MEDIA_TYPE");
                }
                auto patch = json::parse(req.body, nullptr, false);
                if (!patch.is_object()) {
                    return sbi_core::http2::problem_response(
                        400, "Bad Request", "the body is not a JSON object", "INVALID_MSG_FORMAT");
                }
                return mbs_broadcasts->one(
                    kind, "PATCH", req.token_sub, req.path_params.at("id"), std::move(patch));
            });
    };
    add_broadcasts(nef::MbsBroadcasts::Kind::Service,
                   std::string(kAfMbsServiceApiRoot) + "/mbs-user-services",
                   sbi_gen::MBSUserService{});
    add_broadcasts(nef::MbsBroadcasts::Kind::Session,
                   std::string(kAfMbsIngestApiRoot) + "/sessions",
                   sbi_gen::MBSUserDataIngSession{});
    add_broadcasts(nef::MbsBroadcasts::Kind::Subscription,
                   std::string(kAfMbsIngestApiRoot) + "/status-subscriptions",
                   sbi_gen::MBSUserDataIngStatSubsc{});
    server.add_route(
        "POST",
        "/nnef-callback/v1/mbs-ingest-notify/{id}",
        [&mbs_broadcasts](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::MBSUserDataIngStatNotif>(req, err);
            return body ? mbs_broadcasts->notified(req.path_params.at("id"), json(*body)) : err;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);
    // --- TS29522_MBSTMGI : /3gpp-mbs-tmgi/v1, done by an MB-SMF (ADR-1094) ---
    server.add_route("POST",
                     std::string(kAfMbsTmgiApiRoot) + "/allocate",
                     [&mbs_tmgis](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::TmgiAllocRequest>(req, err);
                         return body.has_value() ? mbs_tmgis.allocate(json(*body)) : err;
                     });
    server.add_route("POST",
                     std::string(kAfMbsTmgiApiRoot) + "/deallocate",
                     [&mbs_tmgis](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::TmgiDeallocRequest>(req,
                                                                                           err);
                         return body.has_value() ? mbs_tmgis.deallocate(json(*body)) : err;
                     });
    // --- TS29522_MoLcsNotify : /3gpp-mo-lcs-notify/v1 (ADR-0327) ---
    server.add_route(
        "POST", std::string(kAfMoLcsApiRoot) + "/", [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::LocUpdateData_MoLcsNotify>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "MO-LCS notification: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    // --- TS29522_TimeSyncExposure : /3gpp-time-sync/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions",
                     [&af_time_sync](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_time_sync.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route(
        "POST",
        std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions",
        [&af_time_sync, confirm_expiry](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TimeSyncExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            confirm_expiry(j, "/expiry");
            const auto id_created =
                af_time_sync.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route("DELETE",
                     std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_time_sync](const sbi_core::http2::Request& req) {
                         if (!af_time_sync.remove(req.path_params.at("afId"),
                                                  req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such time sync resource",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route(
        "GET",
        std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            auto doc =
                af_time_sync.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such time sync resource", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_time_sync, confirm_expiry](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TimeSyncExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            confirm_expiry(j, "/expiry");
            if (!af_time_sync.put(
                    req.path_params.at("afId"), req.path_params.at("subscriptionId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such time sync resource", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "GET",
        std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions/{subscriptionId}/configurations",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            json out = json::array();
            for (const auto& doc : af_time_sync.list(req.path_params.at("afId") + "/" +
                                                     req.path_params.at("subscriptionId"))) {
                out.push_back(doc);
            }
            return sbi_core::http2::Response::json(200, out.dump());
        });
    server.add_route(
        "POST",
        std::string(kAfTimeSyncApiRoot) + "/{afId}/subscriptions/{subscriptionId}/configurations",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TimeSyncExposureConfig>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_time_sync.create(req.path_params.at("afId") + "/" +
                                                            req.path_params.at("subscriptionId"),
                                                        j,
                                                        req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route(
        "DELETE",
        std::string(kAfTimeSyncApiRoot) +
            "/{afId}/subscriptions/{subscriptionId}/configurations/{instanceReference}",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            if (!af_time_sync.remove(req.path_params.at("afId") + "/" +
                                         req.path_params.at("subscriptionId"),
                                     req.path_params.at("instanceReference"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such time sync resource", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfTimeSyncApiRoot) +
            "/{afId}/subscriptions/{subscriptionId}/configurations/{instanceReference}",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            auto doc = af_time_sync.get(req.path_params.at("afId") + "/" +
                                            req.path_params.at("subscriptionId"),
                                        req.path_params.at("instanceReference"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such time sync resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfTimeSyncApiRoot) +
            "/{afId}/subscriptions/{subscriptionId}/configurations/{instanceReference}",
        [&af_time_sync](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TimeSyncExposureConfig>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_time_sync.put(req.path_params.at("afId") + "/" +
                                      req.path_params.at("subscriptionId"),
                                  req.path_params.at("instanceReference"),
                                  j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such time sync resource", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // --- TS29522_UAVFlightAssistance : /3gpp-uav-fa/v1 (ADR-0327) ---
    server.add_route("GET",
                     std::string(kAfUavFaApiRoot) + "/{afId}/configurations",
                     [&af_uav_fa](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_uav_fa.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route(
        "POST",
        std::string(kAfUavFaApiRoot) + "/{afId}/configurations",
        [&af_uav_fa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::UavFlightAssistance>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_uav_fa.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            // req.path still carries any query string (the router strips it only for
            // matching), so Location must be built from the path portion alone.
            const auto path_only = req.path.substr(0, req.path.find('?'));
            resp.headers.emplace("location", path_only + "/" + id);
            resp.body = j.dump();
            return resp;
        });
    server.add_route(
        "DELETE",
        std::string(kAfUavFaApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_uav_fa](const sbi_core::http2::Request& req) {
            if (!af_uav_fa.remove(req.path_params.at("afId"),
                                  req.path_params.at("configurationId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UAV flight assistance configuration", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        std::string(kAfUavFaApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_uav_fa](const sbi_core::http2::Request& req) {
            auto doc =
                af_uav_fa.get(req.path_params.at("afId"), req.path_params.at("configurationId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UAV flight assistance configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfUavFaApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_uav_fa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::UavFlightAssistancePatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_uav_fa.merge_patch(req.path_params.at("afId"),
                                                 req.path_params.at("configurationId"),
                                                 json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UAV flight assistance configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfUavFaApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_uav_fa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::UavFlightAssistance>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_uav_fa.put(
                    req.path_params.at("afId"), req.path_params.at("configurationId"), j)) {
                // PUT only replaces: the YAML answers 200/204, never 201 (REVIEW-5ae0ef1 SPEC-07).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UAV flight assistance configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "POST",
        std::string(kAfUavFaApiRoot) + "/{afId}/retrieve",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::UAVFlightInfoReq>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "UAV flight assistance configuration: no downstream is wired for this operation in "
                "this core",
                std::nullopt);
        });
    // --- TS29522_UEAddress : /3gpp-ue-address/v1 (ADR-0327) ---
    server.add_route(
        "POST",
        std::string(kAfUeAddressApiRoot) + "/retrieve",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::UeAddressReq>(req, err).has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "UE address resource: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    server.add_route("GET",
                     std::string(kAfUeAddressApiRoot) + "/subscriptions",
                     [&af_ue_address](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ue_address.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });
    server.add_route("POST",
                     std::string(kAfUeAddressApiRoot) + "/subscriptions",
                     [&af_ue_address](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::UeAddrSubsc>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created = af_ue_address.create("", j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         // req.path still carries any query string (the router strips it only for
                         // matching), so Location must be built from the path portion alone.
                         const auto path_only = req.path.substr(0, req.path.find('?'));
                         resp.headers.emplace("location", path_only + "/" + id);
                         resp.body = j.dump();
                         return resp;
                     });
    server.add_route("DELETE",
                     std::string(kAfUeAddressApiRoot) + "/subscriptions/{subscriptionId}",
                     [&af_ue_address](const sbi_core::http2::Request& req) {
                         if (!af_ue_address.remove("", req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such UE address resource",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    server.add_route("GET",
                     std::string(kAfUeAddressApiRoot) + "/subscriptions/{subscriptionId}",
                     [&af_ue_address](const sbi_core::http2::Request& req) {
                         auto doc = af_ue_address.get("", req.path_params.at("subscriptionId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such UE address resource",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    // --- TS29522_VFLNFDiscovery : /3gpp-vfl-nf-discovery/v1 (ADR-0327) ---
    server.add_route(
        "POST",
        std::string(kAfVflDiscApiRoot) + "/discover-nwdaf",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NwdafDiscoveryRequest>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "VFL NF discovery request: no downstream is wired for this operation in this core",
                std::nullopt);
        });
    server.add_route(
        "POST",
        std::string(kAfVflDiscApiRoot) + "/release-nwdaf",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::NwdafReleaseRequest>(req, err)
                     .has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "VFL NF discovery request: no downstream is wired for this operation in this core",
                std::nullopt);
        });

    // --- ADR-0326: fifteen AF services generated from verified spec data ---

    // TS29122_ChargeableParty -- /3gpp-chargeable-party/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfChargeablePartyApiRoot) + "/{scsAsId}/transactions",
                     [&af_chargeable_party](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc :
                              af_chargeable_party.list(req.path_params.at("scsAsId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfChargeablePartyApiRoot) + "/{scsAsId}/transactions",
        [&af_chargeable_party](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ChargeableParty>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_chargeable_party.create(req.path_params.at("scsAsId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfChargeablePartyApiRoot) + "/" +
                                     req.path_params.at("scsAsId") + "/transactions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfChargeablePartyApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_chargeable_party](const sbi_core::http2::Request& req) {
            auto doc = af_chargeable_party.get(req.path_params.at("scsAsId"),
                                               req.path_params.at("transactionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such chargeable party transaction", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfChargeablePartyApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_chargeable_party](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::ChargeablePartyPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_chargeable_party.merge_patch(req.path_params.at("scsAsId"),
                                                           req.path_params.at("transactionId"),
                                                           json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such chargeable party transaction", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfChargeablePartyApiRoot) + "/{scsAsId}/transactions/{transactionId}",
        [&af_chargeable_party](const sbi_core::http2::Request& req) {
            if (!af_chargeable_party.remove(req.path_params.at("scsAsId"),
                                            req.path_params.at("transactionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such chargeable party transaction", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_5GLANParameterProvision -- /3gpp-5glan-pp/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions",
                     [&af_5glan_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_5glan_pp.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions",
        [&af_5glan_pp, &vn_groups](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::N5GLanParametersProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_5glan_pp.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            if (vn_groups) {
                if (auto refused = vn_groups->create(req.path_params.at("afId"), id, j)) {
                    return *std::move(refused);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAf5glanPpApiRoot) + "/" + req.path_params.at("afId") +
                                     "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_5glan_pp](const sbi_core::http2::Request& req) {
            auto doc =
                af_5glan_pp.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such 5GLAN parameter provisioning",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_5glan_pp, &vn_groups](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::N5GLanParametersProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (vn_groups) {
                return vn_groups->replace(
                    req.path_params.at("afId"), req.path_params.at("subscriptionId"), j);
            }
            if (!af_5glan_pp.put(
                    req.path_params.at("afId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such 5GLAN parameter provisioning",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_5glan_pp, &vn_groups](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::N5GLanParametersProvisionPatch>(req, err)
                     .has_value()) {
                return err;
            }
            // REVIEW-5ae0ef1 SPEC-03: the body is a 5GLanParametersProvisionPatch wrapper, not a
            // patch of the resource. Its 5gLanParams replaces the stored 5gLanParams; its
            // 5gLanParamsPatch (deprecated: "the 5gLanParams attribute should be used instead",
            // TS 29.522 table 5.7.2.3.5-1) is merged into them, and is not applied when
            // 5gLanParams is also present.
            const auto af_id = req.path_params.at("afId");
            const auto sub_id = req.path_params.at("subscriptionId");
            auto updated = af_5glan_pp.get(af_id, sub_id);
            if (!updated.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such 5GLAN parameter provisioning",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            const json body = json::parse(req.body);
            if (body.contains("5gLanParams")) {
                (*updated)["5gLanParams"] = body.at("5gLanParams");
            } else if (body.contains("5gLanParamsPatch")) {
                json params = updated->value("5gLanParams", json::object());
                params.merge_patch(body.at("5gLanParamsPatch"));
                (*updated)["5gLanParams"] = std::move(params);
            }
            try {
                (void)updated->get<sbi_gen::N5GLanParametersProvision>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400,
                    "The patched resource is not a 5GLanParametersProvision",
                    e.what(),
                    sbi_core::http2::dto_error_cause(e));
            }
            if (vn_groups) {
                return vn_groups->replace(af_id, sub_id, *updated);
            }
            if (!af_5glan_pp.put(af_id, sub_id, *updated)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such 5GLAN parameter provisioning",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, updated->dump());
        });
    server.add_route("DELETE",
                     std::string(kAf5glanPpApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_5glan_pp, &vn_groups](const sbi_core::http2::Request& req) {
                         if (vn_groups) {
                             return vn_groups->end(req.path_params.at("afId"),
                                                   req.path_params.at("subscriptionId"));
                         }
                         if (!af_5glan_pp.remove(req.path_params.at("afId"),
                                                 req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such 5GLAN parameter provisioning",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_AMInfluence -- /3gpp-am-influence/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions",
                     [&af_am_influence](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_am_influence.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions",
        [&af_am_influence](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AmInfluSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_am_influence.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfAmInfluenceApiRoot) + "/" +
                                     req.path_params.at("afId") + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_am_influence](const sbi_core::http2::Request& req) {
                         auto doc = af_am_influence.get(req.path_params.at("afId"),
                                                        req.path_params.at("subscriptionId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such AM influence subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route(
        "PUT",
        std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_am_influence](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AmInfluSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_am_influence.put(
                    req.path_params.at("afId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AM influence subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_am_influence](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::AmInfluSubPatch>(req, err).has_value()) {
                return err;
            }
            auto patched = af_am_influence.merge_patch(req.path_params.at("afId"),
                                                       req.path_params.at("subscriptionId"),
                                                       json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AM influence subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("DELETE",
                     std::string(kAfAmInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_am_influence](const sbi_core::http2::Request& req) {
                         if (!af_am_influence.remove(req.path_params.at("afId"),
                                                     req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such AM influence subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_ApplyingBdtPolicy -- /3gpp-applying-bdt-policy/v1, root and method set read from the
    // YAML (ADR-0326).
    server.add_route("GET",
                     std::string(kAfApplyBdtApiRoot) + "/{afId}/subscriptions",
                     [&af_apply_bdt](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_apply_bdt.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfApplyBdtApiRoot) + "/{afId}/subscriptions",
        [&af_apply_bdt, &background_data](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AppliedBdtPolicy>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_apply_bdt.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            if (background_data) {
                return background_data->apply(req.path_params.at("afId"), id, j);
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfApplyBdtApiRoot) + "/" +
                                     req.path_params.at("afId") + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfApplyBdtApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_apply_bdt](const sbi_core::http2::Request& req) {
            auto doc =
                af_apply_bdt.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such applied BDT policy", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfApplyBdtApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_apply_bdt, &background_data](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::AppliedBdtPolicyPatch>(req, err)
                     .has_value()) {
                return err;
            }
            if (background_data) {
                return background_data->apply_other(req.path_params.at("afId"),
                                                    req.path_params.at("subscriptionId"),
                                                    json::parse(req.body));
            }
            auto patched = af_apply_bdt.merge_patch(req.path_params.at("afId"),
                                                    req.path_params.at("subscriptionId"),
                                                    json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such applied BDT policy", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfApplyBdtApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_apply_bdt, &background_data](const sbi_core::http2::Request& req) {
            if (background_data) {
                return background_data->end_applied(req.path_params.at("afId"),
                                                    req.path_params.at("subscriptionId"));
            }
            if (!af_apply_bdt.remove(req.path_params.at("afId"),
                                     req.path_params.at("subscriptionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such applied BDT policy", "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_DNAIMapping -- /3gpp-dnai-mapping/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfDnaiMappingApiRoot) + "/{afId}/subscriptions",
                     [&af_dnai_mapping](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_dnai_mapping.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfDnaiMappingApiRoot) + "/{afId}/subscriptions",
        [&af_dnai_mapping](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::DnaiMapSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_dnai_mapping.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfDnaiMappingApiRoot) + "/" +
                                     req.path_params.at("afId") + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfDnaiMappingApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_dnai_mapping](const sbi_core::http2::Request& req) {
                         auto doc = af_dnai_mapping.get(req.path_params.at("afId"),
                                                        req.path_params.at("subscriptionId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such DNAI mapping subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route("DELETE",
                     std::string(kAfDnaiMappingApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_dnai_mapping](const sbi_core::http2::Request& req) {
                         if (!af_dnai_mapping.remove(req.path_params.at("afId"),
                                                     req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such DNAI mapping subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_EcsAddressProvision -- /3gpp-ecs-address-provision/v1, root and method set read from
    // the YAML (ADR-0326).
    server.add_route("GET",
                     std::string(kAfEcsAddrProvApiRoot) + "/{afId}/configurations",
                     [&af_ecs_addr_prov](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ecs_addr_prov.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfEcsAddrProvApiRoot) + "/{afId}/configurations",
        [&af_ecs_addr_prov](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsAddressProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_ecs_addr_prov.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfEcsAddrProvApiRoot) + "/" +
                                     req.path_params.at("afId") + "/configurations/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfEcsAddrProvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_ecs_addr_prov](const sbi_core::http2::Request& req) {
            auto doc = af_ecs_addr_prov.get(req.path_params.at("afId"),
                                            req.path_params.at("configurationId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfEcsAddrProvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_ecs_addr_prov](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsAddressProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_ecs_addr_prov.put(
                    req.path_params.at("afId"), req.path_params.at("configurationId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfEcsAddrProvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_ecs_addr_prov](const sbi_core::http2::Request& req) {
            if (!af_ecs_addr_prov.remove(req.path_params.at("afId"),
                                         req.path_params.at("configurationId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ECS address provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_ImsParamProvision -- /3gpp-ims-pp/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfImsPpApiRoot) + "/pp",
                     [&af_ims_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ims_pp.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfImsPpApiRoot) + "/pp",
                     [&af_ims_pp](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created = af_ims_pp.create("", j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kAfImsPpApiRoot) + "/pp/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfImsPpApiRoot) + "/pp/{ppId}",
        [&af_ims_pp](const sbi_core::http2::Request& req) {
            auto doc = af_ims_pp.get("", req.path_params.at("ppId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfImsPpApiRoot) + "/pp/{ppId}",
        [&af_ims_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_ims_pp.put("", req.path_params.at("ppId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    // IMS parameter provisioning: TS 29.522 declares this PATCH as application/json-patch+json --
    // RFC 6902, an ordered array of operations -- not the merge-patch every other service in this
    // batch uses. Applying a merge to a JSON Patch array would silently store the array itself as
    // the document. Same idiom as the AMF's own RFC 6902 handling (nfs/amf/src/main.cpp).
    server.add_route(
        "PATCH",
        std::string(kAfImsPpApiRoot) + "/pp/{ppId}",
        [&af_ims_pp](const sbi_core::http2::Request& req) {
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Invalid JSON: ") + e.what(),
                                                         "INVALID_MSG_FORMAT");
            }
            // The YAML types the body as an array of PatchItem with minItems 1.
            if (!patch_doc.is_array() || patch_doc.empty()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "JSON Patch body must be a non-empty array",
                    "MANDATORY_IE_INCORRECT",
                    // RFC 6901: "" is the whole body, the IE that is not a non-empty array.
                    {sbi_core::invalid_body_ie(json::json_pointer(""), "not a non-empty array")});
            }
            for (const auto& entry : patch_doc) {
                try {
                    (void)entry.get<sbi_gen::PatchItem>();
                } catch (const std::exception& e) {
                    return sbi_core::http2::problem_response(400,
                                                             "Bad Request",
                                                             std::string("Invalid PatchItem: ") +
                                                                 e.what(),
                                                             "INVALID_MSG_FORMAT");
                }
            }
            std::optional<json> patched;
            try {
                // Flat collection -- this service's paths carry no {afId} segment, so the
                // store scope is empty, matching how the GET/PUT/DELETE routes above address it.
                patched = af_ims_pp.json_patch("", req.path_params.at("ppId"), patch_doc);
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Invalid JSON Patch: ") +
                                                             e.what(),
                                                         "INVALID_MSG_FORMAT");
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfImsPpApiRoot) + "/pp/{ppId}",
        [&af_ims_pp](const sbi_core::http2::Request& req) {
            if (!af_ims_pp.remove("", req.path_params.at("ppId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS parameter provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_ImsSessionManagement -- /3gpp-ims-sm/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfImsSmApiRoot) + "/ims-sessions",
                     [&af_ims_sm](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ims_sm.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfImsSmApiRoot) + "/ims-sessions",
        [&af_ims_sm](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsSession>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_ims_sm.create("", j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAfImsSmApiRoot) + "/ims-sessions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfImsSmApiRoot) + "/ims-sessions/{sessionId}",
                     [&af_ims_sm](const sbi_core::http2::Request& req) {
                         auto doc = af_ims_sm.get("", req.path_params.at("sessionId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such IMS session", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route("PUT",
                     std::string(kAfImsSmApiRoot) + "/ims-sessions/{sessionId}",
                     [&af_ims_sm](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::ImsSession>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         if (!af_ims_sm.put("", req.path_params.at("sessionId"), j)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such IMS session", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, j.dump());
                     });
    // IMS session: TS 29.522 declares this PATCH as application/json-patch+json -- RFC 6902, an
    // ordered array of operations -- not the merge-patch every other service in this batch uses.
    // Applying a merge to a JSON Patch array would silently store the array itself as the
    // document. Same idiom as the AMF's own RFC 6902 handling (nfs/amf/src/main.cpp).
    server.add_route(
        "PATCH",
        std::string(kAfImsSmApiRoot) + "/ims-sessions/{sessionId}",
        [&af_ims_sm](const sbi_core::http2::Request& req) {
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Invalid JSON: ") + e.what(),
                                                         "INVALID_MSG_FORMAT");
            }
            // The YAML types the body as an array of PatchItem with minItems 1.
            if (!patch_doc.is_array() || patch_doc.empty()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "JSON Patch body must be a non-empty array",
                    "MANDATORY_IE_INCORRECT",
                    // RFC 6901: "" is the whole body, the IE that is not a non-empty array.
                    {sbi_core::invalid_body_ie(json::json_pointer(""), "not a non-empty array")});
            }
            for (const auto& entry : patch_doc) {
                try {
                    (void)entry.get<sbi_gen::PatchItem>();
                } catch (const std::exception& e) {
                    return sbi_core::http2::problem_response(400,
                                                             "Bad Request",
                                                             std::string("Invalid PatchItem: ") +
                                                                 e.what(),
                                                             "INVALID_MSG_FORMAT");
                }
            }
            std::optional<json> patched;
            try {
                // Flat collection -- this service's paths carry no {afId} segment, so the
                // store scope is empty, matching how the GET/PUT/DELETE routes above address it.
                patched = af_ims_sm.json_patch("", req.path_params.at("sessionId"), patch_doc);
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Invalid JSON Patch: ") +
                                                             e.what(),
                                                         "INVALID_MSG_FORMAT");
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS session", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("DELETE",
                     std::string(kAfImsSmApiRoot) + "/ims-sessions/{sessionId}",
                     [&af_ims_sm](const sbi_core::http2::Request& req) {
                         if (!af_ims_sm.remove("", req.path_params.at("sessionId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such IMS session", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_MBSGroupMsgDelivery -- /3gpp-mbs-group-msg/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfMbsGroupMsgApiRoot) + "/deliveries",
                     [&af_mbs_group_msg](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_mbs_group_msg.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfMbsGroupMsgApiRoot) + "/deliveries",
                     [&af_mbs_group_msg](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::MbsGroupMsgDel>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created = af_mbs_group_msg.create("", j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace(
                             "location", std::string(kAfMbsGroupMsgApiRoot) + "/deliveries/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfMbsGroupMsgApiRoot) + "/deliveries/{delRef}",
        [&af_mbs_group_msg](const sbi_core::http2::Request& req) {
            auto doc = af_mbs_group_msg.get("", req.path_params.at("delRef"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MBS group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfMbsGroupMsgApiRoot) + "/deliveries/{delRef}",
        [&af_mbs_group_msg](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::MbsGroupMsgDelPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_mbs_group_msg.merge_patch(
                "", req.path_params.at("delRef"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MBS group message delivery", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfMbsGroupMsgApiRoot) + "/deliveries/{delRef}",
        [&af_mbs_group_msg](const sbi_core::http2::Request& req) {
            if (!af_mbs_group_msg.remove("", req.path_params.at("delRef"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MBS group message delivery", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_MSEventExposure -- /3gpp-ms-event-exposure/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfMsEventApiRoot) + "/subscriptions",
                     [&af_ms_event](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_ms_event.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfMsEventApiRoot) + "/subscriptions",
        [&af_ms_event](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AfEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_ms_event.create("", j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfMsEventApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfMsEventApiRoot) + "/subscriptions/{subscriptionId}",
        [&af_ms_event](const sbi_core::http2::Request& req) {
            auto doc = af_ms_event.get("", req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MS event subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfMsEventApiRoot) + "/subscriptions/{subscriptionId}",
        [&af_ms_event](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AfEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_ms_event.put("", req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MS event subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfMsEventApiRoot) + "/subscriptions/{subscriptionId}",
        [&af_ms_event](const sbi_core::http2::Request& req) {
            if (!af_ms_event.remove("", req.path_params.at("subscriptionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such MS event subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_MemberUESelectionAssistance -- /3gpp-musa/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfMusaApiRoot) + "/{afId}/subscriptions",
                     [&af_musa](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_musa.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfMusaApiRoot) + "/{afId}/subscriptions",
        [&af_musa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::MemUeSelectAssistSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_musa.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfMusaApiRoot) + "/" + req.path_params.at("afId") +
                                     "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfMusaApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_musa](const sbi_core::http2::Request& req) {
            auto doc =
                af_musa.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such member UE selection subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfMusaApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_musa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::MemUeSelectAssistSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_musa.put(req.path_params.at("afId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such member UE selection subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfMusaApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_musa](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::MemUeSelectAssistSubscPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_musa.merge_patch(req.path_params.at("afId"),
                                               req.path_params.at("subscriptionId"),
                                               json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such member UE selection subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfMusaApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_musa](const sbi_core::http2::Request& req) {
            if (!af_musa.remove(req.path_params.at("afId"), req.path_params.at("subscriptionId"))) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such member UE selection subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_PDTQPolicyNegotiation -- /3gpp-pdtq-policy-negotiation/v1, root and method set read
    // from the YAML (ADR-0326).
    server.add_route("GET",
                     std::string(kAfPdtqApiRoot) + "/{afId}/subscriptions",
                     [&af_pdtq](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_pdtq.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfPdtqApiRoot) + "/{afId}/subscriptions",
        [&af_pdtq](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::Pdtq>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_pdtq.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfPdtqApiRoot) + "/" + req.path_params.at("afId") +
                                     "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfPdtqApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_pdtq](const sbi_core::http2::Request& req) {
            auto doc =
                af_pdtq.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PDTQ policy negotiation", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfPdtqApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_pdtq](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::PdtqPatch>(req, err).has_value()) {
                return err;
            }
            auto patched = af_pdtq.merge_patch(req.path_params.at("afId"),
                                               req.path_params.at("subscriptionId"),
                                               json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PDTQ policy negotiation", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfPdtqApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_pdtq](const sbi_core::http2::Request& req) {
            if (!af_pdtq.remove(req.path_params.at("afId"), req.path_params.at("subscriptionId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PDTQ policy negotiation", "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    // TS29522_RSLPPIParametersProvisioning -- /3gpp-rslppi-pp/v1, root and method set read from the
    // YAML (ADR-0326).
    server.add_route("GET",
                     std::string(kAfRslppiPpApiRoot) + "/pp",
                     [&af_rslppi_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_rslppi_pp.list("")) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfRslppiPpApiRoot) + "/pp",
        [&af_rslppi_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::RslppiPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_rslppi_pp.create("", j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAfRslppiPpApiRoot) + "/pp/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfRslppiPpApiRoot) + "/pp/{ppId}",
                     [&af_rslppi_pp](const sbi_core::http2::Request& req) {
                         auto doc = af_rslppi_pp.get("", req.path_params.at("ppId"));
                         if (!doc.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such RSLPPI provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, doc->dump());
                     });
    server.add_route("PUT",
                     std::string(kAfRslppiPpApiRoot) + "/pp/{ppId}",
                     [&af_rslppi_pp](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::RslppiPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         if (!af_rslppi_pp.put("", req.path_params.at("ppId"), j)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such RSLPPI provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, j.dump());
                     });
    server.add_route("PATCH",
                     std::string(kAfRslppiPpApiRoot) + "/pp/{ppId}",
                     [&af_rslppi_pp](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         if (!sbi_core::http2::parse_json_body<sbi_gen::RslppiPpDataPatch>(req, err)
                                  .has_value()) {
                             return err;
                         }
                         auto patched = af_rslppi_pp.merge_patch(
                             "", req.path_params.at("ppId"), json::parse(req.body));
                         if (!patched.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such RSLPPI provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, patched->dump());
                     });
    server.add_route("DELETE",
                     std::string(kAfRslppiPpApiRoot) + "/pp/{ppId}",
                     [&af_rslppi_pp](const sbi_core::http2::Request& req) {
                         if (!af_rslppi_pp.remove("", req.path_params.at("ppId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such RSLPPI provisioning", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_VFLInference -- /3gpp-vfl-inference/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions",
                     [&af_vfl_infer](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_vfl_infer.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions",
        [&af_vfl_infer](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflInferSub_VFLInference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_vfl_infer.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfVflInferApiRoot) + "/" +
                                     req.path_params.at("afId") + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_vfl_infer](const sbi_core::http2::Request& req) {
            auto doc =
                af_vfl_infer.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL inference subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_vfl_infer](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflInferSub_VFLInference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_vfl_infer.put(
                    req.path_params.at("afId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL inference subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_vfl_infer](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::VflInferSubPatch_VFLInference>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_vfl_infer.merge_patch(req.path_params.at("afId"),
                                                    req.path_params.at("subscriptionId"),
                                                    json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL inference subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route("DELETE",
                     std::string(kAfVflInferApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_vfl_infer](const sbi_core::http2::Request& req) {
                         if (!af_vfl_infer.remove(req.path_params.at("afId"),
                                                  req.path_params.at("subscriptionId"))) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such VFL inference subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });
    // TS29522_VFLTraining -- /3gpp-vfl-training/v1, root and method set read from the YAML
    // (ADR-0326).
    server.add_route("GET",
                     std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions",
                     [&af_vfl_train](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& doc : af_vfl_train.list(req.path_params.at("afId"))) {
                             out.push_back(doc);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions",
        [&af_vfl_train](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflTrainingSubs_VFLTraining>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created =
                af_vfl_train.create(req.path_params.at("afId"), j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfVflTrainApiRoot) + "/" +
                                     req.path_params.at("afId") + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions/{subId}",
        [&af_vfl_train](const sbi_core::http2::Request& req) {
            auto doc = af_vfl_train.get(req.path_params.at("afId"), req.path_params.at("subId"));
            if (!doc.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL training subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, doc->dump());
        });
    server.add_route(
        "PUT",
        std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions/{subId}",
        [&af_vfl_train](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflTrainingSubs_VFLTraining>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_vfl_train.put(req.path_params.at("afId"), req.path_params.at("subId"), j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL training subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });
    server.add_route(
        "PATCH",
        std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions/{subId}",
        [&af_vfl_train](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::VflTrainingSubsPatch_VFLTraining>(req,
                                                                                             err)
                     .has_value()) {
                return err;
            }
            auto patched = af_vfl_train.merge_patch(
                req.path_params.at("afId"), req.path_params.at("subId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL training subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });
    server.add_route(
        "DELETE",
        std::string(kAfVflTrainApiRoot) + "/{afId}/subscriptions/{subId}",
        [&af_vfl_train](const sbi_core::http2::Request& req) {
            if (!af_vfl_train.remove(req.path_params.at("afId"), req.path_params.at("subId"))) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such VFL training subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0325: FetchAnalyticsInfo. Present in TS29522_AnalyticsExposure and missed when the
    // service was added in ADR-0324 -- the method sets were read per path, but only for the two
    // paths the six-operation shape expects, so a third path went unseen.
    //
    // The request is parsed against the real AnalyticsRequest. The response is 501: AnalyticsData
    // has to come from NWDAF, which is Phase 5 and not built. Synthesising a plausible-looking
    // analytics payload here would be the one failure mode this project cannot afford.
    // ADR-0937: from the NWDAF.
    server.add_route("POST",
                     std::string(kAfAnalyticsApiRoot) + "/{afId}/fetch",
                     [&analytics_exposure](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::AnalyticsRequest>(req, err);
                         return body ? analytics_exposure.fetch(req.token_sub, json(*body)) : err;
                     });

    server.add_route("GET",
                     std::string(kAfAnalyticsApiRoot) + "/{afId}/subscriptions",
                     [&af_analytics](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_analytics.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfAnalyticsApiRoot) + "/{afId}/subscriptions",
                     [&analytics_exposure](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::AnalyticsExposureSubsc>(req,
                                                                                               err);
                         return body ? analytics_exposure.create(
                                           req.path_params.at("afId"), req.token_sub, json(*body))
                                     : err;
                     });

    server.add_route(
        "GET",
        std::string(kAfAnalyticsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_analytics](const sbi_core::http2::Request& req) {
            auto d =
                af_analytics.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such analytics exposure subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfAnalyticsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&analytics_exposure](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AnalyticsExposureSubsc>(req, err);
            return body ? analytics_exposure.replace(req.path_params.at("afId"),
                                                     req.path_params.at("subscriptionId"),
                                                     json(*body))
                        : err;
        });

    server.add_route("DELETE",
                     std::string(kAfAnalyticsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&analytics_exposure](const sbi_core::http2::Request& req) {
                         return analytics_exposure.remove(req.path_params.at("afId"),
                                                          req.path_params.at("subscriptionId"));
                     });

    server.add_route(
        "POST",
        "/nnef-callback/v1/analytics-notify/{afId}/{subscriptionId}",
        [&analytics_exposure](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto as_array = req; // an NWDAF before v0.6.0 sends one without the array
            if (const auto sent = json::parse(req.body, nullptr, false); sent.is_object()) {
                as_array.body = json::array({sent}).dump();
            }
            const auto body = sbi_core::http2::parse_json_body<
                std::vector<sbi_gen::NnwdafEventsSubscriptionNotification>>(as_array, err);
            return body ? analytics_exposure.notified(req.path_params.at("afId"),
                                                      req.path_params.at("subscriptionId"),
                                                      json(*body))
                        : err;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // Registered BEFORE the item routes below on purpose: sbi_core's matcher is
    // first-registered-wins with no preference for a literal segment over a parameter one
    // (libs/sbi-core/src/http2_server.cpp), so "/configurations/retrieve" and
    // "/configurations/{configId}" are decided by registration order alone (ADR-0325).
    server.add_route("POST",
                     std::string(kAfAstiApiRoot) + "/{afId}/configurations/retrieve",
                     [&time_distribution](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::StatusRequestData_ASTI>(req,
                                                                                               err);
                         return body ? time_distribution.status(json(*body)) : err;
                     });

    server.add_route("GET",
                     std::string(kAfAstiApiRoot) + "/{afId}/configurations",
                     [&af_asti](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_asti.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfAstiApiRoot) + "/{afId}/configurations",
        [&af_asti, &time_distribution](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AccessTimeDistributionData_ASTI>(req,
                                                                                           err);
            if (!body.has_value()) {
                return err;
            }
            const auto& af_id = req.path_params.at("afId");
            const json wanted = *body;
            const auto id = af_asti.create(af_id, wanted, req.token_sub);
            return id ? time_distribution.create(af_id, *id, wanted)
                      : nef_store_refused(req, id.error());
        });

    server.add_route("GET",
                     std::string(kAfAstiApiRoot) + "/{afId}/configurations/{configurationId}",
                     [&af_asti](const sbi_core::http2::Request& req) {
                         auto d = af_asti.get(req.path_params.at("afId"),
                                              req.path_params.at("configurationId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such ASTI configuration", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfAstiApiRoot) + "/{afId}/configurations/{configurationId}",
        [&time_distribution](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AccessTimeDistributionData_ASTI>(req,
                                                                                           err);
            return body ? time_distribution.replace(req.path_params.at("afId"),
                                                    req.path_params.at("configurationId"),
                                                    json(*body))
                        : err;
        });

    server.add_route("DELETE",
                     std::string(kAfAstiApiRoot) + "/{afId}/configurations/{configurationId}",
                     [&time_distribution](const sbi_core::http2::Request& req) {
                         return time_distribution.remove(req.path_params.at("afId"),
                                                         req.path_params.at("configurationId"));
                     });

    server.add_route(
        "POST",
        "/nnef-callback/v1/asti-notify/{afId}/{configurationId}",
        [&time_distribution](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AstiConfigNotification_Ntsctsf_ASTI>(req,
                                                                                               err);
            return body ? time_distribution.notified(req.path_params.at("afId"),
                                                     req.path_params.at("configurationId"),
                                                     json(*body))
                        : err;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    server.add_route("GET",
                     std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions",
                     [&af_ims_event](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_ims_event.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    // ADR-0920: to the HSS or the IMS application servers, and their notifications to the AF.
    server.add_route(
        "POST",
        std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions",
        [&ims_events](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsEESubsc>(req, err);
            return body ? ims_events.create(req.path_params.at("afId"), req.token_sub, json(*body))
                        : err;
        });

    server.add_route(
        "GET",
        std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_ims_event](const sbi_core::http2::Request& req) {
            auto d =
                af_ims_event.get(req.path_params.at("afId"), req.path_params.at("subscriptionId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IMS event subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route("PUT",
                     std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&ims_events](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::ImsEESubsc>(req, err);
                         return body ? ims_events.replace(req.path_params.at("afId"),
                                                          req.path_params.at("subscriptionId"),
                                                          json(*body))
                                     : err;
                     });

    server.add_route("PATCH",
                     std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&ims_events](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::ImsEESubscPatch>(req, err);
                         return body ? ims_events.patch(req.path_params.at("afId"),
                                                        req.path_params.at("subscriptionId"),
                                                        json(*body))
                                     : err;
                     });

    server.add_route("DELETE",
                     std::string(kAfImsEventApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&ims_events](const sbi_core::http2::Request& req) {
                         return ims_events.remove(req.path_params.at("afId"),
                                                  req.path_params.at("subscriptionId"));
                     });

    server.add_route(
        "POST",
        "/nnef-callback/v1/ims-event-notify/{afId}/{subscriptionId}",
        [&ims_events](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ImsEventsNotification>(req, err);
            return body ? ims_events.notified(req.path_params.at("afId"),
                                              req.path_params.at("subscriptionId"),
                                              json(*body))
                        : err;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // --- ADR-0323: the four `/pp` parameter-provisioning services (TS 29.522) ---
    //
    // CagInfoParamProvision, AddressingParamProvision, SliceParamProvision and
    // GroupParametersProvisioning -- 24 operations, one shape.
    //
    // Note the path difference from every AF service before them: these collections are a flat
    // `/pp`, with NO `{afId}` segment. So unlike TrafficInfluence/QoS/Monitoring, the spec does
    // not scope these resources per-AF at all, and this build does not invent a scoping the API
    // does not have -- they share one namespace, which is what the path says. An operator wanting
    // per-AF isolation here would need it in the spec first.
    //
    // Downstream: these provision parameters that belong in UDM's `Nudm_PP` (which this project
    // implements, ADR-0237) or UDR's provisioned-data. Wiring each to its correct destination is
    // per-service work -- CAG info, static IP addressing, slice parameters and group data land in
    // different places -- and is NOT done here. They are accepted, validated against their real
    // generated DTOs, and stored. The APIs are real; nothing downstream applies them yet.

    server.add_route("GET",
                     std::string(kAfCagPpApiRoot) + "/pp",
                     [&af_cag_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_cag_pp.list(kPpNamespace)) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfCagPpApiRoot) + "/pp",
        [&af_cag_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::CagInfoPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_cag_pp.create(kPpNamespace, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAfCagPpApiRoot) + "/pp/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfCagPpApiRoot) + "/pp/{ppId}",
                     [&af_cag_pp](const sbi_core::http2::Request& req) {
                         auto d = af_cag_pp.get(kPpNamespace, req.path_params.at("ppId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such CAG info provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route("PUT",
                     std::string(kAfCagPpApiRoot) + "/pp/{ppId}",
                     [&af_cag_pp](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::CagInfoPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         if (!af_cag_pp.put(kPpNamespace, req.path_params.at("ppId"), j)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such CAG info provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route(
        "PATCH",
        std::string(kAfCagPpApiRoot) + "/pp/{ppId}",
        [&af_cag_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::CagInfoPpDataPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_cag_pp.merge_patch(
                kPpNamespace, req.path_params.at("ppId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such CAG info provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route("DELETE",
                     std::string(kAfCagPpApiRoot) + "/pp/{ppId}",
                     [&af_cag_pp](const sbi_core::http2::Request& req) {
                         if (!af_cag_pp.remove(kPpNamespace, req.path_params.at("ppId"))) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such CAG info provisioning", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kAfAddrPpApiRoot) + "/pp",
                     [&af_addr_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_addr_pp.list(kPpNamespace)) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfAddrPpApiRoot) + "/pp",
        [&af_addr_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AddrPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_addr_pp.create(kPpNamespace, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAfAddrPpApiRoot) + "/pp/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfAddrPpApiRoot) + "/pp/{ppId}",
        [&af_addr_pp](const sbi_core::http2::Request& req) {
            auto d = af_addr_pp.get(kPpNamespace, req.path_params.at("ppId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such addressing parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfAddrPpApiRoot) + "/pp/{ppId}",
        [&af_addr_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AddrPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_addr_pp.put(kPpNamespace, req.path_params.at("ppId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such addressing parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfAddrPpApiRoot) + "/pp/{ppId}",
        [&af_addr_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::AddrPpDataPatch>(req, err).has_value()) {
                return err;
            }
            auto patched = af_addr_pp.merge_patch(
                kPpNamespace, req.path_params.at("ppId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such addressing parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfAddrPpApiRoot) + "/pp/{ppId}",
        [&af_addr_pp](const sbi_core::http2::Request& req) {
            if (!af_addr_pp.remove(kPpNamespace, req.path_params.at("ppId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such addressing parameter provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfSlicePpApiRoot) + "/pp",
                     [&af_slice_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_slice_pp.list(kPpNamespace)) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfSlicePpApiRoot) + "/pp",
        [&af_slice_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SlicePpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = af_slice_pp.create(kPpNamespace, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAfSlicePpApiRoot) + "/pp/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfSlicePpApiRoot) + "/pp/{ppId}",
        [&af_slice_pp](const sbi_core::http2::Request& req) {
            auto d = af_slice_pp.get(kPpNamespace, req.path_params.at("ppId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such slice parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfSlicePpApiRoot) + "/pp/{ppId}",
        [&af_slice_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SlicePpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_slice_pp.put(kPpNamespace, req.path_params.at("ppId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such slice parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfSlicePpApiRoot) + "/pp/{ppId}",
        [&af_slice_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::SlicePpDataPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_slice_pp.merge_patch(
                kPpNamespace, req.path_params.at("ppId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such slice parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfSlicePpApiRoot) + "/pp/{ppId}",
        [&af_slice_pp](const sbi_core::http2::Request& req) {
            if (!af_slice_pp.remove(kPpNamespace, req.path_params.at("ppId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such slice parameter provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfGroupPpApiRoot) + "/pp",
                     [&af_group_pp](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_group_pp.list(kPpNamespace)) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfGroupPpApiRoot) + "/pp",
                     [&af_group_pp](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::GrpPpData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         json j = *body;
                         const auto id_created = af_group_pp.create(kPpNamespace, j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kAfGroupPpApiRoot) + "/pp/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfGroupPpApiRoot) + "/pp/{ppId}",
        [&af_group_pp](const sbi_core::http2::Request& req) {
            auto d = af_group_pp.get(kPpNamespace, req.path_params.at("ppId"));
            if (!d.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such group parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, d->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfGroupPpApiRoot) + "/pp/{ppId}",
        [&af_group_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::GrpPpData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_group_pp.put(kPpNamespace, req.path_params.at("ppId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such group parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfGroupPpApiRoot) + "/pp/{ppId}",
        [&af_group_pp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::GrpPpDataPatch>(req, err).has_value()) {
                return err;
            }
            auto patched = af_group_pp.merge_patch(
                kPpNamespace, req.path_params.at("ppId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such group parameter provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfGroupPpApiRoot) + "/pp/{ppId}",
        [&af_group_pp](const sbi_core::http2::Request& req) {
            if (!af_group_pp.remove(kPpNamespace, req.path_params.at("ppId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such group parameter provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- ADR-0322: three more AF-facing provisioning services (TS 29.522) ---
    //
    // IPTVConfiguration, LpiParameterProvision and ACSParameterProvision. All three are per-AF
    // provisioned documents with identical lifecycles, which is why they share one store class
    // rather than getting three near-identical ones.
    //
    // Only IPTV has a downstream: `application-data/iptvConfigData` is a real UDR resource this
    // project already serves, so IPTV configurations are provisioned there. LPI (Local Positioning
    // Information) and ACS (Auto-Configuration Server) parameters have NO UDR counterpart in this
    // project's data model -- they are accepted and stored at NEF, and nothing downstream applies
    // them. That is disclosed rather than dressed up: the API is real and conformant, the effect
    // is not there yet.

    server.add_route("GET",
                     std::string(kAfIptvApiRoot) + "/{afId}/configurations",
                     [&af_iptv_configs](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d : af_iptv_configs.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfIptvApiRoot) + "/{afId}/configurations",
        [&af_iptv_configs, &udr_client, udr_base_url, this_unused = 0](
            const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::IptvConfigData_IPTVConfiguration>(
                req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            json j = *body;
            const auto id_created = af_iptv_configs.create(af_id, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            // ADR-0322: IPTV configurations have a real UDR home
            // (application-data/iptvConfigData), so they are provisioned there rather than kept
            // only at NEF. The other two services in this batch have no UDR counterpart -- see
            // their own comments.
            {
                sbi_core::http2::ClientRequest udr_req;
                udr_req.method = "PUT";
                udr_req.url = udr_base_url + "/nudr-dr/v2/application-data/iptvConfigData/" +
                              sbi_core::uri::encode_path_segment(af_id + "-" + id);
                udr_req.headers.emplace("content-type", "application/json");
                udr_req.body = j.dump();
                if (auto r = udr_client.send(udr_req); !r.has_value() || r->status >= 300) {
                    spdlog::warn(
                        "nef: IPTV configuration for {}/{} did not reach UDR -- stored at NEF, "
                        "but nothing in the core will apply it",
                        af_id,
                        id);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace(
                "location", std::string(kAfIptvApiRoot) + "/" + af_id + "/configurations/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfIptvApiRoot) + "/{afId}/configurations/{configurationId}",
                     [&af_iptv_configs](const sbi_core::http2::Request& req) {
                         auto d = af_iptv_configs.get(req.path_params.at("afId"),
                                                      req.path_params.at("configurationId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such IPTV configuration", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfIptvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_iptv_configs, &udr_client, udr_base_url, this_unused = 0](
            const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::IptvConfigData_IPTVConfiguration>(
                req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            const auto id = req.path_params.at("configurationId");
            json j = *body;
            if (!af_iptv_configs.put(af_id, id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IPTV configuration", std::nullopt);
            }
            // ADR-0322: IPTV configurations have a real UDR home
            // (application-data/iptvConfigData), so they are provisioned there rather than kept
            // only at NEF. The other two services in this batch have no UDR counterpart -- see
            // their own comments.
            {
                sbi_core::http2::ClientRequest udr_req;
                udr_req.method = "PUT";
                udr_req.url = udr_base_url + "/nudr-dr/v2/application-data/iptvConfigData/" +
                              sbi_core::uri::encode_path_segment(af_id + "-" + id);
                udr_req.headers.emplace("content-type", "application/json");
                udr_req.body = j.dump();
                if (auto r = udr_client.send(udr_req); !r.has_value() || r->status >= 300) {
                    spdlog::warn(
                        "nef: IPTV configuration for {}/{} did not reach UDR -- stored at NEF, "
                        "but nothing in the core will apply it",
                        af_id,
                        id);
                }
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfIptvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_iptv_configs](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::IptvConfigDataPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_iptv_configs.merge_patch(req.path_params.at("afId"),
                                                       req.path_params.at("configurationId"),
                                                       json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IPTV configuration", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfIptvApiRoot) + "/{afId}/configurations/{configurationId}",
        [&af_iptv_configs, &udr_client, udr_base_url, this_unused = 0](
            const sbi_core::http2::Request& req) {
            (void)this_unused;
            const auto af_id = req.path_params.at("afId");
            const auto id = req.path_params.at("configurationId");
            if (!af_iptv_configs.remove(af_id, id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such IPTV configuration", std::nullopt);
            }
            {
                sbi_core::http2::ClientRequest del;
                del.method = "DELETE";
                del.url = udr_base_url + "/nudr-dr/v2/application-data/iptvConfigData/" +
                          sbi_core::uri::encode_path_segment(af_id + "-" + id);
                if (auto r = udr_client.send(del); !r.has_value() || r->status >= 300) {
                    spdlog::warn(
                        "nef: IPTV configuration for {}/{} may still be applied -- UDR delete "
                        "failed",
                        af_id,
                        id);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis",
                     [&af_lpi_provisionings](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d :
                              af_lpi_provisionings.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis",
        [&af_lpi_provisionings, this_unused = 0](const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::LpiParametersProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            json j = *body;
            const auto id_created = af_lpi_provisionings.create(af_id, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace(
                "location", std::string(kAfLpiApiRoot) + "/" + af_id + "/provisionedLpis/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis/{provisionedLpiId}",
                     [&af_lpi_provisionings](const sbi_core::http2::Request& req) {
                         auto d = af_lpi_provisionings.get(req.path_params.at("afId"),
                                                           req.path_params.at("provisionedLpiId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such LPI provisioning", std::nullopt);
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis/{provisionedLpiId}",
        [&af_lpi_provisionings, this_unused = 0](const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::LpiParametersProvision>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            const auto id = req.path_params.at("provisionedLpiId");
            json j = *body;
            if (!af_lpi_provisionings.put(af_id, id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such LPI provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis/{provisionedLpiId}",
        [&af_lpi_provisionings](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::LpiParametersProvisionPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_lpi_provisionings.merge_patch(req.path_params.at("afId"),
                                                            req.path_params.at("provisionedLpiId"),
                                                            json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such LPI provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route("DELETE",
                     std::string(kAfLpiApiRoot) + "/{afId}/provisionedLpis/{provisionedLpiId}",
                     [&af_lpi_provisionings, this_unused = 0](const sbi_core::http2::Request& req) {
                         (void)this_unused;
                         const auto af_id = req.path_params.at("afId");
                         const auto id = req.path_params.at("provisionedLpiId");
                         if (!af_lpi_provisionings.remove(af_id, id)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No such LPI provisioning", std::nullopt);
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kAfAcsApiRoot) + "/{afId}/subscriptions",
                     [&af_acs_subscriptions](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& d :
                              af_acs_subscriptions.list(req.path_params.at("afId"))) {
                             out.push_back(d);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfAcsApiRoot) + "/{afId}/subscriptions",
        [&af_acs_subscriptions, this_unused = 0](const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AcsConfigurationData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            json j = *body;
            const auto id_created = af_acs_subscriptions.create(af_id, j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfAcsApiRoot) + "/" + af_id + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfAcsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_acs_subscriptions](const sbi_core::http2::Request& req) {
                         auto d = af_acs_subscriptions.get(req.path_params.at("afId"),
                                                           req.path_params.at("subscriptionId"));
                         if (!d.has_value()) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such ACS configuration",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, d->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfAcsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_acs_subscriptions, this_unused = 0](const sbi_core::http2::Request& req) {
            (void)this_unused;
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AcsConfigurationData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            const auto id = req.path_params.at("subscriptionId");
            json j = *body;
            if (!af_acs_subscriptions.put(af_id, id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ACS configuration", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfAcsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_acs_subscriptions](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::AcsConfigurationDataPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_acs_subscriptions.merge_patch(req.path_params.at("afId"),
                                                            req.path_params.at("subscriptionId"),
                                                            json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such ACS configuration", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route("DELETE",
                     std::string(kAfAcsApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_acs_subscriptions, this_unused = 0](const sbi_core::http2::Request& req) {
                         (void)this_unused;
                         const auto af_id = req.path_params.at("afId");
                         const auto id = req.path_params.at("subscriptionId");
                         if (!af_acs_subscriptions.remove(af_id, id)) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such ACS configuration",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- ADR-0321: TS 29.522 ServiceParameter, AF service-parameter provisioning ---
    //
    // Fifth of the 57, and a straightforward broker: an AF provisions service parameters that the
    // core network should apply to its traffic, and UDR's `application-data/serviceParamData` is
    // where the 5GC keeps them. Same principle as ADR-0302 -- parameters an AF provisions that
    // never reach UDR are parameters nothing applies.
    //
    // Real, disclosed field mapping. `ServiceParameterData` (AF-facing, TS 29.522) and
    // `ServiceParameterData_Application_Data` (UDR-facing, TS 29.519) share their identifying
    // fields, so the carried set is exactly the intersection and nothing is synthesised:
    // afServiceId, appId, dnn, snssai, externalGroupId, anyUeInd, gpsi, ueIpv4, ueIpv6, ueMac,
    // paramOverPc5, paramOverUu.
    //
    // NOT carried: `notificationDestination`/`requestTestNotification`/`websockNotifConfig` are
    // NEF-side subscription machinery, not service parameters, and have no UDR counterpart --
    // sending them would put NEF's own plumbing into the core network's data store.

    server.add_route("GET",
                     std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions",
                     [&af_service_param_subs](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& sub :
                              af_service_param_subs.list(req.path_params.at("afId"))) {
                             out.push_back(sub);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions",
        [&af_service_param_subs, &udr_client, udr_base_url](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ServiceParameterData_ServiceParameter>(
                    req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            json j = *body;
            const auto sub_id_created = af_service_param_subs.create(af_id, j, req.token_sub);
            if (!sub_id_created) {
                return nef_store_refused(req, sub_id_created.error());
            }
            const auto& sub_id = *sub_id_created;

            // Only the fields UDR's own schema shares are sent; see this block's header.
            json udr_body = json::object();
            for (const char* field : {"afServiceId",
                                      "appId",
                                      "dnn",
                                      "snssai",
                                      "externalGroupId",
                                      "anyUeInd",
                                      "gpsi",
                                      "ueIpv4",
                                      "ueIpv6",
                                      "ueMac",
                                      "paramOverPc5",
                                      "paramOverUu"}) {
                if (j.contains(field)) {
                    udr_body[field] = j[field];
                }
            }

            sbi_core::http2::ClientRequest udr_req;
            udr_req.method = "PUT";
            udr_req.url = udr_base_url + "/nudr-dr/v2/application-data/serviceParamData/" +
                          sbi_core::uri::encode_path_segment(af_id + "-" + sub_id);
            udr_req.headers.emplace("content-type", "application/json");
            udr_req.body = udr_body.dump();
            if (auto r = udr_client.send(udr_req); !r.has_value() || r->status >= 300) {
                spdlog::warn("nef: service parameters for {}/{} did not reach UDR (status={}) -- "
                             "the subscription exists at NEF but nothing will apply them",
                             af_id,
                             sub_id,
                             r.has_value() ? r->status : 0);
            } else {
                spdlog::info("nef: service parameters for {}/{} provisioned to UDR", af_id, sub_id);
            }

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfServiceParamApiRoot) + "/" + af_id +
                                     "/subscriptions/" + sub_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
                     [&af_service_param_subs](const sbi_core::http2::Request& req) {
                         auto sub = af_service_param_subs.get(req.path_params.at("afId"),
                                                              req.path_params.at("subscriptionId"));
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No such service parameter subscription",
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_service_param_subs, &udr_client, udr_base_url](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ServiceParameterData_ServiceParameter>(
                    req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            const auto sub_id = req.path_params.at("subscriptionId");
            json j = *body;
            if (!af_service_param_subs.put(af_id, sub_id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such service parameter subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            // Unlike the QoS and monitoring slices, replacing here IS re-provisioned to UDR: the
            // UDR resource is a plain PUT-replaceable document with the same shape, so there is no
            // second translation to get wrong.
            json udr_body = json::object();
            for (const char* field : {"afServiceId",
                                      "appId",
                                      "dnn",
                                      "snssai",
                                      "externalGroupId",
                                      "anyUeInd",
                                      "gpsi",
                                      "ueIpv4",
                                      "ueIpv6",
                                      "ueMac",
                                      "paramOverPc5",
                                      "paramOverUu"}) {
                if (j.contains(field)) {
                    udr_body[field] = j[field];
                }
            }
            sbi_core::http2::ClientRequest udr_req;
            udr_req.method = "PUT";
            udr_req.url = udr_base_url + "/nudr-dr/v2/application-data/serviceParamData/" +
                          sbi_core::uri::encode_path_segment(af_id + "-" + sub_id);
            udr_req.headers.emplace("content-type", "application/json");
            udr_req.body = udr_body.dump();
            if (auto r = udr_client.send(udr_req); !r.has_value() || r->status >= 300) {
                spdlog::warn(
                    "nef: replaced service parameters for {}/{} did not reach UDR", af_id, sub_id);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_service_param_subs](const sbi_core::http2::Request& req) {
            auto patched = af_service_param_subs.merge_patch(req.path_params.at("afId"),
                                                             req.path_params.at("subscriptionId"),
                                                             json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such service parameter subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfServiceParamApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_service_param_subs, &udr_client, udr_base_url](const sbi_core::http2::Request& req) {
            const auto af_id = req.path_params.at("afId");
            const auto sub_id = req.path_params.at("subscriptionId");
            if (!af_service_param_subs.remove(af_id, sub_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such service parameter subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            // Parameters must stop applying when the AF withdraws them.
            sbi_core::http2::ClientRequest del;
            del.method = "DELETE";
            del.url = udr_base_url + "/nudr-dr/v2/application-data/serviceParamData/" +
                      sbi_core::uri::encode_path_segment(af_id + "-" + sub_id);
            if (auto r = udr_client.send(del); !r.has_value() || r->status >= 300) {
                spdlog::warn("nef: service parameters for {}/{} may still be applied -- UDR "
                             "delete failed",
                             af_id,
                             sub_id);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- ADR-0319: TS 29.522 UEId, the AF-facing UE identifier API ---
    //
    // Fourth of the 57, and the file splits cleanly in two:
    //
    //   * `/retrieve` is ADR-1063: the BSF knows the phone at an address, and the UDM gives an
    //     identifier that is only for this AF.
    //   * TWO LOOKUPS (`/get-msisdn`, `/verify-msisdn`) ask "who is the UE at this
    //     IP address / does this MSISDN belong to them". Answering needs an IP-to-identity source
    //     -- a UPF session lookup or an H-NEF mapping database -- which this project does not
    //     have. `nnef-ueid/v1/fetch` (the NF-facing twin) already discloses exactly this and
    //     answers 204. These answer **404**, which the real YAML defines for both, rather
    //     than fabricating an identity or -- worse for `/verify-msisdn` -- returning
    //     `verifResult: false`, which would ASSERT that an MSISDN does not belong to a UE when the
    //     truth is that nothing here can tell.
    //
    //   * SIX PROVISIONING OPERATIONS manage `UeIdMappingInfo`, which is a ProSe/Ranging
    //     application-layer-id <-> GPSI pair. That is a DIFFERENT mapping from the one the lookups
    //     need -- checked rather than assumed, after an initial plan to have provisioning feed the
    //     lookups turned out to be based on a misreading of the schema. These are real,
    //     store-backed and complete.

    server.add_route(
        "POST",
        std::string(kAfUeIdApiRoot) + "/retrieve",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::UeIdReq_UEId>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!ue_identity_callers.contains(req.token_sub)) {
                return sbi_core::http2::problem_response(403,
                                                         "Forbidden",
                                                         "the caller is not in ue_identity_callers",
                                                         "REQUEST_NOT_AUTHORIZED");
            }
            return nef::af_specific_ue_id(influence, bsf_base_url, udm_base_url, json(*body));
        });

    server.add_route(
        "POST",
        std::string(kAfUeIdApiRoot) + "/get-msisdn",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::MsisdnReq>(req, err).has_value()) {
                return err;
            }
            return sbi_core::http2::problem_response(
                404,
                "No MSISDN available",
                "this deployment has no IP-to-identity source, so no MSISDN can be returned for "
                "the supplied address",
                std::nullopt);
        });

    server.add_route(
        "POST",
        std::string(kAfUeIdApiRoot) + "/verify-msisdn",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::MsisdnVerifReq>(req, err).has_value()) {
                return err;
            }
            // Deliberately NOT `verifResult: false`. That would tell the AF the MSISDN does not
            // belong to the UE, which is a claim; the truth is that nothing here can determine it,
            // and an AF acting on a false negative could deny a legitimate user.
            return sbi_core::http2::problem_response(
                404,
                "MSISDN cannot be verified",
                "this deployment has no IP-to-identity source, so the supplied MSISDN can be "
                "neither confirmed nor denied for the supplied address",
                std::nullopt);
        });

    server.add_route("GET",
                     std::string(kAfUeIdApiRoot) + "/{afId}/pp",
                     [&af_ueid_mappings](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& m : af_ueid_mappings.list(req.path_params.at("afId"))) {
                             out.push_back(m);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route("POST",
                     std::string(kAfUeIdApiRoot) + "/{afId}/pp",
                     [&af_ueid_mappings](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::UeIdMappingInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto af_id = req.path_params.at("afId");
                         json j = *body;
                         const auto id_created = af_ueid_mappings.create(af_id, j, req.token_sub);
                         if (!id_created) {
                             return nef_store_refused(req, id_created.error());
                         }
                         const auto& id = *id_created;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace(
                             "location", std::string(kAfUeIdApiRoot) + "/" + af_id + "/pp/" + id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kAfUeIdApiRoot) + "/{afId}/pp/{ppId}",
        [&af_ueid_mappings](const sbi_core::http2::Request& req) {
            auto m = af_ueid_mappings.get(req.path_params.at("afId"), req.path_params.at("ppId"));
            if (!m.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UE ID mapping provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, m->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfUeIdApiRoot) + "/{afId}/pp/{ppId}",
        [&af_ueid_mappings](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::UeIdMappingInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!af_ueid_mappings.put(req.path_params.at("afId"), req.path_params.at("ppId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UE ID mapping provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfUeIdApiRoot) + "/{afId}/pp/{ppId}",
        [&af_ueid_mappings](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::UeIdMappingInfoPatch>(req, err)
                     .has_value()) {
                return err;
            }
            auto patched = af_ueid_mappings.merge_patch(
                req.path_params.at("afId"), req.path_params.at("ppId"), json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UE ID mapping provisioning", std::nullopt);
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfUeIdApiRoot) + "/{afId}/pp/{ppId}",
        [&af_ueid_mappings](const sbi_core::http2::Request& req) {
            if (!af_ueid_mappings.remove(req.path_params.at("afId"), req.path_params.at("ppId"))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UE ID mapping provisioning", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- ADR-0318: QoS event delivery, completing what ADR-0315 wired only halfway ---
    //
    // ADR-0520 (TS 23.502 4.15.6.6 steps 7-8): the PCF calls the NEF's notifUri + "/terminate"
    // (TerminationInfo) and evSubsc.notifUri + "/notify" (EventsNotification), TS 29.514's
    // terminationRequest and eventNotification callbacks; the NEF tells the AF in TS 29.122's own
    // UserPlaneNotificationData, `transaction` naming the AF's resource (nef::af_reports_for for
    // the event mapping). The NEF does not delete the PCF's app-session on a termination request
    // (TS 29.514 4.2.5.3: the consumer "may"); the AF's subscription stays until the AF deletes it.
    const auto deliver_qos_reports =
        [&af_qos_subs, &notify_af, self_base_url](
            const std::string& af_id,
            const std::string& sub_id,
            const std::vector<sbi_gen::UserPlaneEventReport>& reports) {
            const auto subscription = af_qos_subs.get(af_id, sub_id);
            if (!subscription.has_value()) {
                // Tells PCF the callback is dead rather than absorbing events for a subscription
                // the AF has deleted.
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No such AsSessionWithQoS subscription",
                    "SUBSCRIPTION_NOT_FOUND"); // TS 29.500 table 5.2.7.2-1
            }
            sbi_core::http2::Response accepted;
            accepted.status = 204;
            const auto destination = subscription->value("notificationDestination", std::string{});
            if (destination.empty() || reports.empty()) {
                spdlog::warn("nef: QoS event for {}/{} not delivered ({})",
                             af_id,
                             sub_id,
                             destination.empty() ? "no notificationDestination"
                                                 : "no AF event to report");
                return accepted;
            }

            sbi_gen::UserPlaneNotificationData notification{};
            notification.transaction = self_base_url + std::string(kAfAsSessionWithQosApiRoot) +
                                       "/" + af_id + "/subscriptions/" + sub_id;
            notification.eventReports = reports;

            notify_af(af_id,
                      kAfAsSessionWithQosApiRoot,
                      destination,
                      json(notification).dump(),
                      "QoS event");
            return accepted;
        };
    server.add_route(
        "POST",
        "/nnef-callback/v1/qos-notify/{afId}/{subscriptionId}/notify",
        [deliver_qos_reports](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::EventsNotification_Npcf_PolicyAuthorization>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto plan = nef::af_reports_for(*body);
            for (const auto& event : plan.not_mapped) {
                spdlog::warn("nef: PCF event {} has no AF event in this build; not reported",
                             event);
            }
            return deliver_qos_reports(
                req.path_params.at("afId"), req.path_params.at("subscriptionId"), plan.reports);
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);
    server.add_route(
        "POST",
        "/nnef-callback/v1/qos-notify/{afId}/{subscriptionId}/terminate",
        [deliver_qos_reports](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TerminationInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            spdlog::info(
                "nef: PCF terminated app-session {} ({})", body->resUri, body->termCause.value);
            return deliver_qos_reports(req.path_params.at("afId"),
                                       req.path_params.at("subscriptionId"),
                                       {nef::session_termination_report()});
        },
        sbi_core::http2::RouteAuth::None);

    // --- ADR-0317: notification delivery, the piece every AF-facing service was missing ---
    //
    // ADR-0302, ADR-0315 and ADR-0316 each accepted `notificationDestination` and stored it, and
    // each disclosed the same gap: NEF delivered NOTHING. UDM and PCF dutifully call NEF's
    // callback URIs and the reports stopped there, so an AF that subscribed correctly was never
    // told anything. This closes it once for every service rather than per-service.
    //
    // Correlation is by URI: the callback NEF hands to UDM carries the AF id and subscription id
    // in its own path, and UDM calls back exactly that URI. Nothing to keep in sync.
    server.add_route(
        "POST",
        "/nnef-callback/v1/monitoring-notify/{afId}/{subscriptionId}",
        [&af_monitoring_subs,
         &notify_af,
         &consent,
         &end_monitoring,
         &influence_worker,
         self_base_url](const sbi_core::http2::Request& req) {
            // Deliberately NOT bearer-checked: the caller here is UDM over mTLS, and this URI is
            // one NEF generated and handed out itself. Requiring an OAuth2 token would mean UDM's
            // event-exposure path needing an NEF-scoped token it has no reason to hold.
            const auto af_id = req.path_params.at("afId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const auto subscription = af_monitoring_subs.get(af_id, sub_id);
            if (!subscription.has_value()) {
                // The AF deleted its subscription but UDM has not stopped reporting yet. 404 tells
                // UDM this callback is dead rather than silently accepting reports for nobody.
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            const auto destination = subscription->value("notificationDestination", std::string{});
            if (destination.empty()) {
                spdlog::warn("nef: monitoring report for {}/{} has nowhere to go -- the AF "
                             "subscription carries no notificationDestination",
                             af_id,
                             sub_id);
                sbi_core::http2::Response accepted;
                accepted.status = 204;
                return accepted;
            }

            // ADR-0527 (REVIEW-5ae0ef1 SPEC-06, TS 29.522 4.4.2): the Nudm_EE MonitoringReports
            // become TS 29.122 MonitoringEventReports (nef::af_monitoring_reports); `subscription`
            // names the AF's own resource.
            sbi_gen::MonitoringNotification notification{};
            notification.subscription = self_base_url + std::string(kAfMonitoringEventApiRoot) +
                                        "/" + af_id + "/subscriptions/" + sub_id;
            nef::AfMonitoringPlan plan;
            try {
                const auto body = json::parse(req.body);
                const auto wanted = subscription->get<sbi_gen::MonitoringEventSubscription>();
                // ADR-0901: PDU session events come from the SMF itself (N29).
                // ADR-1064: where a phone is comes from the AMF itself.
                plan = !body.is_object()              ? nef::af_monitoring_reports(body, wanted)
                       : body.contains("eventNotifs") ? nef::af_session_reports(body, wanted)
                                                      : nef::af_location_reports(body, wanted);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            for (const auto& t : plan.not_mapped) {
                spdlog::warn("nef: event {} has no AF monitoring report in this build", t);
            }
            sbi_core::http2::Response accepted;
            accepted.status = 204;
            const auto has_place = [](const sbi_gen::MonitoringEventReport& one) {
                return one.locationInfo.has_value();
            };
            if (consent.asked() && std::ranges::any_of(plan.reports, has_place)) { // ADR-1065
                // The phone that is followed at the UDM, whatever the AF has changed since.
                const auto followed = af_monitoring_subs.ee_subscription(af_id, sub_id);
                const auto gpsi =
                    followed.has_value()
                        ? followed->first
                        : af_target_to_gpsi(
                              subscription->get<sbi_gen::MonitoringEventSubscription>())
                              .value_or(std::string{});
                const auto caller = af_monitoring_subs.consumer(af_id, sub_id);
                const auto given = consent.to_location(gpsi, caller);
                if (given != true) {
                    std::erase_if(plan.reports, has_place);
                    spdlog::warn("nef: a place is not told to AF {}: {}",
                                 af_id,
                                 given.has_value() ? "the customer does not agree"
                                                   : "the UDM does not say whether the customer "
                                                     "agrees");
                }
                if (given == false) { // TS 29.522 4.4.2: the AF learns it, the UE is not followed
                    json revoked{{"ucPurpose", consent.purpose_of(caller)}};
                    if (gpsi.starts_with("msisdn-")) {
                        revoked["msisdn"] = gpsi.substr(7);
                    } else if (gpsi.starts_with("extid-")) {
                        revoked["externalId"] = gpsi.substr(6);
                    }
                    const auto to = subscription->value("revocationNotifUri", std::string{});
                    if (!influence_worker.try_post([&notify_af,
                                                    &end_monitoring,
                                                    followed,
                                                    af_id,
                                                    to,
                                                    told = json{{"subscriptionId", sub_id},
                                                                {"consentsRevoked", {revoked}}}] {
                            if (followed.has_value()) {
                                end_monitoring(followed->first, followed->second);
                            }
                            if (!to.empty()) {
                                notify_af(af_id,
                                          kAfMonitoringEventApiRoot,
                                          to,
                                          told.dump(),
                                          "consent taken back",
                                          /*has_result=*/false);
                            }
                        })) {
                        spdlog::warn("nef: too much to do, a phone is followed until its next "
                                     "report");
                    }
                }
            }
            if (plan.reports.empty()) {
                return accepted;
            }
            notification.monitoringEventReports = plan.reports;
            notify_af(af_id,
                      kAfMonitoringEventApiRoot,
                      destination,
                      json(notification).dump(),
                      "monitoring report");
            return accepted;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // --- ADR-0316: TS 29.122 MonitoringEvent, the AF-facing event-monitoring API ---
    //
    // Third of the 57. Brokers to UDM's Nudm_EE ee-subscriptions, which is what actually reports
    // reachability, loss-of-connectivity, location and roaming events. Two enums that overlap but
    // differ (see monitoring_type_to_ee_event) and two identifier spaces that differ (see
    // af_target_to_gpsi) sit between the AF's request and UDM's -- which is the substance of this
    // slice, not the CRUD around it.

    // ADR-0898: what the NSACF is asked for the AF's subscription `sub_id`.
    const auto slice_request = [&af_services, nef_instance_id, self_base_url](
                                   const std::string& af_id,
                                   const std::string& sub_id,
                                   const sbi_gen::MonitoringEventSubscription& subscription) {
        return nef::slice_status::at_nsacf(subscription,
                                           *af_services,
                                           nef_instance_id,
                                           self_base_url + "/nnef-callback/v1/slice-notify/" +
                                               sbi_core::uri::encode_path_segment(af_id) + "/" +
                                               sbi_core::uri::encode_path_segment(sub_id));
    };
    const auto monitoring_refused = [](const nef::InvalidAttribute& invalid) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            invalid.attribute.substr(1) + ": " + invalid.reason,
            invalid.missing ? "MANDATORY_IE_MISSING" : "OPTIONAL_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer(invalid.attribute), invalid.reason)});
    };
    const auto no_nsacf = [] {
        // TS 29.500 6.4.2.1.
        return sbi_core::http2::problem_response(
            502, "Bad Gateway", "the NSACF did not take the request", "INBOUND_SERVER_ERROR");
    };
    const auto monitor_slice = [&](const sbi_core::http2::Request& req,
                                   const sbi_gen::MonitoringEventSubscription& wanted) {
        const auto af_id = req.path_params.at("scsAsId");
        // The NSACF's answer: the ID of its subscription and the report, when asked for.
        const auto create = [&](const sbi_gen::SACEventSubscription& request)
            -> std::optional<sbi_gen::CreatedSACEventSubscription> {
            const auto resp = ask_nsacf("POST", "", json(request));
            if (!resp.has_value()) {
                return std::nullopt;
            }
            try {
                return json::parse(resp->body).get<sbi_gen::CreatedSACEventSubscription>();
            } catch (const json::exception& e) {
                spdlog::error("nef: unusable answer of the NSACF: {}", e.what());
                return std::nullopt;
            }
        };
        if (nef::slice_status::is_one_time(wanted)) {
            const auto request = slice_request(af_id, "one-time", wanted);
            if (!request.has_value()) {
                return monitoring_refused(request.error());
            }
            const auto created = create(*request);
            if (created.has_value()) {
                ask_nsacf("DELETE", sbi_core::uri::encode_path_segment(created->subscriptionId));
            }
            if (!created.has_value() || !created->report.has_value()) {
                return no_nsacf();
            }
            return sbi_core::http2::Response::json(
                200, json(nef::slice_status::af_report(*created->report, wanted)).dump());
        }
        json kept = wanted;
        confirm_expiry(kept, "/monitorExpireTime");
        const auto confirmed = kept.get<sbi_gen::MonitoringEventSubscription>();
        if (const auto valid = slice_request(af_id, "", confirmed); !valid.has_value()) {
            return monitoring_refused(valid.error());
        }
        const auto sub_id = af_monitoring_subs.create(af_id, kept, req.token_sub);
        if (!sub_id) {
            return nef_store_refused(req, sub_id.error());
        }
        const auto created = create(*slice_request(af_id, *sub_id, confirmed));
        if (!created.has_value()) {
            af_monitoring_subs.remove(af_id, *sub_id);
            return no_nsacf();
        }
        af_monitoring_subs.set_ee_subscription(
            af_id, *sub_id, kAtNsacf, sbi_core::uri::encode_path_segment(created->subscriptionId));
        if (created->report.has_value()) {
            kept["monitoringEventReport"] =
                nef::slice_status::af_report(*created->report, confirmed);
        }
        auto resp = sbi_core::http2::Response::json(201, kept.dump());
        resp.headers.emplace("location",
                             std::string(kAfMonitoringEventApiRoot) + "/" + af_id +
                                 "/subscriptions/" + *sub_id);
        return resp;
    };
    // ADR-0899, TS 29.122 4.4.2.2.3: the UEs in the area, summed over the AMFs that answer;
    // nothing when none does.
    const auto area_request =
        [nef_instance_id, self_base_url](const sbi_gen::MonitoringEventSubscription& subscription) {
            return nef::area_count::at_amf(
                subscription, nef_instance_id, self_base_url + "/nnef-callback/v1/area-notify");
        };
    const auto count_area = [&udr_client,
                             amf_base_urls](const sbi_gen::AmfCreateEventSubscription& request) {
        std::optional<std::int64_t> ues;
        for (const auto& amf : amf_base_urls) {
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = amf + "/namf-evts/v1/subscriptions";
            req.headers.emplace("content-type", "application/json");
            req.body = json(request).dump();
            const auto resp = udr_client.send(req);
            std::optional<std::int64_t> here;
            if (resp.has_value() && resp->status == 201) {
                try {
                    here = nef::area_count::count_of(
                        json::parse(resp->body).get<sbi_gen::AmfCreatedEventSubscription>());
                } catch (const json::exception& e) {
                    spdlog::error("nef: unusable answer of the AMF {}: {}", amf, e.what());
                }
            }
            if (here.has_value()) {
                ues = ues.value_or(0) + *here;
            } else {
                spdlog::warn("nef: the AMF {} gave no number of UEs in an area ({}); they are "
                             "missing in the sum",
                             amf,
                             resp ? std::to_string(resp->status) : resp.error());
            }
        }
        return ues;
    };
    const auto monitor_area = [&](const sbi_core::http2::Request& req,
                                  const sbi_gen::MonitoringEventSubscription& wanted) {
        const auto request = area_request(wanted);
        if (!request.has_value()) {
            return monitoring_refused(request.error());
        }
        const bool one_time = wanted.maximumNumberOfReports == 1;
        std::optional<sbi_gen::MonitoringEventReport> report;
        if (one_time || wanted.immediateRep.value_or(false)) {
            const auto ues = count_area(*request);
            if (!ues.has_value()) {
                return sbi_core::http2::problem_response(
                    502, "Bad Gateway", "no AMF counted the UEs", "INBOUND_SERVER_ERROR");
            }
            report = nef::area_count::af_report(*ues, wanted);
        }
        if (one_time) {
            return sbi_core::http2::Response::json(200, json(*report).dump());
        }
        const auto af_id = req.path_params.at("scsAsId");
        json kept = wanted;
        confirm_expiry(kept, "/monitorExpireTime");
        const auto sub_id = af_monitoring_subs.create(af_id, kept, req.token_sub);
        if (!sub_id) {
            return nef_store_refused(req, sub_id.error());
        }
        if (report.has_value()) {
            kept["monitoringEventReport"] = *report;
        }
        auto resp = sbi_core::http2::Response::json(201, kept.dump());
        resp.headers.emplace("location",
                             std::string(kAfMonitoringEventApiRoot) + "/" + af_id +
                                 "/subscriptions/" + *sub_id);
        return resp;
    };
    // The periodic reports: the NEF asks the AMFs again each time.
    std::jthread area_reporter([&, self_base_url](const std::stop_token& stop) {
        if (amf_base_urls.empty()) {
            return;
        }
        struct Schedule {
            std::chrono::steady_clock::time_point due;
            std::int64_t sent = 0;
        };
        std::map<std::string, Schedule> schedules;
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, stop, std::chrono::seconds(1), [] { return false; }) &&
               !stop.stop_requested()) {
            const auto subscriptions = af_monitoring_subs.all_of([](const json& subscription) {
                return subscription.value("monitoringType", "") ==
                       sbi_gen::MonitoringType::NUMBER_OF_UES_IN_AN_AREA;
            });
            std::map<std::string, Schedule> kept;
            for (const auto& [af_id, sub_id, document] : subscriptions) {
                if (stop.stop_requested()) {
                    return;
                }
                const auto wanted = document.get<sbi_gen::MonitoringEventSubscription>();
                const auto period = std::chrono::seconds(wanted.repPeriod.value_or(1));
                const auto now = std::chrono::steady_clock::now();
                const auto id = af_id + "/" + sub_id;
                const auto known = schedules.find(id);
                auto schedule = known != schedules.end() ? known->second : Schedule{now + period};
                if (now >= schedule.due) {
                    schedule.due = now + period;
                    const auto request = area_request(wanted);
                    const auto ues = request.has_value() ? count_area(*request) : std::nullopt;
                    if (ues.has_value()) {
                        sbi_gen::MonitoringNotification notification{};
                        notification.subscription = self_base_url +
                                                    std::string(kAfMonitoringEventApiRoot) + "/" +
                                                    af_id + "/subscriptions/" + sub_id;
                        notification.monitoringEventReports =
                            std::vector{nef::area_count::af_report(*ues, wanted)};
                        notify_af(af_id,
                                  kAfMonitoringEventApiRoot,
                                  wanted.notificationDestination,
                                  json(notification).dump(),
                                  "UEs in an area");
                        ++schedule.sent;
                    }
                }
                if (wanted.maximumNumberOfReports.has_value() &&
                    schedule.sent >= *wanted.maximumNumberOfReports) {
                    af_monitoring_subs.remove(af_id, sub_id);
                } else {
                    kept.emplace(id, schedule);
                }
            }
            schedules = std::move(kept);
        }
    });
    // A changed subscription (PUT, PATCH), before the NEF keeps it. The refusal, if any. What a
    // subscription monitors stays with the NF that monitors it.
    const auto change_monitoring =
        [&](const std::string& af_id,
            const std::string& sub_id,
            const json& changed) -> std::optional<sbi_core::http2::Response> {
        const auto before = af_monitoring_subs.get(af_id, sub_id);
        if (!before.has_value()) {
            return std::nullopt; // the caller's 404
        }
        const auto monitored_by = [](const sbi_gen::MonitoringEventSubscription& subscription) {
            return nef::slice_status::is_slice_status(subscription) ? "NSACF"
                   : nef::area_count::is_area_count(subscription)   ? "AMF"
                                                                    : "UDM";
        };
        const auto wanted = changed.get<sbi_gen::MonitoringEventSubscription>();
        const std::string at = monitored_by(wanted);
        if (at != monitored_by(before->get<sbi_gen::MonitoringEventSubscription>())) {
            return monitoring_refused({"/monitoringType", "cannot be changed to this one"});
        }
        if (at == "AMF") {
            const auto request = area_request(wanted);
            return request.has_value() ? std::nullopt
                                       : std::optional(monitoring_refused(request.error()));
        }
        const auto source = af_monitoring_subs.ee_subscription(af_id, sub_id);
        if (at != "NSACF" || !source.has_value()) {
            return std::nullopt;
        }
        const auto request = slice_request(af_id, sub_id, wanted);
        if (!request.has_value()) {
            return monitoring_refused(request.error());
        }
        if (!ask_nsacf("PUT", source->second, json(*request)).has_value()) {
            return no_nsacf();
        }
        return std::nullopt;
    };
    server.add_route(
        "POST",
        "/nnef-callback/v1/slice-notify/{afId}/{subscriptionId}",
        [&af_monitoring_subs, &notify_af, &influence_worker, &end_monitoring, self_base_url](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::SACEventReport>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("afId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const auto kept = af_monitoring_subs.get(af_id, sub_id);
            if (!kept.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            const auto subscription = kept->get<sbi_gen::MonitoringEventSubscription>();
            sbi_gen::MonitoringNotification notification{};
            notification.subscription = self_base_url + std::string(kAfMonitoringEventApiRoot) +
                                        "/" + af_id + "/subscriptions/" + sub_id;
            std::vector<sbi_gen::MonitoringEventReport> reports{
                nef::slice_status::af_report(body->report, subscription)};
            for (const auto& more :
                 body->additionReports.value_or(std::vector<sbi_gen::SACEventReportItem>{})) {
                reports.push_back(nef::slice_status::af_report(more, subscription));
            }
            notification.monitoringEventReports = std::move(reports);
            notify_af(af_id,
                      kAfMonitoringEventApiRoot,
                      subscription.notificationDestination,
                      json(notification).dump(),
                      "slice status report");
            // The last report ends the subscription. Later: the NSACF still waits for this answer.
            if (!body->report.eventState.active) {
                const auto source = af_monitoring_subs.ee_subscription(af_id, sub_id);
                af_monitoring_subs.remove(af_id, sub_id);
                if (source.has_value()) {
                    (void)influence_worker.try_post([&end_monitoring, source = *source] {
                        end_monitoring(source.first, source.second);
                    });
                }
            }
            sbi_core::http2::Response accepted;
            accepted.status = 204;
            return accepted;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    server.add_route("GET",
                     std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_monitoring_subs](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& sub :
                              af_monitoring_subs.list(req.path_params.at("scsAsId"))) {
                             out.push_back(sub);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions",
        [&af_monitoring_subs,
         &udr_client,
         &monitor_slice,
         &monitor_area,
         &end_monitoring,
         &consent,
         nsacf_base_url,
         amf_base_urls,
         udm_base_url,
         self_base_url,
         confirm_expiry](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::MonitoringEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }

            if (!nsacf_base_url.empty() && nef::slice_status::is_slice_status(*body)) {
                return monitor_slice(req, *body);
            }
            if (!amf_base_urls.empty() && nef::area_count::is_area_count(*body)) {
                return monitor_area(req, *body);
            }

            // A monitoring type with no Nudm_EE counterpart is refused rather than stored: a
            // subscription that can never report is worse than an explicit rejection.
            const auto ee_event = monitoring_type_to_ee_event(*body);
            if (!ee_event.has_value()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Unsupported monitoringType",
                    body->monitoringType.value + " has no Nudm_EE event counterpart in this build",
                    "UNSPECIFIED_MSG_FAILURE");
            }

            const auto af_id = req.path_params.at("scsAsId");
            json j = *body;
            if (consent.asked() && *ee_event == sbi_gen::EventType_Nudm_EE::LOCATION_REPORTING) {
                if (const auto refused = consent.refused_edge_server(req.token_sub, j)) {
                    return sbi_core::http2::problem_response(
                        refused->first,
                        refused->first == 403 ? "Forbidden" : "Bad Request",
                        "an edge server must take the news that a customer no longer agrees "
                        "(UserConsentRevocation, revocationNotifUri)",
                        refused->second);
                }
                if (const auto who = af_target_to_gpsi(*body); who.has_value()) {
                    const auto given = consent.to_location(*who, req.token_sub);
                    if (!given.has_value()) {
                        return sbi_core::http2::problem_response(
                            502,
                            "Bad Gateway",
                            "the UDM does not say whether the customer agrees",
                            "INBOUND_SERVER_ERROR");
                    }
                    if (!*given) {
                        return sbi_core::http2::problem_response(
                            403,
                            "Forbidden",
                            "the customer does not agree to be located",
                            "USER_CONSENT_NOT_GRANTED");
                    }
                }
            }
            // ADR-0538: TS 29.522 4.4.2 -- the NEF may determine the monitoring expiry by
            // operator policy, taking the requested one into account.
            confirm_expiry(j, "/monitorExpireTime");
            const auto sub_id_created = af_monitoring_subs.create(af_id, j, req.token_sub);
            if (!sub_id_created) {
                return nef_store_refused(req, sub_id_created.error());
            }
            const auto& sub_id = *sub_id_created;

            const auto gpsi = af_target_to_gpsi(*body);
            if (!gpsi.has_value()) {
                // A group subscription, or one identifying no UE this route can address. Stored,
                // and said plainly -- not silently treated as monitoring something.
                spdlog::warn("nef: monitoring subscription {} for AF {} names no single UE this "
                             "build can address (group subscriptions are not expanded) -- stored "
                             "at NEF, NOT brokered to UDM",
                             sub_id,
                             af_id);
            } else {
                sbi_gen::MonitoringConfiguration_Nudm_EE config{};
                config.eventType.value = *ee_event;
                const bool sessions =
                    *ee_event == sbi_gen::EventType_Nudm_EE::PDN_CONNECTIVITY_STATUS;
                if (sessions && body->dnn.has_value()) {
                    config.pduSessionStatusCfg.emplace().dnn = *body->dnn;
                }
                const bool place = *ee_event == sbi_gen::EventType_Nudm_EE::LOCATION_REPORTING;
                if (place) { // ADR-1064
                    const bool once = body->maximumNumberOfReports == 1;
                    auto& how = config.locationReportingConfiguration.emplace();
                    how.currentLocation =
                        !body->locationType.has_value() ||
                        body->locationType->value !=
                            sbi_gen::LocationType_MonitoringEvent::LAST_KNOWN_LOCATION;
                    how.oneTime = once;
                    config.immediateFlag = once || body->immediateRep.value_or(false);
                }
                sbi_gen::EeSubscription_Nudm_EE ee{};
                // UDM reports to NEF, which then notifies the AF -- the same reason ADR-0315 points
                // PCF at NEF rather than at the AF.
                // ADR-0317: the callback carries WHICH AF subscription it belongs to. UDM echoes
                // the URI it was given, so encoding the ids in the path is enough to correlate an
                // inbound report back to the AF that asked for it -- no correlation-id state to
                // keep in sync, and no lookup that could go stale.
                ee.callbackReference = self_base_url + "/nnef-callback/v1/monitoring-notify/" +
                                       sbi_core::uri::encode_path_segment(af_id) + "/" +
                                       sbi_core::uri::encode_path_segment(sub_id);
                ee.monitoringConfigurations = json{{"0", config}};
                if (body->maximumNumberOfReports.has_value() || j.contains("monitorExpireTime")) {
                    // Suffixed since ADR-0358 pulled Ndccf_DataManagement's own ReportingOptions
                    // into the generated set; this is the UDM EE one, which is what an EE
                    // subscription carries.
                    sbi_gen::ReportingOptions_Nudm_EE options{};
                    options.maxNumOfReports = body->maximumNumberOfReports;
                    // ADR-0538: the UDM's subscription ends when the AF's does (TS 29.503
                    // ReportingOptions.expiry); the NEF's sweep deletes it there too.
                    if (j.contains("monitorExpireTime")) {
                        options.expiry = j.at("monitorExpireTime").get<std::string>();
                    }
                    ee.reportingOptions = options;
                }

                sbi_core::http2::ClientRequest udm_req;
                udm_req.method = "POST";
                // ADR-0606: the GPSI is built from the AF's externalId / msisdn (request body).
                udm_req.url = udm_base_url + "/nudm-ee/v1/" +
                              sbi_core::uri::encode_path_segment(*gpsi) + "/ee-subscriptions";
                udm_req.headers.emplace("content-type", "application/json");
                udm_req.body = json(ee).dump();
                auto udm_resp = udr_client.send(udm_req);
                if (udm_resp.has_value() && udm_resp->status < 300) {
                    // ADR-0527: an immediate report the UDM returned (CreatedEeSubscription
                    // eventReports) is the AF's monitoringEventReport in this 201 (TS 29.122
                    // MonitoringEventSubscription; one member, so the first report).
                    try {
                        const auto created = json::parse(udm_resp->body);
                        if (created.contains("eventReports")) {
                            const auto plan =
                                nef::af_monitoring_reports(created.at("eventReports"), *body);
                            if (!plan.reports.empty()) {
                                j["monitoringEventReport"] = plan.reports.front();
                            }
                        }
                    } catch (const json::exception&) {
                    }
                    const auto loc = udm_resp->headers.find("location");
                    // ADR-1064, TS 29.122 5.3.3.2.3.4: the only report is the answer.
                    if (place && body->maximumNumberOfReports == 1 &&
                        j.contains("monitoringEventReport")) {
                        af_monitoring_subs.remove(af_id, sub_id);
                        if (loc != udm_resp->headers.end()) {
                            end_monitoring(*gpsi, loc->second.substr(loc->second.rfind('/') + 1));
                        }
                        return sbi_core::http2::Response::json(
                            200, j.at("monitoringEventReport").dump());
                    }
                    if (loc != udm_resp->headers.end()) {
                        const auto slash = loc->second.rfind('/');
                        if (slash != std::string::npos) {
                            af_monitoring_subs.set_ee_subscription(
                                af_id, sub_id, *gpsi, loc->second.substr(slash + 1));
                        }
                    }
                    spdlog::info("nef: monitoring subscription {} brokered to UDM for {} "
                                 "(eventType={})",
                                 sub_id,
                                 *gpsi,
                                 *ee_event);
                } else if (sessions || place) {
                    af_monitoring_subs.remove(af_id, sub_id);
                    if (udm_resp.has_value() && udm_resp->status == 404) {
                        return sbi_core::http2::problem_response(
                            404, "Not Found", "the UE is not known", "USER_NOT_FOUND");
                    }
                    return sbi_core::http2::problem_response(
                        502,
                        "Bad Gateway",
                        "the UDM did not take the subscription",
                        "INBOUND_SERVER_ERROR");
                } else {
                    spdlog::warn("nef: UDM ee-subscription failed for {} (status={}) -- the AF's "
                                 "monitoring request is recorded but NOTHING will report on it",
                                 *gpsi,
                                 udm_resp.has_value() ? udm_resp->status : 0);
                }
            }

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfMonitoringEventApiRoot) + "/" + af_id +
                                     "/subscriptions/" + sub_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_monitoring_subs](const sbi_core::http2::Request& req) {
            auto sub = af_monitoring_subs.get(req.path_params.at("scsAsId"),
                                              req.path_params.at("subscriptionId"));
            if (!sub.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, sub->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_monitoring_subs, &change_monitoring, confirm_expiry](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::MonitoringEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            confirm_expiry(j, "/monitorExpireTime");
            if (auto refusal = change_monitoring(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j)) {
                return *std::move(refusal);
            }
            if (!af_monitoring_subs.put(
                    req.path_params.at("scsAsId"), req.path_params.at("subscriptionId"), j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            // Disclosed, same shape as ADR-0315's PUT: the UDM ee-subscription is not updated to
            // match. Nudm_EE modifies via PATCH with its own shape; approximating it here would
            // risk a subscription reporting a different event than the AF now asks for.
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_monitoring_subs, &change_monitoring, confirm_expiry](
            const sbi_core::http2::Request& req) {
            // REVIEW-5ae0ef1 SPEC-02: TS29122_MonitoringEvent.yaml patches with
            // application/json-patch+json, a PatchItem array (RFC 6902) -- not a merge patch.
            const auto af_id = req.path_params.at("scsAsId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const auto current = af_monitoring_subs.get(af_id, sub_id);
            if (!current.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            auto patched = sbi_core::http2::apply_json_patch_body(req, *current);
            if (!patched.has_value()) {
                return patched.error();
            }
            try {
                (void)patched->get<sbi_gen::MonitoringEventSubscription>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400,
                    "The patched subscription is not a MonitoringEventSubscription",
                    e.what(),
                    sbi_core::http2::dto_error_cause(e));
            }
            confirm_expiry(*patched, "/monitorExpireTime");
            if (auto refusal = change_monitoring(af_id, sub_id, *patched)) {
                return *std::move(refusal);
            }
            if (!af_monitoring_subs.put(af_id, sub_id, *patched)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfMonitoringEventApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_monitoring_subs, &end_monitoring](const sbi_core::http2::Request& req) {
            const auto af_id = req.path_params.at("scsAsId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const auto ee = af_monitoring_subs.ee_subscription(af_id, sub_id);
            if (!af_monitoring_subs.remove(af_id, sub_id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such monitoring subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            // UDM must stop reporting: an ee-subscription outliving the AF request that created it
            // would keep pushing events to a NEF callback for a subscription that no longer exists.
            if (ee.has_value()) {
                if (!end_monitoring(ee->first, ee->second)) {
                    spdlog::warn("nef: subscription {} at {} could not be deleted -- it may keep "
                                 "reporting events for a subscription the AF has removed",
                                 ee->second,
                                 ee->first == kAtNsacf ? "the NSACF" : "the UDM");
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- ADR-0315: TS 29.122 AsSessionWithQoS, the AF-facing QoS request API ---
    //
    // Second of the 57 AF-facing services. Six operations on the same collection/item shape
    // TrafficInfluence uses, and the same principle: this BROKERS. An AF's QoS request becomes a
    // real PCF application session, because PCF is what installs QoS -- a NEF that records the
    // request and tells nobody has authorised nothing.

    server.add_route("GET",
                     std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions",
                     [&af_qos_subs](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& sub : af_qos_subs.list(req.path_params.at("scsAsId"))) {
                             out.push_back(sub);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions",
        [&af_qos_subs,
         &notify_af,
         &pcf_client,
         pcf_base_url,
         self_base_url,
         &report_qos_provision,
         tsctsf_base_url](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AsSessionWithQoSSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("scsAsId");
            json j = *body;
            const auto sub_id_created = af_qos_subs.create(af_id, j, req.token_sub);
            if (!sub_id_created) {
                return nef_store_refused(req, sub_id_created.error());
            }
            const auto& sub_id = *sub_id_created;
            const std::string nef_notif = self_base_url + "/nnef-callback/v1/qos-notify/" +
                                          sbi_core::uri::encode_path_segment(af_id) + "/" +
                                          sbi_core::uri::encode_path_segment(sub_id);

            // ADR-0498, TS 29.522 4.4.9.3: a UE identified by GPSI and no UE address goes through
            // the TSCTSF (Ntsctsf_QoSandTSCAssistance_Create, GMEC), never straight to the PCF.
            const bool gpsi_only =
                body->gpsi.has_value() && !body->ueIpv4Addr && !body->ueIpv6Addr && !body->macAddr;
            if (gpsi_only && !tsctsf_base_url.empty()) {
                if (!body->qosReference) {
                    af_qos_subs.remove(af_id, sub_id);
                    return sbi_core::http2::problem_response(
                        400,
                        "Bad Request",
                        "qosReference is required for a UE identified by GPSI only (the TSCTSF "
                        "request needs it, TS 29.565 TscAppSessionContextData)",
                        "MANDATORY_IE_MISSING",
                        {sbi_core::invalid_body_ie(json::json_pointer("/qosReference"),
                                                   "required for a UE identified by GPSI only")});
                }
                json tsc{{"afId", af_id},
                         {"ueId", *body->gpsi},
                         {"notifUri", nef_notif},
                         {"qosReference", body->qosReference.value_or("")},
                         {"suppFeat", "20"}}; // GMEC (TS 29.565 table 6.2.8-1, feature 6)
                if (body->dnn) {
                    tsc["dnn"] = *body->dnn;
                }
                if (body->snssai) {
                    tsc["snssai"] = json(*body->snssai);
                }
                if (body->flowInfo) {
                    tsc["flowInfo"] = json(*body->flowInfo);
                }
                sbi_core::http2::ClientRequest treq;
                treq.method = "POST";
                treq.url = tsctsf_base_url + "/ntsctsf-qos-tscai/v1/tsc-app-sessions";
                treq.headers.emplace("content-type", "application/json");
                treq.body = tsc.dump();
                const auto tresp = pcf_client.send(treq);
                if (tresp && tresp->status == 201) {
                    if (const auto loc = tresp->headers.find("location");
                        loc != tresp->headers.end()) {
                        af_qos_subs.set_app_session(
                            af_id,
                            sub_id,
                            "tsctsf:" + loc->second.substr(loc->second.rfind('/') + 1));
                    }
                } else {
                    // ADR-0498 (review fix): nothing was installed -- the AF is told so, and the
                    // subscription is not kept.
                    af_qos_subs.remove(af_id, sub_id);
                    if (tresp && (tresp->status == 503 || tresp->status == 429)) {
                        // TS 29.500 6.4.2.1: a producer that cannot serve a request because its
                        // peer answered 503/429 answers 502 INBOUND_SERVER_ERROR, it does not
                        // relay the overload status (REVIEW-5ae0ef1 SBI-03).
                        return sbi_core::http2::problem_response(502,
                                                                 "Bad Gateway",
                                                                 "the TSCTSF answered " +
                                                                     std::to_string(tresp->status),
                                                                 "INBOUND_SERVER_ERROR");
                    }
                    if (tresp) {
                        sbi_core::http2::Response relayed;
                        relayed.status = static_cast<int>(tresp->status);
                        relayed.headers.emplace("content-type", "application/problem+json");
                        relayed.body = tresp->body;
                        return relayed;
                    }
                    return sbi_core::http2::problem_response(503,
                                                             "Service Unavailable",
                                                             "TSCTSF not reachable: " +
                                                                 tresp.error(),
                                                             std::nullopt);
                }
                sbi_core::http2::Response resp;
                resp.status = 201;
                resp.headers.emplace("content-type", "application/json");
                resp.headers.emplace("location",
                                     std::string(kAfAsSessionWithQosApiRoot) + "/" + af_id +
                                         "/subscriptions/" + sub_id);
                resp.body = j.dump();
                report_qos_provision(std::optional<json>(j),
                                     af_id,
                                     li_core::xiri::AfSessionWithQosOpType::Post,
                                     std::optional<json>(j),
                                     std::nullopt,
                                     resp.status);
                return resp;
            }

            // PCF is told where to notify NEF, not where to notify the AF: routing PCF straight to
            // the AF would bypass the exposure function, which is the one thing NEF exists to do.
            const auto app_session = create_pcf_app_session(
                pcf_client,
                pcf_base_url,
                // ADR-0318: same correlation-by-URI as ADR-0317 -- PCF echoes the notifUri it was
                // given, so the path identifies which AF subscription an event belongs to.
                self_base_url + "/nnef-callback/v1/qos-notify/" +
                    sbi_core::uri::encode_path_segment(af_id) + "/" +
                    sbi_core::uri::encode_path_segment(sub_id),
                *body);
            if (app_session.has_value()) {
                af_qos_subs.set_app_session(af_id, sub_id, *app_session);
            } else if (std::ranges::any_of(
                           body->events.value_or(std::vector<sbi_gen::UserPlaneEvent>{}),
                           [](const auto& e) {
                               return e.value ==
                                      sbi_gen::UserPlaneEvent::FAILED_RESOURCES_ALLOCATION;
                           })) {
                // ADR-0997: the PCF has authorised nothing, and the AF wants to hear of that.
                sbi_gen::UserPlaneEventReport failed{};
                failed.event.value = sbi_gen::UserPlaneEvent::FAILED_RESOURCES_ALLOCATION;
                sbi_gen::UserPlaneNotificationData notification{};
                notification.transaction = self_base_url + std::string(kAfAsSessionWithQosApiRoot) +
                                           "/" + af_id + "/subscriptions/" + sub_id;
                notification.eventReports = {failed};
                notify_af(af_id,
                          kAfAsSessionWithQosApiRoot,
                          body->notificationDestination,
                          json(notification).dump(),
                          "QoS event");
            }

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfAsSessionWithQosApiRoot) + "/" + af_id +
                                     "/subscriptions/" + sub_id);
            resp.body = j.dump();
            report_qos_provision(std::optional<json>(j),
                                 af_id,
                                 li_core::xiri::AfSessionWithQosOpType::Post,
                                 std::optional<json>(j),
                                 std::nullopt,
                                 resp.status);
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_qos_subs](const sbi_core::http2::Request& req) {
            auto sub = af_qos_subs.get(req.path_params.at("scsAsId"),
                                       req.path_params.at("subscriptionId"));
            if (!sub.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AsSessionWithQoS subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, sub->dump());
        });

    server.add_route(
        "PUT",
        std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_qos_subs, &report_qos_provision, &pcf_client, pcf_base_url](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AsSessionWithQoSSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto af_id = req.path_params.at("scsAsId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const auto before = af_qos_subs.get(af_id, sub_id);
            if (!af_qos_subs.put(af_id, sub_id, j)) {
                report_qos_provision(std::optional<json>(j),
                                     af_id,
                                     li_core::xiri::AfSessionWithQosOpType::Put,
                                     std::optional<json>(j),
                                     std::nullopt,
                                     404);
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AsSessionWithQoS subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            report_qos_provision(std::optional<json>(j),
                                 af_id,
                                 li_core::xiri::AfSessionWithQosOpType::Put,
                                 std::optional<json>(j),
                                 std::nullopt,
                                 200);
            if (const auto app_session = af_qos_subs.app_session(af_id, sub_id);
                before.has_value() && app_session.has_value() &&
                app_session->rfind("tsctsf:", 0) != 0) {
                update_pcf_app_session(pcf_client,
                                       pcf_base_url,
                                       *app_session,
                                       before->get<sbi_gen::AsSessionWithQoSSubscription>(),
                                       *body);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_qos_subs, &report_qos_provision, &pcf_client, pcf_base_url](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::AsSessionWithQoSSubscriptionPatch>(req,
                                                                                             err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto af_id = req.path_params.at("scsAsId");
            const auto sub_id = req.path_params.at("subscriptionId");
            const json patch = json::parse(req.body);
            const auto before = af_qos_subs.get(af_id, sub_id);
            auto patched = af_qos_subs.merge_patch(af_id, sub_id, patch);
            if (!patched.has_value()) {
                // No stored subscription, so no GPSI to report under (the patch carries none).
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AsSessionWithQoS subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            report_qos_provision(std::optional<json>(*patched),
                                 af_id,
                                 li_core::xiri::AfSessionWithQosOpType::Patch,
                                 std::nullopt,
                                 std::optional<json>(patch),
                                 200);
            if (const auto app_session = af_qos_subs.app_session(af_id, sub_id);
                before.has_value() && app_session.has_value() &&
                app_session->rfind("tsctsf:", 0) != 0) {
                update_pcf_app_session(pcf_client,
                                       pcf_base_url,
                                       *app_session,
                                       before->get<sbi_gen::AsSessionWithQoSSubscription>(),
                                       patched->get<sbi_gen::AsSessionWithQoSSubscription>());
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kAfAsSessionWithQosApiRoot) + "/{scsAsId}/subscriptions/{subscriptionId}",
        [&af_qos_subs, &pcf_client, pcf_base_url, &report_qos_provision, tsctsf_base_url](
            const sbi_core::http2::Request& req) {
            const auto af_id = req.path_params.at("scsAsId");
            const auto sub_id = req.path_params.at("subscriptionId");
            // Read the app-session id BEFORE removing the subscription -- remove() erases it. The
            // stored subscription is read too: it is where the revoke's GPSI comes from.
            const auto app_session = af_qos_subs.app_session(af_id, sub_id);
            const auto stored = af_qos_subs.get(af_id, sub_id);
            if (!af_qos_subs.remove(af_id, sub_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such AsSessionWithQoS subscription",
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            // The QoS authorisation must not outlive the request that asked for it.
            if (app_session.has_value() && app_session->rfind("tsctsf:", 0) == 0) {
                // ADR-0498: held by the TSCTSF (Ntsctsf_QoSandTSCAssistance_Delete).
                sbi_core::http2::ClientRequest dreq;
                dreq.method = "POST";
                dreq.url = tsctsf_base_url + "/ntsctsf-qos-tscai/v1/tsc-app-sessions/" +
                           app_session->substr(7) + "/delete";
                dreq.headers.emplace("content-type", "application/json");
                dreq.body = "{}";
                (void)pcf_client.send(dreq);
            } else if (app_session.has_value()) {
                delete_pcf_app_session(pcf_client, pcf_base_url, *app_session);
            }
            report_qos_provision(stored,
                                 af_id,
                                 li_core::xiri::AfSessionWithQosOpType::Delete,
                                 std::nullopt,
                                 std::nullopt,
                                 204);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- ADR-0302: TS 29.522 TrafficInfluence, the AF-facing (northbound) API ---
    //
    // Six real operations from TS29522_TrafficInfluence.yaml. Unlike every other route in this
    // file, these are consumed by an external Application Function, not by another NF -- this is
    // the surface ADR-0294 found entirely missing, and free5GC serves the same two AF-facing
    // groups (`/3gpp-traffic-influence`, `/3gpp-pfd-management`).
    //
    // The generated DTO cannot enforce the spec's two `oneOf` mutual-exclusivity groups (ADR-0301
    // explains why: every field is optional in the struct), so CreateNewSubscription validates
    // them here, explicitly, against the spec's own lists. Without that, a request naming neither
    // an application nor any traffic filter would be accepted and stored as an influence rule that
    // can never match anything.

    server.add_route("GET",
                     std::string(kAfTrafficInfluenceApiRoot) + "/{afId}/subscriptions",
                     [&af_traffic_influence_subs](const sbi_core::http2::Request& req) {
                         json out = json::array();
                         for (const auto& sub :
                              af_traffic_influence_subs.list(req.path_params.at("afId"))) {
                             out.push_back(sub);
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    server.add_route(
        "POST",
        std::string(kAfTrafficInfluenceApiRoot) + "/{afId}/subscriptions",
        [&af_traffic_influence_subs, &influence](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TrafficInfluSub_TrafficInfluence>(
                req, err);
            if (!body.has_value()) {
                return err;
            }
            if (const auto why = nef::influence::invalid(*body)) {
                return sbi_core::http2::problem_response(
                    400, "Invalid request", *why, "UNSPECIFIED_MSG_FAILURE");
            }
            const auto af_id = req.path_params.at("afId");
            json j = *body;
            const auto sub_id = af_traffic_influence_subs.create(af_id, j, req.token_sub);
            if (!sub_id) {
                return nef_store_refused(req, sub_id.error());
            }
            if (auto error = influence.apply(af_id, *sub_id, *body, to_traffic_influ_data(*body))) {
                af_traffic_influence_subs.remove(af_id, *sub_id);
                return std::move(*error);
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAfTrafficInfluenceApiRoot) + "/" + af_id +
                                     "/subscriptions/" + *sub_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kAfTrafficInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_traffic_influence_subs](const sbi_core::http2::Request& req) {
            auto sub = af_traffic_influence_subs.get(req.path_params.at("afId"),
                                                     req.path_params.at("subscriptionId"));
            if (!sub.has_value()) {
                return no_traffic_influence_subscription();
            }
            return sbi_core::http2::Response::json(200, sub->dump());
        });

    // PUT and PATCH: the whole new subscription, to the core first (TS 29.522 4.4.7.2/3).
    const auto change_influence = [&af_traffic_influence_subs, &influence](
                                      const sbi_core::http2::Request& req, const json& wanted) {
        sbi_gen::TrafficInfluSub_TrafficInfluence sub;
        try {
            sub = wanted.get<sbi_gen::TrafficInfluSub_TrafficInfluence>();
        } catch (const json::exception& e) {
            return sbi_core::http2::problem_response(
                400, "Invalid request", e.what(), "INVALID_MSG_FORMAT");
        }
        if (const auto why = nef::influence::invalid(sub)) {
            return sbi_core::http2::problem_response(
                400, "Invalid request", *why, "UNSPECIFIED_MSG_FAILURE");
        }
        const auto af_id = req.path_params.at("afId");
        const auto sub_id = req.path_params.at("subscriptionId");
        if (auto error = influence.apply(af_id, sub_id, sub, to_traffic_influ_data(sub))) {
            return std::move(*error);
        }
        const json stored = sub;
        if (!af_traffic_influence_subs.put(af_id, sub_id, stored)) { // deleted meanwhile
            (void)influence.withdraw(af_id, sub_id);
            return no_traffic_influence_subscription();
        }
        return sbi_core::http2::Response::json(200, stored.dump());
    };

    server.add_route(
        "PUT",
        std::string(kAfTrafficInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_traffic_influence_subs, change_influence](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TrafficInfluSub_TrafficInfluence>(
                req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!af_traffic_influence_subs.get(req.path_params.at("afId"),
                                               req.path_params.at("subscriptionId"))) {
                return no_traffic_influence_subscription();
            }
            return change_influence(req, json(*body));
        });

    server.add_route(
        "PATCH",
        std::string(kAfTrafficInfluenceApiRoot) + "/{afId}/subscriptions/{subscriptionId}",
        [&af_traffic_influence_subs, change_influence](const sbi_core::http2::Request& req) {
            // Validate the patch against its own real schema (TrafficInfluSubPatch) before
            // applying it, the same discipline every other merge-patch route in this project uses.
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::TrafficInfluSubPatch>(req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            auto sub = af_traffic_influence_subs.get(req.path_params.at("afId"),
                                                     req.path_params.at("subscriptionId"));
            if (!sub.has_value()) {
                return no_traffic_influence_subscription();
            }
            sub->merge_patch(json::parse(req.body));
            return change_influence(req, *sub);
        });

    server.add_route("DELETE",
                     std::string(kAfTrafficInfluenceApiRoot) +
                         "/{afId}/subscriptions/{subscriptionId}",
                     [&af_traffic_influence_subs, &influence](const sbi_core::http2::Request& req) {
                         const auto af_id = req.path_params.at("afId");
                         const auto sub_id = req.path_params.at("subscriptionId");
                         if (!af_traffic_influence_subs.get(af_id, sub_id).has_value()) {
                             return no_traffic_influence_subscription();
                         }
                         // A rule left in the core would keep steering traffic for a subscription
                         // the AF believes it deleted.
                         if (auto error = influence.withdraw(af_id, sub_id)) {
                             return std::move(*error);
                         }
                         af_traffic_influence_subs.remove(af_id, sub_id);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ADR-0883: from the PCF of an app session of the broker (TS 29.514 5.5.2, 5.5.3).
    const std::string influence_notify =
        "/nnef-callback/v1/influence-notify/{afId}/{subscriptionId}";
    server.add_route(
        "POST",
        influence_notify + "/terminate",
        [&influence, &influence_worker](const sbi_core::http2::Request& req) {
            // The PCF waits for this answer; the app session is deleted after it.
            (void)influence_worker.try_post([&influence,
                                             af_id = req.path_params.at("afId"),
                                             sub_id = req.path_params.at("subscriptionId")] {
                if (influence.session_ended(af_id, sub_id)) {
                    spdlog::info(
                        "nef: the PDU session of traffic influence {}-{} has ended", af_id, sub_id);
                }
            });
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // --- Nnef_TrafficInfluenceData (ADR-0210, gap-closure task #164, fourth NEF slice) ---

    server.add_route(
        "POST",
        std::string(kTrafficInfluenceDataApiRoot) + "/subscriptions",
        [&traffic_influence_subs,
         &traffic_influence_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TrafficInfluDataSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // Real YAML constraint beyond simple required fields: the request must include at
            // least one of dnns/snssais (its own `anyOf: [{required:[dnns]},
            // {required:[snssais]}]`) -- not expressible in the generated struct's own
            // required/optional fields, so checked explicitly here.
            if (!body->dnns.has_value() && !body->snssais.has_value()) {
                return sbi_core::http2::problem_response(400,
                                                         "Missing mandatory IE",
                                                         "At least one of dnns/snssais is required",
                                                         "MANDATORY_IE_MISSING",
                                                         dnns_or_snssais_missing());
            }
            json j = *body;
            const auto id_created = traffic_influence_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            traffic_influence_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace(
                "location", std::string(kTrafficInfluenceDataApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kTrafficInfluenceDataApiRoot) + "/subscriptions/{subscriptionId}",
                     [&traffic_influence_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = traffic_influence_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No traffic influence subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kTrafficInfluenceDataApiRoot) + "/subscriptions/{subscriptionId}",
        [&traffic_influence_subs,
         &traffic_influence_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::TrafficInfluDataSub>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!body->dnns.has_value() && !body->snssais.has_value()) {
                return sbi_core::http2::problem_response(400,
                                                         "Missing mandatory IE",
                                                         "At least one of dnns/snssais is required",
                                                         "MANDATORY_IE_MISSING",
                                                         dnns_or_snssais_missing());
            }
            json j = *body;
            if (!traffic_influence_subs.put(id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No traffic influence subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            traffic_influence_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kTrafficInfluenceDataApiRoot) + "/subscriptions/{subscriptionId}",
                     [&traffic_influence_subs,
                      &traffic_influence_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!traffic_influence_subs.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No traffic influence subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         traffic_influence_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nnef_Inference (ADR-0210, gap-closure task #164, fourth NEF slice) ---
    // Real, disclosed: this YAML has no GET operation on the Individual Inference Subscription
    // resource at all (confirmed by direct read) -- Create/Update/PartialUpdate/Delete only.

    server.add_route(
        "POST",
        std::string(kInferenceApiRoot) + "/subscriptions",
        [&inference_subs, &inference_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::InferEventSubsc_Nnef_Inference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = inference_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            inference_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kInferenceApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PUT",
        std::string(kInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&inference_subs, &inference_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::InferEventSubsc_Nnef_Inference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!inference_subs.put(id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No inference subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            inference_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&inference_subs, &inference_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto typed_patch =
                sbi_core::http2::parse_json_body<sbi_gen::InferEventSubscPatch_Nnef_Inference>(req,
                                                                                               err);
            if (!typed_patch.has_value()) {
                return err;
            }
            if (!inference_subs.patch(id, json(*typed_patch))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No inference subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            inference_patch_counter->Add(1);
            auto updated = inference_subs.get(id);
            return sbi_core::http2::Response::json(200, updated->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&inference_subs, &inference_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!inference_subs.remove(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No inference subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            inference_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_Training (ADR-0210, gap-closure task #164, fourth NEF slice) ---
    // Same real, disclosed gap as Nnef_Inference above: no GET operation on this real resource.

    server.add_route(
        "POST",
        std::string(kTrainingApiRoot) + "/subscriptions",
        [&training_subs, &training_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::TrainEventsSubsc_Nnef_Training>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = training_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            training_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kTrainingApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PUT",
        std::string(kTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&training_subs, &training_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::TrainEventsSubsc_Nnef_Training>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!training_subs.put(id, j)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No training subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            training_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&training_subs, &training_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto typed_patch =
                sbi_core::http2::parse_json_body<sbi_gen::TrainEventsSubscPatch_Nnef_Training>(req,
                                                                                               err);
            if (!typed_patch.has_value()) {
                return err;
            }
            if (!training_subs.patch(id, json(*typed_patch))) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No training subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            training_patch_counter->Add(1);
            auto updated = training_subs.get(id);
            return sbi_core::http2::Response::json(200, updated->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&training_subs, &training_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!training_subs.remove(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No training subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            training_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_VFLInference (ADR-0210, gap-closure task #164, fourth NEF slice) ---

    server.add_route(
        "POST",
        std::string(kVflInferenceApiRoot) + "/subscriptions",
        [&vfl_inference_subs, &vfl_inference_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflInferSub_Nnef_VFLInference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = vfl_inference_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            vfl_inference_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kVflInferenceApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kVflInferenceApiRoot) + "/subscriptions/{subscriptionId}",
                     [&vfl_inference_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = vfl_inference_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No VFL inference subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kVflInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_inference_subs, &vfl_inference_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::VflInferSub_Nnef_VFLInference>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!vfl_inference_subs.put(id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL inference subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_inference_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kVflInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_inference_subs, &vfl_inference_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto typed_patch =
                sbi_core::http2::parse_json_body<sbi_gen::VflInferSubPatch_Nnef_VFLInference>(req,
                                                                                              err);
            if (!typed_patch.has_value()) {
                return err;
            }
            if (!vfl_inference_subs.patch(id, json(*typed_patch))) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL inference subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_inference_patch_counter->Add(1);
            auto updated = vfl_inference_subs.get(id);
            return sbi_core::http2::Response::json(200, updated->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kVflInferenceApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_inference_subs, &vfl_inference_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!vfl_inference_subs.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL inference subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_inference_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnef_VFLTraining (ADR-0210, gap-closure task #164, fourth and final NEF slice) ---
    // Real, disclosed: unlike every other NEF subscription resource this project has built, this
    // one's own required fields are just `vflTrainSubs` -- notifUri/notifCorrId are both genuinely
    // optional per this YAML's own schema (confirmed by direct read, not assumed).

    server.add_route(
        "POST",
        std::string(kVflTrainingApiRoot) + "/subscriptions",
        [&vfl_training_subs, &vfl_training_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NefVflTrainSubs>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id_created = vfl_training_subs.create(j, req.token_sub);
            if (!id_created) {
                return nef_store_refused(req, id_created.error());
            }
            const auto& id = *id_created;
            vfl_training_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kVflTrainingApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kVflTrainingApiRoot) + "/subscriptions/{subscriptionId}",
                     [&vfl_training_subs](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         auto sub = vfl_training_subs.get(id);
                         if (!sub.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No VFL training subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, sub->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kVflTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_training_subs, &vfl_training_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NefVflTrainSubs>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (!vfl_training_subs.put(id, j)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_training_put_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "PATCH",
        std::string(kVflTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_training_subs, &vfl_training_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto typed_patch =
                sbi_core::http2::parse_json_body<sbi_gen::NefVflTrainSubsPatch>(req, err);
            if (!typed_patch.has_value()) {
                return err;
            }
            if (!vfl_training_subs.patch(id, json(*typed_patch))) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_training_patch_counter->Add(1);
            auto updated = vfl_training_subs.get(id);
            return sbi_core::http2::Response::json(200, updated->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kVflTrainingApiRoot) + "/subscriptions/{subscriptionId}",
        [&vfl_training_subs, &vfl_training_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!vfl_training_subs.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No VFL training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            vfl_training_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, nef_instance_id, nrf_base, profile_ipv4);

    // ADR-0538 (REVIEW-5ae0ef1 SUS-02): the expiries the APIs make mandatory, swept on a timer.
    // A removed monitoring subscription's UDM ee-subscription is deleted there too; nothing else
    // swept here has a peer-side resource. Declared after the stores, so it stops first.
    std::jthread expiry_sweeper([&ambient_iot,
                                 &mbs_tmgis,
                                 &mbs_sessions,
                                 &event_exposure_subs,
                                 &af_monitoring_subs,
                                 &af_time_sync,
                                 &af_np_config,
                                 &af_5glan_pp,
                                 &af_cp_prov,
                                 &end_monitoring,
                                 &ims_events,
                                 store_sweep_interval](const std::stop_token& stop) {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, stop, store_sweep_interval, [] { return false; }) &&
               !stop.stop_requested()) {
            ims_events.refresh();
            const auto now = nef::Clock::now();
            std::size_t removed = 0;
            std::size_t rewritten = 0;
            removed += event_exposure_subs.sweep(
                [now](json& d) { return nef::expire_event_exposure(d, now); });
            const auto ee_gone =
                af_monitoring_subs.sweep([now](json& d) { return nef::expire_monitoring(d, now); });
            removed += ee_gone.size();
            for (const auto& [source, id] : ee_gone) {
                if (!end_monitoring(source, id)) {
                    spdlog::warn("nef: subscription {} of an expired monitoring subscription not "
                                 "deleted; its own expiry ends it",
                                 id);
                }
            }
            const auto tally = [&](const nef::AfDocumentStore::SweepCount& count) {
                removed += count.removed;
                rewritten += count.rewritten;
            };
            ambient_iot.expire();
            mbs_tmgis.sweep(now);
            mbs_sessions.sweep(now);
            tally(af_time_sync.sweep([now](json& d) { return nef::expire_time_sync(d, now); }));
            tally(af_np_config.sweep(
                [now](json& d) { return nef::expire_np_configuration(d, now); }));
            tally(
                af_5glan_pp.sweep([now](json& d) { return nef::expire_5glan_np_config(d, now); }));
            tally(
                af_cp_prov.sweep([now](json& d) { return nef::expire_cp_parameter_sets(d, now); }));
            if (removed > 0 || rewritten > 0) {
                spdlog::info(
                    "nef: expiry sweep removed {} resource(s), trimmed {}", removed, rewritten);
            }
        }
    });
    server.set_interceptor([&charging,
                            &application_functions](const sbi_core::http2::Request& req,
                                                    const std::string& route,
                                                    const sbi_core::http2::Handler& handler) {
        if (!exposure_charging::may_act_as(*application_functions, req, route)) {
            spdlog::warn("nef: {} may not use the AF identifier in {}", req.token_sub, req.path);
            return sbi_core::http2::problem_response(
                403,
                "Forbidden",
                "the AF identifier in the path is not one of the caller's",
                "REQUEST_NOT_AUTHORIZED"); // TS 29.522
        }
        return charging ? charging->on_request(req, route, handler) : handler(req);
    });
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("nef: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("nef: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
