#include "quality.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace sealdd {

using nlohmann::json;

namespace {

// MeasurementId to how its attributes are called in TransQualMeasData, and what the phone calls it.
struct Kind {
    std::string attribute;
    std::string phone; // empty: measured here
};
const std::map<std::string, Kind>& kinds() {
    static const std::map<std::string, Kind> all{
        {"BITRATE", {"BitRate", ""}},
        {"UL_BITRATE", {"BitRateUl", ""}},
        {"DL_BITRATE", {"BitRateDl", ""}},
        {"LATENCY", {"Latency", "latency"}},
        {"JITTER", {"Jitter", "jitter"}},
        {"PACKET_LOSS_RATE", {"PackLossRate", "packetloss"}}};
    return all;
}

double value_of(const std::string& name, const json& value) {
    return name.find("BitRate") != std::string::npos ? read_rate(value).value_or(0)
                                                     : value.get<double>();
}
json written(const std::string& name, double value) {
    return name.find("BitRate") != std::string::npos
               ? json(write_rate(value))
               : json(static_cast<std::int64_t>(std::llround(value)));
}

// Whether `attribute` is one of `kind`: minLatency is of Latency, minLatencyUl is not.
bool is_of(const std::string& attribute, const std::string& kind) {
    for (const std::string head : {"min", "max", "avg", "stdDev"}) {
        if (attribute == head + kind) {
            return true;
        }
    }
    return false;
}

void put_rates(json& data, const std::string& kind, const std::vector<double>& values) {
    const auto [least, most] = std::ranges::minmax(values);
    double sum = 0;
    for (const auto value : values) {
        sum += value;
    }
    const auto average = sum / static_cast<double>(values.size());
    double squares = 0;
    for (const auto value : values) {
        squares += (value - average) * (value - average);
    }
    data["min" + kind] = write_rate(least);
    data["max" + kind] = write_rate(most);
    data["avg" + kind] = write_rate(average);
    data["stdDev" + kind] = write_rate(std::sqrt(squares / static_cast<double>(values.size())));
}

Refusal forbidden(std::string why) {
    return {.status = 403, .why = std::move(why), .where = ""};
}

std::optional<Clock::time_point> time_at(const json& from, const char* name) {
    return sbi_core::parse_rfc3339(from.at(name).get<std::string>());
}

bool is_in(const json& window, Clock::time_point now) {
    const auto start = time_at(window, "startTime");
    const auto stop = time_at(window, "stopTime");
    return start && stop && now >= *start && now < *stop;
}

// The connections that a TransQualMeasSubsc is about.
std::vector<const Connection*> those_of(const json& content, const std::vector<Connection>& all) {
    const auto has = [&](const char* list, const json& value) {
        const auto& values = content.at(list);
        return std::ranges::find(values, value) != values.end();
    };
    std::vector<const Connection*> out;
    for (const auto& one : all) {
        if (!has("appTrafficIds", one.service)) {
            continue;
        }
        bool wanted = false;
        if (content.contains("valUeIdsList")) {
            wanted = has("valUeIdsList", one.names.value("valUeId", json()));
        } else if (content.contains("valUserIdsList")) {
            wanted = has("valUserIdsList", one.names.value("valUserId", json()));
        } else if (content.contains("flows")) {
            wanted = std::ranges::any_of(content.at("flows"), [&](const json& flow) {
                const auto at = read_conn_info(flow);
                return at && at->host == one.from && at->port == one.from_port;
            });
        } else {
            wanted = content.value("allValUesInd", false);
        }
        if (wanted) {
            out.push_back(&one);
        }
    }
    return out;
}

} // namespace

std::optional<double> read_rate(const json& value) {
    std::istringstream text(value.get<std::string>());
    double number = 0;
    std::string unit;
    if (!(text >> number >> unit) || number < 0) {
        return std::nullopt;
    }
    for (const auto& [name, factor] : {std::pair{"bps", 1.0},
                                       std::pair{"Kbps", 1e3},
                                       std::pair{"Mbps", 1e6},
                                       std::pair{"Gbps", 1e9},
                                       std::pair{"Tbps", 1e12}}) {
        if (unit == name) {
            return number * factor;
        }
    }
    return std::nullopt;
}

