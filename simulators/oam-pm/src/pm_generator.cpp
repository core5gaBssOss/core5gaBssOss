#include "pm_generator.hpp"

#include "sbi_core/datetime.hpp"

#include <cmath>

#include "catalogue.hpp"

namespace oam_pm {

namespace {

using nlohmann::json;

std::uint64_t mix(std::uint64_t h, std::string_view s) {
    for (const char c : s) { // FNV-1a
        h ^= static_cast<unsigned char>(c);
        h *= 0x100000001b3ULL;
    }
    h ^= 0xff; // separator, so ("ab","c") and ("a","bc") differ
    h *= 0x100000001b3ULL;
    return h;
}

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

int minute_of_utc_day(TimePoint tp) {
    const auto secs =
        std::chrono::duration_cast<std::chrono::seconds>(tp.time_since_epoch()).count();
    const auto day_secs = ((secs % 86400) + 86400) % 86400;
    return static_cast<int>(day_secs / 60);
}

bool applies(const Scenario& sc, const MeasuredObject& obj, TimePoint at) {
    const int minute = minute_of_utc_day(at);
    return minute >= sc.start_minute && minute < sc.end_minute &&
           (sc.dn_contains.empty() || obj.dn.find(sc.dn_contains) != std::string::npos);
}

std::string snssai_key(const Snssai& s) {
    return std::to_string(s.sst) + "-" + s.sd.value_or("");
}

json measurement_entry(const SimConfig& cfg,
                       const MeasuredObject& obj,
                       const MeasurementDef& def,
                       TimePoint begin) {
    json m{{"name", def.name}, {"unit", def.unit}, {"ts28552Clause", def.clause}};
    if (def.has_total) {
        m["value"] = sample(cfg, obj, def.name, "", 1.0, begin);
    }
    if (def.per_five_qi) {
        json list = json::array();
        for (const auto& q : obj.five_qis) {
            list.push_back(
                {{"fiveQi", q.five_qi},
                 {"value",
                  sample(
                      cfg, obj, def.name, "5qi-" + std::to_string(q.five_qi), q.factor, begin)}});
        }
        m["perFiveQi"] = std::move(list);
    }
    if (def.per_snssai) {
        json list = json::array();
        for (const auto& s : obj.snssais) {
            list.push_back(
                {{"snssai", s.snssai},
                 {"value",
                  sample(cfg, obj, def.name, "snssai-" + snssai_key(s.snssai), s.factor, begin)}});
        }
        m["perSnssai"] = std::move(list);
    }
    if (def.filtered_five_qi_snssai) {
        json list = json::array();
        for (const auto& q : obj.five_qis) {
            for (const auto& s : obj.snssais) {
                const auto key =
                    "5qi-" + std::to_string(q.five_qi) + "-snssai-" + snssai_key(s.snssai);
                list.push_back(
                    {{"fiveQi", q.five_qi},
                     {"snssai", s.snssai},
                     {"value", sample(cfg, obj, def.name, key, q.factor * s.factor, begin)}});
            }
        }
        m["perFiveQiAndSnssai"] = std::move(list);
    }
    return m;
}

} // namespace

double sample(const SimConfig& cfg,
              const MeasuredObject& obj,
              std::string_view measurement,
              std::string_view subcounter,
              double factor,
              TimePoint period_begin) {
    const auto it = cfg.measurements.find(std::string(measurement));
    if (it == cfg.measurements.end()) {
        return 0.0;
    }
    const auto& profile = it->second;
    const int minute = minute_of_utc_day(period_begin);
    double value = profile.baseline * obj.scale * factor *
                   cfg.daily_profile.at(static_cast<std::size_t>(minute / 60));
    for (const auto& sc : cfg.scenarios) {
        if (applies(sc, obj, period_begin)) {
            if (const auto m = sc.multipliers.find(std::string(measurement));
                m != sc.multipliers.end()) {
                value *= m->second;
            }
        }
    }
    const auto epoch =
        std::chrono::duration_cast<std::chrono::seconds>(period_begin.time_since_epoch()).count();
    std::uint64_t h = mix(0xcbf29ce484222325ULL ^ cfg.seed, obj.dn);
    h = mix(h, measurement);
    h = mix(h, subcounter);
    h = mix(h, std::to_string(epoch));
    const double u =
        static_cast<double>(splitmix64(h) >> 11U) / static_cast<double>(1ULL << 53U); // [0,1)
    value *= 1.0 + profile.noise_fraction * (2.0 * u - 1.0);
    return std::round(std::max(value, 0.0) * 10.0) / 10.0;
}

nlohmann::json build_pm_file(const SimConfig& cfg,
                             const JobSpec& job,
                             TimePoint report_begin,
                             TimePoint report_end) {
    json periods = json::array();
    const auto step = std::chrono::seconds(job.granularity_seconds);
    for (auto begin = report_begin; begin < report_end; begin += step) {
        json objects = json::array();
        for (const auto index : job.objects) {
            const auto& obj = cfg.objects.at(index);
            json measurements = json::array();
            for (const auto& name : job.measurements) {
                const auto* def = find_measurement(name);
                if (def != nullptr && measured_by(*def, obj.ioc)) {
                    measurements.push_back(measurement_entry(cfg, obj, *def, begin));
                }
            }
            objects.push_back(
                {{"measObjDn", obj.dn}, {"iOCName", obj.ioc}, {"measurements", measurements}});
        }
        periods.push_back({{"beginTime", sbi_core::format_rfc3339(begin)},
                           {"endTime", sbi_core::format_rfc3339(begin + step)},
                           {"measObjects", std::move(objects)}});
    }
    return json{{"format", kFileFormat},
                {"simulated", true},
                {"note", kSimulatedText},
                {"systemDN", cfg.system_dn},
                {"jobId", job.job_id},
                {"granularityPeriod", job.granularity_seconds},
                {"beginTime", sbi_core::format_rfc3339(report_begin)},
                {"endTime", sbi_core::format_rfc3339(report_end)},
                {"granularityPeriods", std::move(periods)}};
}

std::optional<std::string>
preparation_error(const SimConfig& cfg, const JobSpec& job, TimePoint report_begin) {
    for (const auto& sc : cfg.scenarios) {
        if (!sc.preparation_error) {
            continue;
        }
        for (const auto index : job.objects) {
            if (applies(sc, cfg.objects.at(index), report_begin)) {
                return sc.name;
            }
        }
    }
    return std::nullopt;
}

} // namespace oam_pm
