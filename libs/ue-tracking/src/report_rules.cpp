#include "ue_tracking/report_rules.hpp"

#include "sbi_core/datetime.hpp"

namespace ue_tracking {

using nlohmann::json;

tl::expected<Rules, std::string> parse_rules(const json& reporting) {
    Rules out;
    if (reporting.is_null()) {
        return out;
    }
    for (const char* name : {"sampRatio",
                             "partitionCriteria",
                             "grpRepTime",
                             "notifFlag",
                             "notifFlagInstruct",
                             "mutingSetting"}) {
        if (reporting.contains(name)) {
            return tl::make_unexpected(std::string(name) + " is not supported");
        }
    }
    out.at_once = reporting.value("immRep", false);
    out.most = reporting.value("maxReportNbr", std::int64_t{0});
    out.period = std::chrono::seconds(reporting.value("repPeriod", 0));
    const auto method =
        reporting.value("notifMethod", out.period.count() > 0 ? "PERIODIC" : "ON_EVENT_DETECTION");
    if (method == "PERIODIC") {
        out.when = Rules::When::Period;
        if (out.period.count() < 1) {
            return tl::make_unexpected("repPeriod is needed for periodic reports");
        }
    } else if (method == "ONE_TIME") {
        out.when = Rules::When::Once;
        out.most = 1;
    } else if (method != "ON_EVENT_DETECTION") {
        return tl::make_unexpected("notifMethod: " + method + " is not known");
    }
    if (reporting.contains("monDur")) {
        out.until = sbi_core::parse_rfc3339(reporting.at("monDur").get<std::string>());
        if (!out.until.has_value() || *out.until <= Clock::now()) {
            return tl::make_unexpected("monDur is not a time to come");
        }
    }
    return out;
}

} // namespace ue_tracking