std::string write_rate(double bits) {
    return std::to_string(std::llround(bits)) + " bps";
}

std::optional<std::pair<std::string, double>> one_value(const json& criteria) {
    if (!criteria.is_object() || criteria.size() != 1) {
        return std::nullopt;
    }
    const auto& name = criteria.begin().key();
    if (std::ranges::none_of(
            kinds(), [&](const auto& kind) { return is_of(name, kind.second.attribute); })) {
        return std::nullopt;
    }
    if (name.find("BitRate") != std::string::npos && !read_rate(criteria.begin().value())) {
        return std::nullopt;
    }
    return std::pair{name, value_of(name, criteria.begin().value())};
}

Quality::Quality(Settings settings, nf_config::StateMap& history, const Relay& relay, Ask ask)
    : settings_(settings), history_state_(history), relay_(relay), ask_(std::move(ask)) {
    for (const auto& [id, text] : history.load()) {
        history_.emplace(id, json::parse(text));
    }
}

std::optional<Refusal> Quality::check(const Services& services,
                                      const std::string& caller,
                                      const json& content,
                                      const std::vector<Connection>& connections) const {
    const auto ids = content.at("appTrafficIds").get<std::vector<std::string>>();
    if (ids.empty() || mine(services, caller, ids).size() != ids.size()) {
        return forbidden("the caller does not act for all of these services");
    }
    if (content.contains("valGroupId") + content.contains("valUeIdsList") +
            content.contains("valUserIdsList") + content.contains("flows") +
            content.contains("crossflows") + content.value("allValUesInd", false) !=
        1) {
        return bad("it is about one of users, phones, flows or all", "/allValUesInd");
    }
    if (content.contains("valGroupId") || content.contains("crossflows")) {
        return forbidden("groups and pairs of flows are not measured here");
    }
    if (content.at("reqs").empty()) {
        return bad("it asks for nothing", "/reqs");
    }
    for (const auto& condition : content.value("measConds", json::array())) {
        if (condition.contains("locArea")) {
            return forbidden("a place is no condition here");
        }
    }
    for (const auto& [name, request] : content.at("reqs").items()) {
        const auto where = "/reqs/" + name;
        for (const auto& what : request.at("measId")) {
            if (!kinds().contains(what.get<std::string>())) {
                return forbidden(what.get<std::string>() + " is not measured here");
            }
        }
        if (request.value("repGranularity", "") == "VAL_GROUP") {
            return forbidden("groups are not known here");
        }
        const auto type = request.value("repType", "PERIODIC");
        if (type != "PERIODIC" && type != "ONE_TIME" && type != "ON_EVENT_DETECTION") {
            return bad("this way to report is not known", where + "/repType");
        }
        if (request.contains("repPeriodicity") &&
            (type != "PERIODIC" || request.at("repPeriodicity") < 1)) {
            return bad("only a periodic report has it, at least 1", where + "/repPeriodicity");
        }
        if (type == "ON_EVENT_DETECTION") {
            const auto sets = request.value("repCriteriaSets", json::object());
            if (sets.empty()) {
                return bad("an event needs criteria", where + "/repCriteriaSets");
            }
            for (const auto& [key, set] : sets.items()) {
                const auto value = one_value(set.at("criteria"));
                if (!value) {
                    return bad("it is not one value that is measured here",
                               where + "/repCriteriaSets/" + key);
                }
                if (std::ranges::none_of(request.at("measId"), [&](const json& what) {
                        return is_of(value->first, kinds().at(what.get<std::string>()).attribute);
                    })) {
                    return bad("its value is not measured", where + "/repCriteriaSets/" + key);
                }
            }
        }
    }
    if (those_of(content, connections).empty()) {
        return Refusal{.status = 403,
                       .why = "there is no connection of these to measure",
                       .where = "NO_TRANS_CONN"};
    }
    return std::nullopt;
}

