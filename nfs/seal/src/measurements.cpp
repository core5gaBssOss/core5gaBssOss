#include "measurements.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>

namespace seal {

using nlohmann::json;
using std::chrono::seconds;

namespace {

// What the core measures: MeasurementDataType, and its attribute in MeasurementData.
constexpr std::array<std::pair<const char*, const char*>, 4> kMeasured{
    {{"AVG_DATA_RATE", "avgDataRate"},
     {"MAX_DATA_RATE", "maxDataRate"},
     {"AVG_DL_TRAFFIC_VOLUME", "avrDlTrafficVol"},
     {"AVG_UL_TRAFFIC_VOLUME", "avrUlTrafficVol"}}};
constexpr std::array kWho{"valUeIds", "valGroupId", "valStreamIds"};
constexpr const char* kTop = "maxDataRate";
constexpr seconds kAgain{5};

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}
std::optional<double> number_of(const json& value) {
    return value.is_string() ? bits_per_second(value.get<std::string>())
                             : std::optional(value.get<double>());
}
json as(const std::string& attribute, double value) {
    return attribute.ends_with("Rate") ? json(std::to_string(std::llround(value)) + " bps")
                                       : json(std::llround(value));
}
json types_of(const json& content) {
    if (content.contains("measReqs")) {
        return content.at("measReqs").at("measDataTypes");
    }
    json all = json::array();
    for (const auto& [type, _] : kMeasured) {
        all.push_back(type);
    }
    return all;
}
const char* attribute_of(const json& type) {
    const auto* const it =
        std::ranges::find_if(kMeasured, [&](const auto& one) { return type == one.first; });
    return it == kMeasured.end() ? nullptr : it->second;
}
std::int64_t in_seconds(Clock::time_point when) {
    return std::chrono::duration_cast<seconds>(when.time_since_epoch()).count();
}

} // namespace

std::optional<double> bits_per_second(const std::string& bit_rate) {
    double number = 0;
    const auto* const end = bit_rate.data() + bit_rate.size();
    const auto read = std::from_chars(bit_rate.data(), end, number);
    const std::string unit(read.ptr, end);
    double factor = 1;
    for (const char* known : {" bps", " Kbps", " Mbps", " Gbps", " Tbps"}) {
        if (unit == known && read.ec == std::errc{} && number >= 0) {
            return number * factor;
        }
        factor *= 1000;
    }
    return std::nullopt;
}

json measured(const json& analytics) {
    std::map<std::string, double> sums;
    const auto add = [&](const json& from, const char* name, const char* attribute) {
        if (!from.contains(name)) {
            return;
        }
        const auto value = number_of(from.at(name)).value_or(0);
        auto& sum = sums[attribute];
        sum = std::string(attribute) == kTop ? std::max(sum, value) : sum + value;
    };
    for (const auto& info : analytics.value("dnPerfInfos", json::array())) {
        for (const auto& performance : info.value("dnPerf", json::array())) {
            const auto data = performance.value("perfData", json::object());
            add(data, "avgTrafficRate", "avgDataRate");
            add(data, "maxTrafficRate", kTop);
        }
    }
    for (const auto& info : analytics.value("ueCommInfos", json::array())) {
        const auto traffic = info.value("trafChar", json::object());
        add(traffic, "dlVol", "avrDlTrafficVol");
        add(traffic, "ulVol", "avrUlTrafficVol");
    }
    json out = json::object();
    for (const auto& [attribute, sum] : sums) {
        out[attribute] = as(attribute, sum);
    }
    return out;
}

json together(const std::vector<json>& phones) {
    json out = json::object();
    for (const auto& [_, attribute] : kMeasured) {
        double sum = 0;
        double top = 0;
        int count = 0;
        for (const auto& phone : phones) {
            if (phone.contains(attribute)) {
                const auto value = number_of(phone.at(attribute)).value_or(0);
                sum += value;
                top = std::max(top, value);
                ++count;
            }
        }
        if (count > 0) {
            out[attribute] = as(attribute, std::string(attribute) == kTop ? top : sum / count);
        }
    }
    return out;
}

