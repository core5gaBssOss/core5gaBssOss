#include "analytics.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

namespace nwdaf {
namespace {

std::int64_t clamp_level(double level, std::int64_t max_level) {
    const auto rounded = static_cast<std::int64_t>(std::floor(level));
    return std::clamp<std::int64_t>(rounded, 1, max_level);
}

std::int64_t confidence_for(std::int64_t session_count, std::int64_t full_at) {
    if (full_at <= 0) {
        return 100;
    }
    const auto pct = (100 * session_count) / full_at;
    return std::clamp<std::int64_t>(pct, 0, 100);
}

// One exception across the whole population, listing every subscriber that tripped it -- the
// shape Table 6.7.5.3-1 defines (Exception ID, level, SUPI list, ratio), not one entry per UE.
struct Tripped {
    std::vector<std::string> supis;
    double worst_level = 0;
    std::int64_t min_sessions = 0;
    std::optional<std::string> trend;
};

// ---- service experience (TS 23.288 6.4) helpers ----
std::optional<double> first_delay(const nlohmann::json& report, const char* key) {
    if (report.contains(key) && report.at(key).is_array() && !report.at(key).empty()) {
        return report.at(key)[0].get<double>();
    }
    return std::nullopt;
}

double round_trip_ms(const nlohmann::json& report) {
    if (const auto rt = first_delay(report, "rtDelays")) {
        return *rt;
    }
    return first_delay(report, "ulDelays").value_or(0.0) +
           first_delay(report, "dlDelays").value_or(0.0);
}

bool has_latency(const nlohmann::json& report) {
    return report.contains("rtDelays") || report.contains("ulDelays") ||
           report.contains("dlDelays");
}

// Disclosed lab mapping: mean round-trip latency (ms) -> MOS in [1.0, 5.0], lower latency giving a
// higher experience (mos = 5 - meanRt/30, clamped). A transparent monotonic derivation, not a
// calibrated model; a conformant MOS comes from the AF's application-layer measurement or a
// trained MTLF model -- the enhancement path.
double latency_to_mos(double mean_rt_ms) {
    return std::clamp(5.0 - mean_rt_ms / 30.0, 1.0, 5.0);
}

} // namespace

std::vector<sbi_gen::ServiceExperienceInfo_Nnwdaf_EventsSubscription>
service_experience(const std::vector<nlohmann::json>& qos_mon_reports,
                   const std::optional<nlohmann::json>& snssai_filter) {
    struct Aggregate {
        nlohmann::json snssai;
        std::vector<double> round_trips;
        std::set<std::string> supis;
    };
    // Keyed on the serialised full S-NSSAI, so a standardised SST (1/2/3) and an operator-specific
    // one (128-255) with any SD are distinct opaque groups -- never coerced or dropped.
    std::map<std::string, Aggregate> by_slice;
    for (const auto& report : qos_mon_reports) {
        if (!report.is_object() || !report.contains("snssai") || !has_latency(report)) {
            continue;
        }
        const nlohmann::json& snssai = report.at("snssai");
        if (snssai_filter && *snssai_filter != snssai) {
            continue; // verbatim filter, any SST/SD
        }
        Aggregate& aggregate = by_slice[snssai.dump()];
        aggregate.snssai = snssai;
        aggregate.round_trips.push_back(round_trip_ms(report));
        if (report.contains("supi") && report.at("supi").is_string()) {
            aggregate.supis.insert(report.at("supi").get<std::string>());
        }
    }

    std::vector<sbi_gen::ServiceExperienceInfo_Nnwdaf_EventsSubscription> out;
    for (auto& [key, aggregate] : by_slice) {
        const double n = static_cast<double>(aggregate.round_trips.size());
        double sum = 0.0;
        for (const double v : aggregate.round_trips) {
            sum += v;
        }
        const double mean = sum / n;
        double variance = 0.0;
        for (const double v : aggregate.round_trips) {
            variance += (v - mean) * (v - mean);
        }
        variance /= n;

        sbi_gen::ServiceExperienceInfo_Nnwdaf_EventsSubscription info;
        info.svcExprc.mos = latency_to_mos(mean);
        info.svcExprcVariance = variance;
        info.snssai = aggregate.snssai.get<sbi_gen::Snssai>(); // echoed verbatim
        info.confidence = static_cast<std::int64_t>(std::min(100.0, n / 30.0 * 100.0));
        if (!aggregate.supis.empty()) {
            info.supis = std::vector<sbi_gen::Supi>(aggregate.supis.begin(), aggregate.supis.end());
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<sbi_gen::AbnormalBehaviour>
detect_abnormal_behaviour(const std::vector<FeatureRow>& today,
                          const std::vector<FeatureRow>& yesterday,
                          const AbnormalBehaviourThresholds& t) {
    std::map<std::string, const FeatureRow*> prior;
    for (const auto& r : yesterday) {
        prior[r.subscriber_identifier] = &r;
    }

    Tripped large_rate;
    Tripped frequent;
    // Trend counters: how many affected subscribers were also affected yesterday, worse or better.
    std::int64_t large_rate_up = 0, large_rate_down = 0;

    for (const auto& r : today) {
        // UNEXPECTED_LARGE_RATE_FLOW: this subscriber's own distribution, not a global one -- a
        // heavy enterprise line is not "abnormal" for being heavy (ADR-0340's whole lesson).
        if (r.stddev_session_octets > 0 && r.max_session_octets > t.large_rate_floor_octets) {
            const double sigmas =
                (r.max_session_octets - r.avg_session_octets) / r.stddev_session_octets;
            if (sigmas > t.sigma_threshold) {
                large_rate.supis.push_back(r.subscriber_identifier);
                large_rate.worst_level = std::max(large_rate.worst_level, sigmas);
                large_rate.min_sessions = large_rate.supis.size() == 1
                                              ? r.session_count
                                              : std::min(large_rate.min_sessions, r.session_count);
                if (const auto it = prior.find(r.subscriber_identifier); it != prior.end()) {
                    const auto& y = *it->second;
                    if (y.stddev_session_octets > 0) {
                        const double ysig =
                            (y.max_session_octets - y.avg_session_octets) / y.stddev_session_octets;
                        (sigmas > ysig ? large_rate_up : large_rate_down)++;
                    }
                }
            }
        }
        // TOO_FREQUENT_SERVICE_ACCESS: an absolute daily session ceiling, from config.
        if (t.session_count_threshold > 0 && r.session_count > t.session_count_threshold) {
            frequent.supis.push_back(r.subscriber_identifier);
            frequent.worst_level = std::max(frequent.worst_level,
                                            static_cast<double>(r.session_count) /
                                                static_cast<double>(t.session_count_threshold));
            frequent.min_sessions = frequent.supis.size() == 1
                                        ? r.session_count
                                        : std::min(frequent.min_sessions, r.session_count);
        }
    }

    std::vector<sbi_gen::AbnormalBehaviour> out;
    const double population = static_cast<double>(std::max<std::size_t>(today.size(), 1));

    auto emit = [&](const Tripped& tr, const std::string& id, std::optional<std::string> trend) {
        if (tr.supis.empty()) {
            return;
        }
        sbi_gen::AbnormalBehaviour ab;
        ab.excep.excepId.value = id;
        ab.excep.excepLevel = clamp_level(tr.worst_level, t.max_exception_level);
        if (trend) {
            sbi_gen::ExceptionTrend et;
            et.value = *trend;
            ab.excep.excepTrend = et;
        }
        ab.supis = std::vector<sbi_gen::Supi>();
        for (const auto& s : tr.supis) {
            ab.supis->push_back(s);
        }
        // Ratio: "estimated percentage of UEs affected within the Target of Analytics Reporting".
        sbi_gen::SamplingRatio ratio;
        ratio = static_cast<std::int64_t>(
            std::lround(100.0 * static_cast<double>(tr.supis.size()) / population));
        ab.ratio = ratio;
        ab.confidence = confidence_for(tr.min_sessions, t.confidence_full_at_sessions);
        out.push_back(std::move(ab));
    };

    std::optional<std::string> lr_trend;
    if (large_rate_up + large_rate_down > 0) {
        lr_trend = large_rate_up > large_rate_down   ? sbi_gen::ExceptionTrend::UP
                   : large_rate_down > large_rate_up ? sbi_gen::ExceptionTrend::DOWN
                                                     : sbi_gen::ExceptionTrend::STABLE;
    }
    emit(large_rate, sbi_gen::ExceptionId::UNEXPECTED_LARGE_RATE_FLOW, lr_trend);
    emit(frequent, sbi_gen::ExceptionId::TOO_FREQUENT_SERVICE_ACCESS, std::nullopt);
    return out;
}

std::vector<sbi_gen::NfLoadLevelInformation>
nf_load_from_profiles(const std::vector<sbi_gen::NFProfile_Nnrf_NFManagement>& profiles) {
    std::vector<sbi_gen::NfLoadLevelInformation> out;
    out.reserve(profiles.size());
    for (const auto& p : profiles) {
        sbi_gen::NfLoadLevelInformation info;
        info.nfType = p.nfType;
        info.nfInstanceId = p.nfInstanceId;
        // TS 29.520's NfStatus is NOT the NRF's status enum. Its YAML: "Contains the percentage of
        // time spent on various NF states" -- statusRegistered / statusUnregistered /
        // statusUndiscoverable, each a SamplingRatio. TS 23.288 6.5.3 says the same: availability
        // over the analytics period as a percentage per status. Phase A observes each NF ONCE
        // (one discovery, one moment), so the honest value is 100% in the status the NRF currently
        // holds and nothing in the others. A time-weighted share needs repeated observation, which
        // is DataManagement/Phase C. SUSPENDED is not one of the three buckets the YAML defines;
        // it is reported as not-registered rather than silently dropped.
        sbi_gen::NfStatus status;
        if (p.nfStatus.value == sbi_gen::NFStatus::REGISTERED) {
            status.statusRegistered = 100;
        } else if (p.nfStatus.value == sbi_gen::NFStatus::UNDISCOVERABLE) {
            status.statusUndiscoverable = 100;
        } else {
            status.statusUnregistered = 100;
        }
        info.nfStatus = status;
        if (p.nfSetIdList && !p.nfSetIdList->empty()) {
            info.nfSetId = p.nfSetIdList->front();
        }
        // The profile's own load IS the analytic (Table 6.5.2-1). Absent stays absent.
        if (p.load) {
            info.nfLoadLevelAverage = *p.load;
            info.nfLoadLevelpeak = *p.load; // one sample: average and peak are the same number
            // No confidence: statistics (TS 23.288 Table 6.5.3-1) carry none; only predictions
            // (Table 6.5.3-2, ADR-0369) do.
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<sbi_gen::NfLoadLevelInformation>
nf_load(const std::vector<sbi_gen::NFProfile_Nnrf_NFManagement>& snapshot,
        const std::vector<NfStatusObservation>& observations,
        std::chrono::system_clock::time_point window_start,
        std::chrono::system_clock::time_point now) {
    // Group the observations per instance, in time order.
    std::map<std::string, std::vector<const NfStatusObservation*>> history;
    for (const auto& o : observations) {
        if (o.at >= window_start && o.at <= now) {
            history[o.nf_instance_id].push_back(&o);
        }
    }
    for (auto& [id, obs] : history) {
        std::sort(
            obs.begin(), obs.end(), [](const auto* a, const auto* b) { return a->at < b->at; });
    }

    std::vector<sbi_gen::NfLoadLevelInformation> out;
    std::set<std::string> done;
    const auto emit = [&](const std::string& id, const sbi_gen::NFProfile_Nnrf_NFManagement* snap) {
        sbi_gen::NfLoadLevelInformation info;
        info.nfInstanceId = id;
        const auto it = history.find(id);
        if (snap) {
            info.nfType = snap->nfType;
            if (snap->nfSetIdList && !snap->nfSetIdList->empty()) {
                info.nfSetId = snap->nfSetIdList->front();
            }
        }
        if (it == history.end()) {
            if (snap == nullptr) {
                return;
            }
            // No history: the snapshot's single observation, exactly as Phase A reported it.
            sbi_gen::NfStatus status;
            if (snap->nfStatus.value == sbi_gen::NFStatus::REGISTERED) {
                status.statusRegistered = 100;
            } else if (snap->nfStatus.value == sbi_gen::NFStatus::UNDISCOVERABLE) {
                status.statusUndiscoverable = 100;
            } else {
                status.statusUnregistered = 100;
            }
            info.nfStatus = status;
            if (snap->load) {
                info.nfLoadLevelAverage = *snap->load;
                info.nfLoadLevelpeak = *snap->load;
            }
            out.push_back(std::move(info));
            return;
        }
        const auto& obs = it->second;
        // Time-weighted shares: the state at any instant is the latest observation before it.
        using ms = std::chrono::milliseconds;
        double registered = 0, unregistered = 0, undiscoverable = 0;
        for (std::size_t i = 0; i < obs.size(); ++i) {
            const auto from = obs[i]->at;
            const auto to = i + 1 < obs.size() ? obs[i + 1]->at : now;
            const double d = static_cast<double>(std::chrono::duration_cast<ms>(to - from).count());
            if (obs[i]->status == "REGISTERED") {
                registered += d;
            } else if (obs[i]->status == "UNDISCOVERABLE") {
                undiscoverable += d;
            } else {
                unregistered += d;
            }
            if (obs[i]->nf_type && !info.nfType) {
                sbi_gen::NFType t;
                t.value = *obs[i]->nf_type;
                info.nfType = t;
            }
            if (obs[i]->nf_set_id && !info.nfSetId) {
                info.nfSetId = *obs[i]->nf_set_id;
            }
        }
        const double total = registered + unregistered + undiscoverable;
        sbi_gen::NfStatus status;
        const auto share = [&](double part) -> std::optional<sbi_gen::SamplingRatio> {
            if (total <= 0) {
                return std::nullopt;
            }
            const auto pct = static_cast<std::int64_t>(std::lround(100.0 * part / total));
            if (pct <= 0) {
                return std::nullopt; // SamplingRatio is 1..100; a zero share is absent
            }
            return pct;
        };
        if (total <= 0) {
            // One observation, this instant: 100% in the state it reported.
            const auto& s = obs.back()->status;
            if (s == "REGISTERED") {
                status.statusRegistered = 100;
            } else if (s == "UNDISCOVERABLE") {
                status.statusUndiscoverable = 100;
            } else {
                status.statusUnregistered = 100;
            }
        } else {
            status.statusRegistered = share(registered);
            status.statusUnregistered = share(unregistered);
            status.statusUndiscoverable = share(undiscoverable);
        }
        info.nfStatus = status;
        // Load over the window: mean and peak of what the profiles reported.
        std::int64_t sum = 0, peak = 0, n = 0;
        for (const auto* o : obs) {
            if (o->load) {
                sum += *o->load;
                peak = std::max(peak, *o->load);
                ++n;
            }
        }
        if (n > 0) {
            info.nfLoadLevelAverage = sum / n;
            info.nfLoadLevelpeak = peak;
        } else if (snap && snap->load) {
            info.nfLoadLevelAverage = *snap->load;
            info.nfLoadLevelpeak = *snap->load;
        }
        // Statistics carry no confidence (TS 23.288 Table 6.5.3-1); predictions do (ADR-0369).
        out.push_back(std::move(info));
    };
    for (const auto& p : snapshot) {
        done.insert(p.nfInstanceId);
        emit(p.nfInstanceId, &p);
    }
    for (const auto& [id, obs] : history) {
        if (!done.count(id)) {
            emit(id, nullptr);
        }
    }
    return out;
}

namespace {
// TS 29.571 BitRate ("<n> <unit>") -> bits per second. SI prefixes (1000-based), per the spec's
// "standard symbols from the International System of Units". nullopt for a malformed value.
std::optional<double> bitrate_to_bps(const nlohmann::json& v) {
    if (!v.is_string()) {
        return std::nullopt;
    }
    const std::string s = v.get<std::string>();
    const auto sp = s.find(' ');
    if (sp == std::string::npos) {
        return std::nullopt;
    }
    double value = 0.0;
    try {
        value = std::stod(s.substr(0, sp));
    } catch (...) {
        return std::nullopt;
    }
    const std::string unit = s.substr(sp + 1);
    double mult = 0.0;
    if (unit == "bps") {
        mult = 1.0;
    } else if (unit == "Kbps") {
        mult = 1e3;
    } else if (unit == "Mbps") {
        mult = 1e6;
    } else if (unit == "Gbps") {
        mult = 1e9;
    } else if (unit == "Tbps") {
        mult = 1e12;
    } else {
        return std::nullopt;
    }
    return value * mult;
}
} // namespace

std::vector<SliceEnergyEfficiency>
energy_efficiency(const std::vector<nlohmann::json>& qos_mon_reports,
                  const std::optional<nlohmann::json>& snssai_filter,
                  const EnergyModel& model,
                  double window_seconds) {
    struct Agg {
        nlohmann::json snssai;
        std::vector<double> total_bps;
    };
    // Keyed on the serialised full S-NSSAI, so every standardised or operator-specific slice is a
    // distinct opaque group -- never coerced or dropped.
    std::map<std::string, Agg> by_slice;
    for (const auto& report : qos_mon_reports) {
        if (!report.is_object() || !report.contains("snssai")) {
            continue;
        }
        const nlohmann::json& snssai = report.at("snssai");
        if (snssai_filter && *snssai_filter != snssai) {
            continue; // verbatim filter, any SST/SD
        }
        double bps = 0.0;
        bool any = false;
        if (report.contains("ulDataRate")) {
            if (const auto b = bitrate_to_bps(report.at("ulDataRate"))) {
                bps += *b;
                any = true;
            }
        }
        if (report.contains("dlDataRate")) {
            if (const auto b = bitrate_to_bps(report.at("dlDataRate"))) {
                bps += *b;
                any = true;
            }
        }
        if (!any) {
            continue; // no rate reported -> contributes nothing to volume, honestly
        }
        Agg& a = by_slice[snssai.dump()];
        a.snssai = snssai;
        a.total_bps.push_back(bps);
    }

    std::vector<SliceEnergyEfficiency> out;
    for (auto& [key, a] : by_slice) {
        (void)key;
        const double n = static_cast<double>(a.total_bps.size());
        double sum = 0.0;
        for (const double v : a.total_bps) {
            sum += v;
        }
        const double mean_bps = sum / n;

        SliceEnergyEfficiency ee;
        ee.snssai = a.snssai; // echoed verbatim
        ee.samples = a.total_bps.size();
        ee.data_volume_bits = mean_bps * window_seconds;
        const double volume_gb = ee.data_volume_bits / 8.0 / 1e9;
        ee.energy_joules =
            model.static_watts_per_slice * window_seconds + model.joules_per_gigabyte * volume_gb;
        ee.efficiency_bit_per_joule =
            ee.energy_joules > 0.0 ? ee.data_volume_bits / ee.energy_joules : 0.0;
        out.push_back(std::move(ee));
    }
    return out;
}

std::string slice_key(const sbi_gen::Snssai& snssai) {
    std::string key = std::to_string(snssai.sst);
    if (snssai.sd.has_value() && !snssai.sd->empty()) {
        std::string sd = *snssai.sd;
        std::transform(sd.begin(), sd.end(), sd.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        key += "-" + sd;
    }
    return key;
}

std::vector<SliceLoad>
slice_loads(const std::vector<nlohmann::json>& sac_event_reports,
            const std::map<std::string, SliceQuota>& quotas,
            const std::optional<std::vector<sbi_gen::Snssai>>& snssai_filter) {
    std::set<std::string> wanted;
    if (snssai_filter.has_value()) {
        for (const auto& s : *snssai_filter) {
            wanted.insert(slice_key(s));
        }
    }
    struct State {
        sbi_gen::Snssai snssai;
        std::optional<std::int64_t> ues;
        std::optional<std::int64_t> pdu_sessions;
        double load_sum = 0.0;
        std::size_t samples = 0;
        SliceLoad out;
    };
    std::map<std::string, State> by_slice;

    // A report item that does not parse is skipped, never guessed at.
    const auto take_item = [&](const nlohmann::json& item) {
        if (!item.is_object() || !item.contains("eventFilter") ||
            !item.contains("sliceStautsInfo")) {
            return;
        }
        sbi_gen::Snssai snssai;
        try {
            snssai = item.at("eventFilter").get<sbi_gen::Snssai>();
        } catch (const nlohmann::json::exception&) {
            return;
        }
        const auto key = slice_key(snssai);
        if (!wanted.empty() && !wanted.contains(key)) {
            return;
        }
        const auto quota = quotas.find(key);
        if (quota == quotas.end() ||
            (quota->second.max_ues <= 0 && quota->second.max_pdu_sessions <= 0)) {
            return; // no maximum to measure against: no load level
        }
        const auto& status = item.at("sliceStautsInfo");
        const auto number = [&](const char* group,
                                const char* field) -> std::optional<std::int64_t> {
            if (status.contains(group) && status.at(group).is_object() &&
                status.at(group).contains(field) &&
                status.at(group).at(field).is_number_integer()) {
                return status.at(group).at(field).get<std::int64_t>();
            }
            return std::nullopt;
        };
        const auto ues = number("reachedNumUes", "numericValNumUes");
        const auto pdus = number("reachedNumPduSess", "numericValNumPduSess");
        if (!ues.has_value() && !pdus.has_value()) {
            return;
        }
        auto [it, inserted] = by_slice.try_emplace(key);
        State& st = it->second;
        if (inserted) {
            st.snssai = snssai;
        }
        if (ues.has_value()) {
            st.ues = *ues;
            st.out.ues.push_back(static_cast<double>(*ues));
        }
        if (pdus.has_value()) {
            st.pdu_sessions = *pdus;
            st.out.pdu_sessions.push_back(static_cast<double>(*pdus));
        }
        double load = 0.0;
        if (st.ues.has_value() && quota->second.max_ues > 0) {
            load = std::max(load, static_cast<double>(*st.ues) / quota->second.max_ues);
        }
        if (st.pdu_sessions.has_value() && quota->second.max_pdu_sessions > 0) {
            load = std::max(load,
                            static_cast<double>(*st.pdu_sessions) / quota->second.max_pdu_sessions);
        }
        st.load_sum += std::min(load, 1.0) * 100.0;
        ++st.samples;
    };

    for (const auto& report : sac_event_reports) {
        if (!report.is_object()) {
            continue;
        }
        if (report.contains("report")) {
            take_item(report.at("report"));
        }
        if (report.contains("additionReports") && report.at("additionReports").is_array()) {
            for (const auto& item : report.at("additionReports")) {
                take_item(item);
            }
        }
    }

    std::vector<SliceLoad> out;
    for (auto& [key, st] : by_slice) {
        if (st.samples == 0) {
            continue;
        }
        st.out.level =
            static_cast<std::int64_t>(std::lround(st.load_sum / static_cast<double>(st.samples)));
        st.out.snssai = st.snssai;
        out.push_back(std::move(st.out));
    }
    return out;
}

std::vector<sbi_gen::SliceLoadLevelInformation>
slice_load_level(const std::vector<nlohmann::json>& sac_event_reports,
                 const std::map<std::string, SliceQuota>& quotas,
                 const std::optional<std::vector<sbi_gen::Snssai>>& snssai_filter) {
    std::vector<sbi_gen::SliceLoadLevelInformation> out;
    for (auto& load : slice_loads(sac_event_reports, quotas, snssai_filter)) {
        sbi_gen::SliceLoadLevelInformation info;
        info.loadLevelInformation = load.level;
        info.snssais = {std::move(load.snssai)};
        out.push_back(std::move(info));
    }
    return out;
}

std::map<std::string, std::vector<LocationStay>>
nr_location_stays(const std::vector<nlohmann::json>& amf_event_notifications,
                  const std::string* only_supi) {
    std::map<std::string, std::vector<LocationStay>> entries;
    for (const auto& n : amf_event_notifications) {
        if (!n.is_object() || !n.contains("reportList") || !n.at("reportList").is_array()) {
            continue;
        }
        for (const auto& r : n.at("reportList")) {
            if (!r.is_object() || r.value("type", "") != "LOCATION_REPORT" || !r.contains("supi") ||
                !r.at("supi").is_string() || !r.contains("location") ||
                !r.at("location").is_object() || !r.at("location").contains("nrLocation") ||
                !r.contains("timeStamp") || !r.at("timeStamp").is_string()) {
                continue;
            }
            const auto supi = r.at("supi").get<std::string>();
            if (only_supi != nullptr && supi != *only_supi) {
                continue;
            }
            const auto& nr = r.at("location").at("nrLocation");
            if (!nr.is_object() || !nr.contains("tai") || !nr.contains("ncgi")) {
                continue;
            }
            const auto at = sbi_core::parse_rfc3339(r.at("timeStamp").get<std::string>());
            if (!at.has_value()) {
                continue;
            }
            entries[supi].push_back(
                {*at, nlohmann::json{{"tai", nr.at("tai")}, {"ncgi", nr.at("ncgi")}}});
        }
    }
    std::map<std::string, std::vector<LocationStay>> out;
    for (auto& [supi, list] : entries) {
        std::stable_sort(list.begin(),
                         list.end(),
                         [](const LocationStay& a, const LocationStay& b) { return a.at < b.at; });
        auto& stays = out[supi];
        for (auto& e : list) {
            if (stays.empty() || stays.back().where != e.where) {
                stays.push_back(std::move(e));
            }
        }
    }
    return out;
}

std::vector<sbi_gen::UeMobility>
ue_mobility(const std::vector<nlohmann::json>& amf_event_notifications,
            const std::string& supi,
            std::chrono::system_clock::time_point from,
            std::chrono::system_clock::time_point to,
            std::optional<std::int64_t> max_objects) {
    const auto by_supi = nr_location_stays(amf_event_notifications, &supi);
    const auto found = by_supi.find(supi);
    if (found == by_supi.end()) {
        return {};
    }
    const auto& stays = found->second;

    std::vector<sbi_gen::UeMobility> out;
    for (std::size_t i = 0; i < stays.size(); ++i) {
        const auto start = std::max(stays[i].at, from);
        const auto end = std::min(i + 1 < stays.size() ? stays[i + 1].at : to, to);
        if (end <= start) {
            continue; // left before `from`, or entered at or after `to`
        }
        sbi_gen::UserLocation loc;
        try {
            loc = nlohmann::json{{"nrLocation", stays[i].where}}.get<sbi_gen::UserLocation>();
        } catch (const nlohmann::json::exception&) {
            continue; // a TAI or NCGI that is not the TS 29.571 shape
        }
        sbi_gen::LocationInfo_Nnwdaf_EventsSubscription info;
        info.loc = std::move(loc);
        sbi_gen::UeMobility slot;
        slot.ts = sbi_core::format_rfc3339(start);
        slot.duration = std::chrono::duration_cast<std::chrono::seconds>(end - start).count();
        slot.locInfos =
            std::vector<sbi_gen::LocationInfo_Nnwdaf_EventsSubscription>{std::move(info)};
        out.push_back(std::move(slot));
    }
    if (max_objects.has_value() && *max_objects >= 0 &&
        out.size() > static_cast<std::size_t>(*max_objects)) {
        out.erase(out.begin(), out.end() - *max_objects);
    }
    return out;
}

std::string tai_key(const nlohmann::json& tai) {
    if (!tai.is_object() || !tai.contains("plmnId") || !tai.at("plmnId").is_object() ||
        !tai.contains("tac") || !tai.at("tac").is_string()) {
        return {};
    }
    std::string tac = tai.at("tac").get<std::string>();
    std::transform(tac.begin(), tac.end(), tac.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return tai.at("plmnId").value("mcc", "") + "-" + tai.at("plmnId").value("mnc", "") + "-" + tac;
}

std::vector<sbi_gen::NetworkPerfInfo>
num_of_ue_per_ta(const std::vector<nlohmann::json>& amf_event_notifications,
                 const std::vector<nlohmann::json>& area_tais,
                 const std::optional<std::vector<std::string>>& supis,
                 std::chrono::system_clock::time_point from,
                 std::chrono::system_clock::time_point to,
                 std::optional<std::int64_t> max_objects) {
    if (to <= from) {
        return {};
    }
    const auto stays = nr_location_stays(amf_event_notifications, nullptr);
    if (stays.empty()) {
        return {};
    }
    std::set<std::string> wanted_ues;
    if (supis) {
        wanted_ues.insert(supis->begin(), supis->end());
    }
    // Time each TA held each counted UE inside [from, to].
    std::map<std::string, std::chrono::system_clock::duration> dwell;
    for (const auto& [supi, list] : stays) {
        if (supis && wanted_ues.count(supi) == 0) {
            continue;
        }
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto start = std::max(list[i].at, from);
            const auto end = std::min(i + 1 < list.size() ? list[i + 1].at : to, to);
            if (end > start) {
                dwell[tai_key(list[i].where.at("tai"))] += end - start;
            }
        }
    }
    const double period = std::chrono::duration<double>(to - from).count();
    sbi_gen::TimeWindow_CommonData window;
    window.startTime = sbi_core::format_rfc3339(from);
    window.stopTime = sbi_core::format_rfc3339(to);

    std::vector<sbi_gen::NetworkPerfInfo> out;
    for (const auto& tai : area_tais) {
        if (max_objects.has_value() && out.size() >= static_cast<std::size_t>(*max_objects)) {
            break;
        }
        const auto key = tai_key(tai);
        if (key.empty()) {
            continue;
        }
        const auto it = dwell.find(key);
        const double seconds =
            it == dwell.end() ? 0.0 : std::chrono::duration<double>(it->second).count();
        sbi_gen::NetworkPerfInfo info;
        try {
            info.networkArea = nlohmann::json{{"tais", nlohmann::json::array({tai})}}
                                   .get<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl>();
        } catch (const nlohmann::json::exception&) {
            continue;
        }
        sbi_gen::NetworkPerfType type;
        type.value = sbi_gen::NetworkPerfType::NUM_OF_UE;
        info.nwPerfType = type;
        info.anaPeriod = window;
        info.absoluteNum = static_cast<std::int64_t>(std::llround(seconds / period));
        out.push_back(std::move(info));
    }
    return out;
}

} // namespace nwdaf