void Quality::said(const std::string& gpsi, const std::vector<Measured>& measured) {
    const std::lock_guard lock(mutex_);
    for (auto& [id, seen] : seen_) {
        if (!id.starts_with(gpsi + ".")) { // it names the phone, not a flow
            continue;
        }
        for (const auto& one : measured) {
            for (const auto& [name, kind] : kinds()) {
                if (kind.phone.empty() || kind.phone != one.what) {
                    continue;
                }
                // Percent from the phone, tenths of a percent in TS 29.571.
                const auto factor = name == "PACKET_LOSS_RATE" ? 10 : 1;
                for (const auto& [head, value] : {std::pair{"min", one.least},
                                                  std::pair{"max", one.most},
                                                  std::pair{"avg", one.average},
                                                  std::pair{"stdDev", one.deviation}}) {
                    if (value && (factor == 1 || *value <= 100)) {
                        seen.said[head + kind.attribute] = *value * factor;
                    }
                }
            }
        }
    }
}

json Quality::report(const json& request,
                     const std::vector<const Connection*>& about,
                     bool together,
                     bool by_user,
                     Clock::time_point now) const {
    json reports = json::array();
    std::map<std::string, std::vector<double>> values;
    json all_users = json::array();
    json all_ues = json::array();
    const auto add = [&](json data, json users, json ues) {
        json one{{"measId", request.at("measId")},
                 {"timestamp", sbi_core::format_rfc3339(now)},
                 {"measData", std::move(data)}};
        // The YAML refuses both lists in one report.
        if (!ues.empty()) {
            one["valUeIds"] = std::move(ues);
        } else {
            one["valUserIds"] = std::move(users);
        }
        reports.push_back(std::move(one));
    };
    for (const auto* connection : about) {
        const auto seen = seen_.find(connection->id);
        if (seen == seen_.end()) {
            continue;
        }
        json data = json::object();
        for (const auto& [name, value] : seen->second.data.items()) {
            for (const auto& what : request.at("measId")) {
                if (is_of(name, kinds().at(what.get<std::string>()).attribute)) {
                    data[name] = value;
                    values[name].push_back(value_of(name, value));
                }
            }
        }
        if (data.empty()) {
            continue;
        }
        const auto& names = connection->names;
        const bool user = names.contains("valUserId") && (by_user || !names.contains("valUeId"));
        json id = json::array({names.at(user ? "valUserId" : "valUeId")});
        (user ? all_users : all_ues).push_back(id.front());
        if (!together) {
            add(std::move(data), user ? id : json::array(), user ? json::array() : id);
        }
    }
    if (together && !values.empty()) {
        json data = json::object();
        for (const auto& [name, each] : values) {
            if (name.starts_with("stdDev")) {
                continue; // of several it is none of theirs
            }
            double value = name.starts_with("min")   ? std::ranges::min(each)
                           : name.starts_with("max") ? std::ranges::max(each)
                                                     : 0;
            if (name.starts_with("avg")) {
                for (const auto one : each) {
                    value += one / static_cast<double>(each.size());
                }
            }
            data[name] = written(name, value);
        }
        if (all_ues.empty() || all_users.empty()) {
            add(std::move(data), std::move(all_users), std::move(all_ues));
        } else { // some are known by one name, some by the other
            add(data, std::move(all_users), json::array());
            add(std::move(data), json::array(), std::move(all_ues));
        }
    }
    return reports;
}