tl::expected<std::string, Refusal> NefMeasures::order(const std::string& gpsi) {
    json events = json::array();
    for (const char* event : {"DN_PERFORMANCE", "UE_COMM"}) {
        events.push_back({{"analyEvent", event}, {"tgtUe", {{"gpsi", gpsi}}}});
    }
    return nef_.create(
        "subscriptions",
        {{"analyEventsSubs", std::move(events)},
         {"analyRepInfo", {{"notifMethod", "PERIODIC"}, {"repPeriod", every_.count()}}},
         {"notifUri", callback_ + "/" + gpsi},
         {"notifId", gpsi},
         {"suppFeat", "402"}}); // Ue_Communication (2), DN_Performance (11)
}

json NefMeasures::ask(const std::string& gpsi) {
    json out = json::object();
    for (const auto& [event, feature] :
         {std::pair{"DN_PERFORMANCE", "400"}, std::pair{"UE_COMM", "2"}}) {
        const auto answer =
            nef_.send("POST",
                      nef_.mine() + "fetch",
                      {{"analyEvent", event}, {"tgtUe", {{"gpsi", gpsi}}}, {"suppFeat", feature}});
        if (answer.has_value() && answer->status == 200) { // 204: it has no data
            if (const auto data = json::parse(answer->body, nullptr, false); data.is_object()) {
                out.update(measured(data));
            }
        }
    }
    return out;
}

// Table 7.4.2.4.2.6-1 NOTE 2: data is of the last 5 minutes.
Measures::Measures(seconds every) : fresh_(std::max(seconds(300), 2 * every)) {}

void Measures::note(const std::string& gpsi, const json& measurement, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    std::erase_if(known_, [&](const auto& one) { return now - one.second.second > fresh_; });
    for (const auto& [attribute, value] : measurement.items()) {
        known_[{gpsi, attribute}] = {value, now};
    }
}

json Measures::of(const std::string& gpsi, Clock::time_point now) const {
    json out = json::object();
    const std::lock_guard lock(mutex_);
    for (const auto& [_, attribute] : kMeasured) {
        const auto it = known_.find({gpsi, attribute});
        if (it != known_.end() && now - it->second.second <= fresh_) {
            out[attribute] = it->second.first;
        }
    }
    return out;
}

std::optional<Refusal> Watching::check(json& content) const {
    if (std::ranges::count_if(kWho, [&](const char* who) { return content.contains(who); }) != 1) {
        return bad("it is for users or for a group", "/valUeIds");
    }
    if (content.contains("valStreamIds")) {
        return bad("there are no streams", "/valStreamIds");
    }
    const auto types = types_of(content);
    if (std::ranges::none_of(types, [](const json& type) { return attribute_of(type); })) {
        return Refusal{.status = 403, .why = "the core measures none of these", .where = ""};
    }
    const auto measuring = content.value("measReqs", json::object());
    for (const char* name : {"measAggrGranWnd", "measPeriod"}) {
        if (measuring.contains(name)) {
            return bad("the operator sets how it is measured", std::string("/measReqs/") + name);
        }
    }
    auto& reporting = content["reportReqs"];
    if (reporting.is_null()) {
        reporting = {{"reportingMode", "PERIODIC"}, {"reportingPeriod", every_.count()}};
    }
    const auto wrong = [](const char* name) {
        return bad("it is missing or cannot be used", std::string("/reportReqs/") + name);
    };
    const auto usable = [](const json& data) {
        return std::ranges::all_of(data.items(), [](const auto& one) {
            return number_of(one.value()).has_value() &&
                   std::ranges::any_of(
                       kMeasured, [&](const auto& known) { return one.key() == known.second; });
        });
    };
    const auto mode = reporting.at("reportingMode").get<std::string>();
    if (mode == "PERIODIC") {
        if (reporting.value("reportingPeriod", 0) <= 0) {
            return wrong("reportingPeriod");
        }
        reporting["reportingPeriod"] = std::max<std::int64_t>(
            every_.count(), reporting.at("reportingPeriod").get<std::int64_t>());
    } else if (mode == "ON_EVENT_DETECTION") {
        const auto thresholds = reporting.value("reportingThrs", json::array());
        if (thresholds.empty() || !std::ranges::all_of(thresholds, [&](const json& one) {
                const auto direction = one.at("thrDirection");
                return usable(one.at("measThrValues")) &&
                       (direction == "ASCENDING" || direction == "DESCENDING" ||
                        direction == "CROSSED");
            })) {
            return wrong("reportingThrs");
        }
    } else if (mode != "ONE_TIME" || !reporting.value("immRep", false)) {
        return wrong("reportingMode");
    }
    const auto ending = reporting.value("repTerminMode", "USER_TRIGGERED");
    if (ending == "TIME_TRIGGERED" && reporting.value("expirationTimer", 0) <= 0) {
        return wrong("expirationTimer");
    }
    if (ending == "EVENT_TRIGGERED_NUM_REPORTS_REACHED" && reporting.value("maxNumRep", 0) <= 0) {
        return wrong("maxNumRep");
    }
    if (ending == "EVENT_TRIGGERED_MEAS_THR_REACHED" &&
        (!reporting.contains("termThr") || !usable(reporting.at("termThr")))) {
        return wrong("termThr");
    }
    if (mode != "ONE_TIME" && content.value("notifUri", std::string{}).empty()) {
        return bad("where the reports go is missing", "/notifUri");
    }
    if (content.contains("suppFeat")) {
        // Table 7.4.2.6-1: UpdateSupport (3).
        const auto asked = content.at("suppFeat").get<std::string>();
        const auto digit =
            asked.empty() ? 0 : std::stoi(asked.substr(asked.size() - 1), nullptr, 16);
        content["suppFeat"] = (digit & 4) != 0 ? "4" : "0";
    }
    // Of features that are not offered, and of answers only.
    for (const char* name : {"valServId", "monProfId", "reqTestNotif", "wsNotifCfg", "monRep"}) {
        content.erase(name);
    }
    return std::nullopt;
}

