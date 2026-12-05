#include "sim_config.hpp"

#include <algorithm>
#include <regex>

#include "catalogue.hpp"

namespace oam_pm {

namespace {

using nlohmann::json;

// "HH:MM" -> minute of day; nullopt when malformed.
std::optional<int> minute_of_day(const std::string& text) {
    static const std::regex kHhMm("^([01][0-9]|2[0-3]):([0-5][0-9])$");
    std::smatch m;
    if (!std::regex_match(text, m, kHhMm)) {
        return std::nullopt;
    }
    return std::stoi(m[1].str()) * 60 + std::stoi(m[2].str());
}

Snssai parse_snssai(const json& j) {
    Snssai s;
    s.sst = j.at("sst").get<int>();
    if (j.contains("sd")) {
        s.sd = j.at("sd").get<std::string>();
    }
    return s;
}

bool ioc_known(const std::string& ioc) {
    return std::ranges::any_of(catalogue(),
                               [&](const MeasurementDef& def) { return measured_by(def, ioc); });
}

} // namespace

void to_json(nlohmann::json& j, const Snssai& s) {
    j = json{{"sst", s.sst}};
    if (s.sd.has_value()) {
        j["sd"] = *s.sd;
    }
}

tl::expected<SimConfig, std::string> parse_sim_config(const nlohmann::json& config) {
    try {
        SimConfig cfg;
        cfg.system_dn = config.at("system_dn").get<std::string>();
        cfg.mns_root = config.at("mns_root").get<std::string>();
        cfg.mns_version = config.at("mns_version").get<std::string>();
        cfg.advertised_base_url = config.at("advertised_base_url").get<std::string>();
        cfg.min_granularity_seconds = config.at("min_granularity_seconds").get<std::int64_t>();
        cfg.file_retention_seconds = config.at("file_retention_seconds").get<std::int64_t>();
        cfg.seed = config.at("random_seed").get<std::uint64_t>();
        cfg.max_jobs = config.at("max_jobs").get<std::size_t>();
        cfg.max_subscriptions = config.at("max_subscriptions").get<std::size_t>();
        if (cfg.min_granularity_seconds <= 0 || cfg.file_retention_seconds <= 0) {
            return tl::unexpected("min_granularity_seconds and file_retention_seconds must be > 0");
        }

        for (const auto& o : config.at("measured_objects")) {
            MeasuredObject obj;
            obj.dn = o.at("dn").get<std::string>();
            obj.ioc = o.at("ioc").get<std::string>();
            obj.scale = o.value("scale", 1.0);
            if (!ioc_known(obj.ioc)) {
                return tl::unexpected("measured object " + obj.dn +
                                      ": no supported measurement is "
                                      "measured on object class " +
                                      obj.ioc);
            }
            for (const auto& q : o.value("five_qis", json::array())) {
                obj.five_qis.push_back({q.at("five_qi").get<int>(), q.value("factor", 1.0)});
            }
            for (const auto& s : o.value("snssais", json::array())) {
                obj.snssais.push_back({parse_snssai(s), s.value("factor", 1.0)});
            }
            cfg.objects.push_back(std::move(obj));
        }

        for (const auto& [name, p] : config.at("measurements").items()) {
            if (find_measurement(name) == nullptr) {
                return tl::unexpected("measurements: " + name +
                                      " is not a measurement this simulator produces");
            }
            cfg.measurements[name] = {p.at("baseline").get<double>(),
                                      p.value("noise_fraction", 0.0)};
        }

        const auto& profile = config.at("daily_profile");
        if (!profile.is_array() || profile.size() != cfg.daily_profile.size()) {
            return tl::unexpected("daily_profile must hold 24 hourly multipliers");
        }
        for (std::size_t h = 0; h < cfg.daily_profile.size(); ++h) {
            cfg.daily_profile.at(h) = profile.at(h).get<double>();
        }

        for (const auto& s : config.value("scenarios", json::array())) {
            Scenario sc;
            sc.name = s.at("name").get<std::string>();
            sc.dn_contains = s.value("dn_contains", std::string{});
            const auto start = minute_of_day(s.at("start").get<std::string>());
            const auto end = minute_of_day(s.at("end").get<std::string>());
            if (!start || !end || *end <= *start) {
                return tl::unexpected("scenario " + sc.name +
                                      ": start/end must be HH:MM, end > start");
            }
            sc.start_minute = *start;
            sc.end_minute = *end;
            for (const auto& [name, m] : s.value("multipliers", json::object()).items()) {
                if (find_measurement(name) == nullptr) {
                    return tl::unexpected("scenario " + sc.name + ": unknown measurement " + name);
                }
                sc.multipliers[name] = m.get<double>();
            }
            sc.preparation_error = s.value("preparation_error", false);
            cfg.scenarios.push_back(std::move(sc));
        }
        return cfg;
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("invalid simulator configuration: ") + e.what());
    }
}

} // namespace oam_pm