std::vector<std::string>
Quality::look(const std::vector<Connection>& connections,
              const std::function<std::vector<json>(const Connection&)>& guarantees,
              ue_tracking::Mailbox& mailbox,
              Clock::time_point now) {
    std::vector<std::string> missed;
    std::vector<std::pair<const Connection*, std::string>> to_ask;
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(seen_, [&](const auto& seen) {
            return std::ranges::find(connections, seen.first, &Connection::id) == connections.end();
        });
        for (const auto& one : connections) {
            const auto count = relay_.count(one.id);
            if (!count) {
                continue;
            }
            auto [it, is_new] = seen_.try_emplace(one.id);
            auto& seen = it->second;
            const auto passed = std::chrono::duration<double>(now - seen.at).count();
            if (!is_new && passed > 0) {
                // A connection that was opened again counts from 0.
                const auto rate = [&](std::uint64_t after, std::uint64_t before) {
                    return static_cast<double>(after >= before ? after - before : after) * 8 /
                           passed;
                };
                seen.rates.push_back({.up = rate(count->up, seen.count.up),
                                      .down = rate(count->down, seen.count.down)});
                if (seen.rates.size() > settings_.samples) {
                    seen.rates.pop_front();
                }
            }
            seen.count = *count;
            seen.at = now;
            seen.data = seen.said;
            if (!seen.rates.empty()) {
                std::vector<double> up;
                std::vector<double> down;
                std::vector<double> both;
                for (const auto& sample : seen.rates) {
                    up.push_back(sample.up);
                    down.push_back(sample.down);
                    both.push_back(sample.up + sample.down);
                }
                put_rates(seen.data, "BitRateUl", up);
                put_rates(seen.data, "BitRateDl", down);
                put_rates(seen.data, "BitRate", both);
            }
            bool is_missed = false;
            for (const auto& threshold : guarantees(one)) {
                const auto limit = one_value(threshold.at("measThesh"));
                for (const auto& what : threshold.at("measId")) {
                    const auto kind = kinds().find(what.get<std::string>());
                    if (kind != kinds().end() && !kind->second.phone.empty() &&
                        seen.asked.insert(kind->second.phone).second) {
                        to_ask.emplace_back(&one, kind->second.phone);
                    }
                }
                if (limit && seen.data.contains(limit->first)) {
                    const auto is = value_of(limit->first, seen.data.at(limit->first));
                    // Of a bit rate more is better, of the others less.
                    const bool rate = limit->first.find("BitRate") != std::string::npos;
                    is_missed = is_missed || (rate ? is < limit->second : is > limit->second);
                }
            }
            if (is_missed) {
                missed.push_back(one.id);
            }
            if (!seen.data.empty() && now - seen.kept_at >= settings_.history_every) {
                seen.kept_at = now;
                auto& past = history_[one.id];
                json what = json::array({"BITRATE", "UL_BITRATE", "DL_BITRATE"});
                for (const auto& [name, kind] : kinds()) {
                    if (!kind.phone.empty() &&
                        std::ranges::any_of(seen.said.items(), [&](const auto& item) {
                            return is_of(item.key(), kind.attribute);
                        })) {
                        what.push_back(name);
                    }
                }
                auto reports = past.value("reports", json::array());
                for (auto& fresh :
                     report({{"measId", std::move(what)}}, {&one}, false, false, now)) {
                    fresh.erase("valUeIds"); // the reader says which name it wants
                    fresh.erase("valUserIds");
                    reports.push_back(std::move(fresh));
                }
                while (reports.size() > settings_.history) {
                    reports.erase(reports.begin());
                }
                past = {{"service", one.service},
                        {"names", one.names},
                        {"reports", std::move(reports)}};
                history_state_.put(one.id, past.dump());
            }
        }
        std::erase_if(history_, [&](const auto& past) {
            const auto& reports = past.second.at("reports");
            const bool old =
                reports.empty() ||
                time_at(reports.back(), "timestamp").value_or(now) + settings_.history_lives < now;
            if (old) {
                history_state_.remove(past.first);
            }
            return old;
        });
    }

    std::set<std::string> alive;
    mailbox.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        const std::lock_guard lock(mutex_);
        json news = json::array();
        const auto conditions = reader.content.value("measConds", json::array());
        const bool is_now =
            conditions.empty() || std::ranges::any_of(conditions, [&](const json& condition) {
                const auto windows = condition.value("tmWdws", json::array());
                return windows.empty() || std::ranges::any_of(windows, [&](const json& window) {
                           return is_in(window, now);
                       });
            });
        const bool by_user = reader.content.contains("valUserIdsList");
        const auto about = those_of(reader.content, connections);
        for (const auto& [name, request] : reader.content.at("reqs").items()) {
            const auto key = reader.id + "/" + name;
            alive.insert(key);
            for (const auto& what : request.at("measId")) {
                const auto& phone = kinds().at(what.get<std::string>()).phone;
                for (const auto* one : about) {
                    const auto seen = seen_.find(one->id);
                    if (!phone.empty() && seen != seen_.end() &&
                        seen->second.asked.insert(phone).second) {
                        to_ask.emplace_back(one, phone);
                    }
                }
            }
            if (!is_now ||
                (request.contains("measWindow") && !is_in(request.at("measWindow"), now)) ||
                (request.contains("measExpTime") &&
                 time_at(request, "measExpTime").value_or(now) <= now)) {
                continue;
            }
            const auto type = request.value("repType", "PERIODIC");
            const bool together = request.value("repGranularity", "") == "ALL_VAL_UES";
            auto told = told_.find(key);
            if (type == "ON_EVENT_DETECTION") {
                std::vector<const Connection*> crossed;
                for (const auto& [set_name, set] : request.at("repCriteriaSets").items()) {
                    const auto limit = one_value(set.at("criteria"));
                    const auto direction = set.at("direction").get<std::string>();
                    for (const auto* one : about) {
                        const auto seen = seen_.find(one->id);
                        if (!limit || seen == seen_.end() ||
                            !seen->second.data.contains(limit->first)) {
                            continue;
                        }
                        const bool over =
                            value_of(limit->first, seen->second.data.at(limit->first)) >
                            limit->second;
                        auto at = key;
                        at += "/" + set_name + "/" + one->id;
                        const auto [before, first] = over_.try_emplace(at, over);
                        // The first value crosses nothing.
                        if (!first && before->second != over &&
                            (direction == "CROSSED" || (direction == "ASCENDING") == over)) {
                            crossed.push_back(one);
                        }
                        before->second = over;
                    }
                }
                if (!crossed.empty()) {
                    for (auto& one : report(request, crossed, together, by_user, now)) {
                        news.push_back(std::move(one));
                    }
                }
                continue;
            }
            const std::chrono::seconds every(request.value("repPeriodicity", 60));
            if (told != told_.end() && (type == "ONE_TIME" || now - told->second < every)) {
                continue;
            }
            auto fresh = report(request, about, together, by_user, now);
            if (!fresh.empty()) { // else the values are not there yet
                told_[key] = now;
                for (auto& one : fresh) {
                    news.push_back(std::move(one));
                }
            }
        }
        return news;
    });
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(told_, [&](const auto& told) { return !alive.contains(told.first); });
        std::erase_if(over_, [&](const auto& over) {
            const auto next = alive.upper_bound(over.first);
            return next == alive.begin() || !over.first.starts_with(*std::prev(next) + "/");
        });
    }
    for (const auto& [one, what] : to_ask) {
        ask_(*one, what);
    }
    return missed;
}