Who Watching::who(const json& content) const {
    return {.group = content.value("valGroupId", std::string{}),
            .users = content.value("valUeIds", json::array())};
}

Clock::time_point Watching::until(const json& content) const {
    const auto& reporting = content.at("reportReqs");
    return reporting.value("repTerminMode", std::string{}) == "TIME_TRIGGERED"
               ? Clock::now() + seconds(reporting.at("expirationTimer").get<std::int64_t>())
               : Clock::time_point::max();
}

Due due(const json& content, const json& notes, const json& data, Clock::time_point now) {
    const auto& reporting = content.at("reportReqs");
    Due out;
    out.notes = notes.is_null() ? json{{"told", 0}, {"last", in_seconds(now)}} : notes;
    if (data.empty()) {
        return out;
    }
    if (reporting.at("reportingMode") == "PERIODIC") {
        const auto next = out.notes.at("last").get<std::int64_t>() +
                          reporting.at("reportingPeriod").get<std::int64_t>();
        if (in_seconds(now) >= next) {
            out.report = true;
            // The rhythm stays, also after a pause.
            const auto period = reporting.at("reportingPeriod").get<std::int64_t>();
            out.notes["last"] = next + (in_seconds(now) - next) / period * period;
        }
    } else {
        // On which side of each value the measurement was the last time.
        const auto before = out.notes.value("above", json::object());
        auto& above = out.notes["above"];
        above = before;
        const auto thresholds = reporting.at("reportingThrs");
        for (std::size_t i = 0; i < thresholds.size(); ++i) {
            const auto& direction = thresholds[i].at("thrDirection");
            for (const auto& [attribute, limit] : thresholds[i].at("measThrValues").items()) {
                if (!data.contains(attribute)) {
                    continue;
                }
                const auto name = std::to_string(i) + attribute;
                const bool now_above = *number_of(data.at(attribute)) >= *number_of(limit);
                const bool first = !before.contains(name);
                if (first ? direction == (now_above ? "ASCENDING" : "DESCENDING")
                          : before.at(name) != now_above &&
                                direction != (now_above ? "DESCENDING" : "ASCENDING")) {
                    out.report = true;
                }
                above[name] = now_above;
            }
        }
    }
    const auto ending = reporting.value("repTerminMode", std::string{});
    if (ending == "EVENT_TRIGGERED_MEAS_THR_REACHED") {
        const auto limits = reporting.at("termThr");
        const auto reached = [&](const auto& one) {
            return data.contains(one.key()) &&
                   *number_of(data.at(one.key())) >= *number_of(one.value());
        };
        const auto items = limits.items();
        out.last = reporting.value("termThrMode", "ANY_REACHED") == "ALL_REACHED"
                       ? std::all_of(items.begin(), items.end(), reached)
                       : std::any_of(items.begin(), items.end(), reached);
        out.report = out.report || out.last;
    }
    if (out.report) {
        const auto told = out.notes.at("told").get<std::int64_t>() + 1;
        out.notes["told"] = told;
        out.last = out.last || (ending == "EVENT_TRIGGERED_NUM_REPORTS_REACHED" &&
                                told >= reporting.at("maxNumRep").get<std::int64_t>());
    }
    return out;
}

