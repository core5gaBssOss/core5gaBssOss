#pragma once

// NWDAF Analytics Logical Function (AnLF) -- TS 23.288 clause 6, Phase A (ADR-0358).
//
// Pure functions from real inputs to the generated TS 29.520 output types. No I/O here, so every
// rule is unit-testable against known rows, and the data-collection half (feature_store.cpp,
// main.cpp's NRF discovery) can be swapped without touching an analytic.
//
// Two analytics in Phase A, each with its source named by the spec:
//
//   NF_LOAD (6.5). Table 6.5.2-1: "NF load -- Source: NRF -- the load of specific NF instance(s)
//   in their NF profile", "NF status -- Source: NRF". So the input is NFProfile as the NRF
//   returns it, and the output carries exactly the profile's own load/status/capacity. Nothing is
//   estimated: an NF that reported no `load` gets no nfLoadLevelAverage, rather than a guess.
//
//   ABNORMAL_BEHAVIOUR (6.7.5). Table 6.7.5.3-1: a list of Exceptions, each with an Exception ID
//   from the spec's fixed set, an Exception Level ("scalar value indicating the severity"), the
//   affected SUPIs, and a Ratio. The input here is the CHF feature store (ADR-0350): one row per
//   subscriber per day with mean, max and standard deviation of session volume and the session
//   count -- real charging data, not synthetic. Two of the nine spec-defined exception ids are
//   derivable from that data and are implemented:
//
//     UNEXPECTED_LARGE_RATE_FLOW  -- max_session_octets is more than `sigma_threshold` standard
//                                    deviations above the subscriber's OWN mean (and above an
//                                    absolute floor, so a subscriber whose sessions are all tiny
//                                    does not trip on noise).
//     TOO_FREQUENT_SERVICE_ACCESS -- session_count above `session_count_threshold` in one day.
//
//   The other seven (UE location, wakeup, DDoS, wrong destination, radio link failures, ping-pong)
//   need inputs this project does not collect yet -- AMF/SMF events over the bus -- and are NOT
//   produced. An analytic that is not computed is absent from the output, never zero-filled.
//
// What is implementation-defined and how it is defined here, because the spec leaves it open:
//   * excepLevel: the integer number of standard deviations above the mean (large-rate) or the
//     integer multiple of the threshold (frequent-access), capped at `max_exception_level`.
//   * confidence: the spec's Uinteger; here a 0..100 value that grows with the sample size the
//     row was computed from (session_count), reaching 100 at `confidence_full_at_sessions`.
//   * excepTrend needs two consecutive days for the same subscriber; when only one row exists it
//     is omitted rather than reported as STABLE.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