std::optional<int> Quality::load(const Connection& one, const std::vector<Connection>& all) const {
    const std::lock_guard lock(mutex_);
    Rate used;
    for (const auto& other : all) {
        const auto seen = seen_.find(other.id);
        if (other.service == one.service && other.owner == one.owner && seen != seen_.end() &&
            !seen->second.rates.empty()) {
            used.up += seen->second.rates.back().up;
            used.down += seen->second.rates.back().down;
        }
    }
    double part = -1;
    for (const auto& [rate, total] :
         {std::pair{used.up, one.total.up}, std::pair{used.down, one.total.down}}) {
        if (total > 0) {
            part = std::max(part, rate / static_cast<double>(total));
        }
    }
    return part < 0 ? std::nullopt
                    : std::optional(std::min(100, static_cast<int>(std::lround(part * 100))));
}

json Quality::reports(const std::vector<std::string>& services,
                      const std::set<std::string>& users,
                      bool by_user) const {
    const std::lock_guard lock(mutex_);
    json out = json::array();
    for (const auto& [id, past] : history_) {
        const auto& names = past.at("names");
        const bool user = names.contains("valUserId") && (by_user || !names.contains("valUeId"));
        if (std::ranges::find(services, past.at("service").get<std::string>()) == services.end() ||
            (!users.empty() &&
             !users.contains(names.value(by_user ? "valUserId" : "valUeId", "")))) {
            continue;
        }
        for (auto one : past.at("reports")) {
            one[user ? "valUserIds" : "valUeIds"] =
                json::array({names.at(user ? "valUserId" : "valUeId")});
            out.push_back(std::move(one));
        }
    }
    return {{"reports", std::move(out)}};
}

} // namespace sealdd