namespace {

json report_of(const json& content,
               const std::vector<UserPhone>& users,
               const std::function<json(const std::string& gpsi)>& measurement,
               Clock::time_point now) {
    std::vector<json> phones;
    json known = json::array();
    for (const auto& user : users) {
        phones.push_back(user.gpsi.empty() ? json::object() : measurement(user.gpsi));
        if (!phones.back().empty()) {
            known.push_back(user.user);
        }
    }
    json data = json::object();
    json failures = json::array();
    const auto all = together(phones);
    for (const auto& type : types_of(content)) {
        const auto* const attribute = attribute_of(type);
        if (attribute != nullptr && all.contains(attribute)) {
            data[attribute] = all.at(attribute);
        }
        json without = json::array();
        for (std::size_t i = 0; i < users.size(); ++i) {
            if (attribute == nullptr || !phones[i].contains(attribute)) {
                without.push_back(users[i].user);
            }
        }
        if (!without.empty()) {
            failures.push_back({{"valUeIds", std::move(without)},
                                {"failureReason", "DATA_NOT_AVAILABLE"},
                                {"measDataType", type}});
        }
    }
    if (data.empty()) {
        return nullptr;
    }
    json out{{"measData", std::move(data)}, {"timestamp", sbi_core::format_rfc3339(now)}};
    if (content.contains("valGroupId")) {
        out["valGroupId"] = content.at("valGroupId");
    } else {
        out["valUeIds"] = std::move(known);
    }
    if (!failures.empty()) {
        out["failureRep"] = std::move(failures);
    }
    return out;
}

} // namespace

json Monitor::report(const std::string& caller, const json& content) const {
    const auto services = services_();
    const auto users =
        users_of(*services, groups_, caller, services_of(*services, caller), kind_.who(content));
    const auto now = Clock::now();
    return users.has_value() ? report_of(
                                   content,
                                   *users,
                                   [&](const std::string& gpsi) { return measures_.of(gpsi, now); },
                                   now)
                             : json();
}

tl::expected<json, Refusal> Monitor::once(const std::string& caller, json content) {
    if (auto wrong = kind_.check(content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto services = services_();
    const auto mine = services_of(*services, caller);
    if (mine.empty()) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller acts for no service", .where = ""});
    }
    const auto users = users_of(*services, groups_, caller, mine, kind_.who(content));
    if (!users.has_value()) {
        return tl::make_unexpected(users.error());
    }
    const auto now = Clock::now();
    auto out = report_of(
        content,
        *users,
        [&](const std::string& gpsi) {
            auto known = measures_.of(gpsi, now);
            return known.empty() ? orders_.ask(gpsi) : known;
        },
        now);
    if (out.is_null()) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "nothing is measured of them", .where = ""});
    }
    return out;
}

void Monitor::send(Clock::time_point now) {
    std::erase_if(not_before_, [&](const auto& one) { return one.second <= now; });
    for (const auto& one : standing_.all()) {
        if (not_before_.contains(one.id)) {
            continue;
        }
        auto news = report(one.owner, one.content);
        const auto what =
            due(one.content, one.notes, news.is_null() ? json::object() : news.at("measData"), now);
        if (what.report && !deliver_(one.owner, one.content.at("notifUri"), news)) {
            not_before_[one.id] = now + kAgain;
            continue;
        }
        if (what.last) {
            static_cast<void>(standing_.end(one.owner, one.id));
        } else if (what.notes != one.notes) {
            standing_.note(one.id, what.notes);
        }
    }
}

} // namespace seal