namespace nwdaf {

// One stay of a UE: where it entered (its NR TAI and NCGI) and when.
struct LocationStay {
    std::chrono::system_clock::time_point at;
    nlohmann::json where; // {"tai": ..., "ncgi": ...}
};

// ADR-0652: the TS 29.518 LOCATION_REPORTs with an `nrLocation` and a parseable `timeStamp`, per
// SUPI, in time order, with consecutive reports of the same TAI and NCGI merged into one stay.
// `only_supi` restricts it to one UE.
std::map<std::string, std::vector<LocationStay>>
nr_location_stays(const std::vector<nlohmann::json>& amf_event_notifications,
                  const std::string* only_supi);

// A TAI as a comparable key: MCC, MNC and the TAC in upper-case hex (TS 29.571 Tai; the TAC
// pattern accepts either case).
std::string tai_key(const nlohmann::json& tai);

// The subset of chf_features.subscriber_features an analytic reads.
struct FeatureRow {
    std::string feature_date; // YYYY-MM-DD
    std::string subscriber_identifier;
    std::int64_t session_count = 0;
    double total_used_octets = 0;
    double max_session_octets = 0;
    double avg_session_octets = 0;
    double stddev_session_octets = 0;
    std::int64_t roaming_cdrs = 0;
};

struct AbnormalBehaviourThresholds {
    double sigma_threshold = 3.0;
    double large_rate_floor_octets = 0; // absolute floor, from config
    std::int64_t session_count_threshold = 0;
    std::int64_t max_exception_level = 10;
    std::int64_t confidence_full_at_sessions = 30;
};

// TS 23.288 6.7.5 over the feature store. `today` and, optionally, `yesterday` rows for the same
// population; trend is only computed where a subscriber appears in both.
std::vector<sbi_gen::AbnormalBehaviour>
detect_abnormal_behaviour(const std::vector<FeatureRow>& today,
                          const std::vector<FeatureRow>& yesterday,
                          const AbnormalBehaviourThresholds& thresholds);

// TS 23.288 6.5 over NRF-sourced profiles. One output per profile, carrying only what the profile
// carried. Phase A's single-observation form: every status share is 100% in the current status.
std::vector<sbi_gen::NfLoadLevelInformation>
nf_load_from_profiles(const std::vector<sbi_gen::NFProfile_Nnrf_NFManagement>& profiles);

// Phase C (ADR-0368): one observation of an NF instance, as the NRF's NFStatusNotify delivered it
// through the DCCF / Messaging Framework (TS 29.510 NotificationData): the status the profile
// carried at that moment (or DEREGISTERED), and its load when the profile reported one.
struct NfStatusObservation {
    std::string nf_instance_id;
    std::optional<std::string> nf_type;
    std::optional<std::string> nf_set_id;
    std::chrono::system_clock::time_point at;
    std::string status; // "REGISTERED" | "SUSPENDED" | "UNDISCOVERABLE" | "DEREGISTERED"
    std::optional<std::int64_t> load;
};

// TS 23.288 6.5 over the current NRF snapshot AND the collected observations: TS 29.520's NfStatus
// is "the percentage of time spent on various NF states", so for an instance with a history inside
// [window_start, now] the shares are time-weighted over that history (from its first observation
// or the window start, whichever is later), and nfLoadLevelAverage / nfLoadLevelpeak are the mean
// and maximum of the loads observed. An instance with no history keeps the snapshot's single
// observation (100% in the current status, the profile's own load). An instance that left the NRF
// inside the window is still reported -- its unregistered share is the point of collecting.
std::vector<sbi_gen::NfLoadLevelInformation>
nf_load(const std::vector<sbi_gen::NFProfile_Nnrf_NFManagement>& snapshot,
        const std::vector<NfStatusObservation>& observations,
        std::chrono::system_clock::time_point window_start,
        std::chrono::system_clock::time_point now);

// Slice-SLA / service-experience analytics (TS 23.288 clause 6.4). Aggregates the collected SMF
// QOS_MON reports (each a TS 29.508 EventNotification: snssai + ul/dl/rtDelays + supi) per S-NSSAI
// into a ServiceExperienceInfo -- an svcExprc (MOS) derived from mean round-trip latency, its
// variance, the SUPIs observed, and a confidence from the sample count. Every S-NSSAI is grouped
// and echoed verbatim (any standardised or operator-specific SST, any SD); the optional snssai
// filter matches verbatim. Empty input -> empty output (no slices to report).
std::vector<sbi_gen::ServiceExperienceInfo_Nnwdaf_EventsSubscription>
service_experience(const std::vector<nlohmann::json>& qos_mon_reports,
                   const std::optional<nlohmann::json>& snssai_filter);

// Energy-efficiency analytics (R19 addition; KPI per TS 28.554 clause 6.7.2.2, the network-slice
// EE of 6.7.2.1, which 6.7.2.2 defines for slices of type eMBB; it is applied here to every S-NSSAI
// -- a simplification). TS 23.288 V19.7.0 defines no energy analytic. The 5G SBI carries NO
// Nnwdaf energy eventId -- energy is OAM/TS 28.552-sourced (TS 23.501 5.51.2.2.3) -- so
// this is deliberately NOT an NwdafEvent answered over Nnwdaf_AnalyticsInfo; it is computed here
// and exposed as an OAM-style Prometheus metric (main.cpp). The KPI is TS 28.554's Energy
// Efficiency: data volume divided by energy consumption, per S-NSSAI. Data volume is taken from
// the collected SMF QOS_MON reports' ulDataRate/dlDataRate (real TS 29.508 BitRate fields) meaned
// and integrated over the window; energy consumption comes from a DISCLOSED, configurable power
// model that stands in for the slice energy consumption ECns (TS 28.554 6.7.3.3: 5GC NF energy per
// 6.7.3.1, gNB energy from TS 28.552 PEE.Energy, 5.1.1.19.3), which this lab has no telemetry
// for -- the same disclosed-synthesis discipline as SERVICE_EXPERIENCE's latency->MOS mapping and
// ADR-0337's offered load, and never a fabricated API field. Every S-NSSAI is grouped and echoed
// verbatim (any standardised or operator-specific SST, any SD); the optional filter matches
// verbatim.
struct EnergyModel {
    // Disclosed stand-in for TS 28.554 6.7.3.3 ECns, i.e. for measured energy such as the TS 28.552
    // PNF energy-consumption measurement (PEE.Energy, 5.1.1.19.3). Both come from config, never a
    // source literal (no-hardcoded-config rule).
    double static_watts_per_slice = 0.0; // baseline power drawn per active slice, in watts
    double joules_per_gigabyte = 0.0;    // dynamic energy per GB carried on the slice
};

struct SliceEnergyEfficiency {
    nlohmann::json snssai;         // echoed verbatim
    double data_volume_bits = 0.0; // meaned rate * window
    double energy_joules = 0.0;
    double efficiency_bit_per_joule = 0.0; // TS 28.554 EE = DV / EC
    std::size_t samples = 0;
};

// Aggregates the collected QOS_MON reports per S-NSSAI into a slice energy-efficiency KPI over a
// window of `window_seconds`. A report with no ul/dl data rate contributes nothing to volume (it
// cannot, honestly). A slice with no rate samples is omitted rather than reported as zero.
std::vector<SliceEnergyEfficiency>
energy_efficiency(const std::vector<nlohmann::json>& qos_mon_reports,
                  const std::optional<nlohmann::json>& snssai_filter,
                  const EnergyModel& model,
                  double window_seconds);

// Slice load level analytics (TS 23.288 V19.7.0 clause 6.3, ADR-0649), statistics only.
//
// Input (Table 6.3.2A-2): "Current number of UEs registered in a NW slice -- NSACF" and "Current
// number of PDU Sessions established in a NW slice -- NSACF", i.e. the NSACF's TS 29.536
// SACEventReport notifications (NUM_OF_REGD_UES / NUM_OF_ESTD_PDU_SESSIONS) as the DCCF delivers
// them. Each report carries `report` and optional `additionReports`; an item's `eventFilter` is the
// S-NSSAI and its `sliceStautsInfo` (the spec's own spelling) carries
// `reachedNumUes.numericValNumUes` or `reachedNumPduSess.numericValNumPduSess`.
//
// Output (TS 29.520 SliceLoadLevelInformation): one entry per S-NSSAI, `snssais` = [that S-NSSAI].
// TS 29.520 defines LoadLevelInformation only as an integer; how it is derived is left to the
// implementation, so here it is DEFINED as: after each report in the window, the slice's load is
// max(UEs / maximum UEs, PDU sessions / maximum PDU sessions) x 100, using the latest UE and PDU
// counts seen so far; the output is the mean of those values, rounded, capped at 100. The maxima
// are the slice's admission quotas, configured on the NWDAF (the same numbers the NSACF enforces);
// no NSACF API carries them. A slice with no configured quota, or no report in the window, is
// omitted rather than reported as zero.
struct SliceQuota {
    std::int64_t max_ues = 0;          // 0: not configured
    std::int64_t max_pdu_sessions = 0; // 0: not configured
    std::string nsi_id{}; // ADR-0943: of the slice's one network slice instance; empty: not told
};

// Key for a quota and for grouping: the S-NSSAI as "sst" or "sst-sd" (sd lower-case hex).
std::string slice_key(const sbi_gen::Snssai& snssai);

// ADR-0943: the same, with the counts in the reports, for NSI_LOAD_LEVEL too.
struct SliceLoad {
    sbi_gen::Snssai snssai;
    std::int64_t level = 0; // percent
    std::vector<double> ues;
    std::vector<double> pdu_sessions;
};
std::vector<SliceLoad>
slice_loads(const std::vector<nlohmann::json>& sac_event_reports,
            const std::map<std::string, SliceQuota>& quotas,
            const std::optional<std::vector<sbi_gen::Snssai>>& snssai_filter);

std::vector<sbi_gen::SliceLoadLevelInformation>
slice_load_level(const std::vector<nlohmann::json>& sac_event_reports,
                 const std::map<std::string, SliceQuota>& quotas,
                 const std::optional<std::vector<sbi_gen::Snssai>>& snssai_filter);

// UE mobility analytics (TS 23.288 V19.7.0 clause 6.7.2, ADR-0652), statistics for one SUPI.
//
// Input (Table 6.7.2.2-1, the AMF rows "UE ID" and "UE locations": "TA or cells that the UE
// enters" with "A time stamp when the AMF detects the UE enters this location"): the AMF's TS
// 29.518 AmfEventNotification bodies as the DCCF delivers them. Each LOCATION_REPORT in their
// `reportList` for `supi` with a `location.nrLocation` and a parseable `timeStamp` is one entry
// into a location; other reports are ignored.
//
// Output (Table 6.7.2.3-1, TS 29.520 UeMobility): one time slot per stay, in ascending time order.
// A stay starts at a report and lasts until the next report that names a different TAI or NCGI
// (consecutive reports of the same cell are one stay). The last stay lasts until `to`: the UE's
// last known location (Table 6.7.2.2-1 NOTE 1). Each slot is clipped to [from, to]. A stay that
// began before `from` counts if it was still the UE's location at `from`. `ts` is the clipped
// start, `duration` is whole seconds, and `locInfos` is [{loc: {nrLocation: {tai, ncgi}}}]. `ratio`
// is "Percentage of UEs in the group (in the case of a UE group)", so it is not set for one UE.
// With `max_objects`, only the latest that many slots are kept. No report: no slots.
std::vector<sbi_gen::UeMobility>
ue_mobility(const std::vector<nlohmann::json>& amf_event_notifications,
            const std::string& supi,
            std::chrono::system_clock::time_point from,
            std::chrono::system_clock::time_point to,
            std::optional<std::int64_t> max_objects);

// Network performance analytics (TS 23.288 V19.7.0 clause 6.6, ADR-0653), the number of UEs only.
//
// Input (Table 6.6.2-2): "Number of UEs -- AMF -- Number of UEs in an Area of Interest", taken
// from the same AMF LOCATION_REPORTs as ue_mobility (6.6.2: "The NWDAF shall be able to collect
// UE mobility information as stated in clause 6.7.2.2").
//
// Output (Table 6.6.3-1 "Number of UEs: Average number of UEs observed in the area subset"; TS
// 29.520 NetworkPerfInfo): one entry per TAI of the Area of Interest, in the order given, with
// `nwPerfType` NUM_OF_UE, `networkArea` {tais: [that TAI]}, `anaPeriod` [from, to] and
// `absoluteNum` = the time-weighted average: the sum over UEs of the time each spent in the TA
// inside [from, to], divided by the period, rounded to the nearest integer. A UE's stay lasts until
// its next report of another location, or until `to` (its last known location). `supis` restricts
// the count to those UEs; nullopt counts every UE. With `max_objects`, the first that many TAs are
// kept. No location report at all, or an empty period: no entries.
std::vector<sbi_gen::NetworkPerfInfo>
num_of_ue_per_ta(const std::vector<nlohmann::json>& amf_event_notifications,
                 const std::vector<nlohmann::json>& area_tais,
                 const std::optional<std::vector<std::string>>& supis,
                 std::chrono::system_clock::time_point from,
                 std::chrono::system_clock::time_point to,
                 std::optional<std::int64_t> max_objects);

} // namespace nwdaf
