#include "mbs_policy/decision.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace mbs_policy {
namespace {

using nlohmann::json;

constexpr std::array<const char*, 5> kUnits{"bps", "Kbps", "Mbps", "Gbps", "Tbps"};
constexpr std::uint64_t kMega = 1'000'000;

tl::unexpected<Refusal> invalid(const std::string& why) {
    return tl::unexpected(Refusal{.status = 400, .cause = "INVALID_MBS_SERVICE_INFO", .why = why});
}
tl::unexpected<Refusal> not_authorized(const std::string& why) {
    return tl::unexpected(
        Refusal{.status = 403, .cause = "MBS_SERVICE_INFO_NOT_AUTHORIZED", .why = why});
}

// A rate that the application gives; false: it cannot be read.
bool read(const json& from, const char* name, std::uint64_t& into) {
    if (!from.contains(name)) {
        return true;
    }
    const auto value = bits_per_second(from.at(name).get<std::string>());
    into = value.value_or(0);
    return value.has_value();
}

} // namespace

std::optional<std::uint64_t> bits_per_second(const std::string& bit_rate) {
    const auto space = bit_rate.find(' ');
    if (space == 0 || space == std::string::npos ||
        bit_rate.find_first_not_of("0123456789.") != space) {
        return std::nullopt;
    }
    const auto unit = std::ranges::find(kUnits, bit_rate.substr(space + 1));
    if (unit == kUnits.end()) {
        return std::nullopt;
    }
    try {
        std::size_t used = 0;
        const auto value = std::stod(bit_rate.substr(0, space), &used) *
                           std::pow(1000.0, static_cast<double>(unit - kUnits.begin()));
        return used == space && value < 1e18
                   ? std::optional(static_cast<std::uint64_t>(std::llround(value)))
                   : std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::string bit_rate(std::uint64_t bits_per_second) {
    std::size_t unit = 0;
    while (unit + 1 < kUnits.size() && bits_per_second >= 1000 && bits_per_second % 1000 == 0) {
        bits_per_second /= 1000;
        ++unit;
    }
    return std::to_string(bits_per_second) + " " + kUnits.at(unit);
}

bool is_guaranteed(int five_qi) {
    return (five_qi >= 1 && five_qi <= 4) || (five_qi >= 65 && five_qi <= 67) ||
           (five_qi >= 71 && five_qi <= 76) || (five_qi >= 82 && five_qi <= 90);
}

tl::expected<std::vector<Quality>, std::string> parse_qualities(const json& setting) {
    std::vector<Quality> out;
    std::set<std::string> names;
    std::set<std::string> types;
    try {
        for (const auto& one : setting) {
            Quality quality{.name = one.at("name").get<std::string>(),
                            .media_types = one.value("media_types", std::vector<std::string>{}),
                            .five_qi = one.at("five_qi").get<int>(),
                            .priority = one.at("priority").get<int>(),
                            .guaranteed = static_cast<std::uint64_t>(
                                std::llround(one.value("guaranteed_mbit_per_s", 0.0) * kMega)),
                            .most = static_cast<std::uint64_t>(
                                std::llround(one.at("max_mbit_per_s").get<double>() * kMega))};
            if (quality.name.empty() || !names.insert(quality.name).second) {
                return tl::unexpected("each quality needs a name of its own");
            }
            if (quality.five_qi < 1 || quality.five_qi > 254 || quality.priority < 1 ||
                quality.priority > 15) {
                return tl::unexpected(quality.name + ": five_qi is 1 to 254, priority 1 to 15");
            }
            if (quality.most == 0 || quality.guaranteed > quality.most) {
                return tl::unexpected(quality.name +
                                      ": max_mbit_per_s is more than 0 and not less than "
                                      "guaranteed_mbit_per_s");
            }
            for (const auto& type : quality.media_types) {
                if (!types.insert(type).second) {
                    return tl::unexpected("two qualities are for " + type);
                }
            }
            out.push_back(std::move(quality));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    return out;
}

Rules rules_of(const json& settings) {
    auto qualities = parse_qualities(settings.at("mbs_qualities"));
    if (!qualities.has_value()) {
        throw std::runtime_error("mbs_qualities: " + qualities.error());
    }
    const auto most = settings.at("mbs_session_max_mbit_per_s").get<double>();
    if (most < 0) {
        throw std::runtime_error("mbs_session_max_mbit_per_s must not be negative");
    }
    return {.qualities = *std::move(qualities),
            .most_of_session = static_cast<std::uint64_t>(std::llround(most * kMega))};
}

tl::expected<json, Refusal> decide(const Rules& rules, const json& service_info) {
    const auto quality_for = [&](const auto& wanted) -> const Quality* {
        const auto it = std::ranges::find_if(rules.qualities, wanted);
        return it == rules.qualities.end() ? nullptr : &*it;
    };
    json pcc = json::object();
    json qos = json::object();
    std::uint64_t sum = 0;
    int precedence = 0;
    for (const auto& [key, component] : service_info.at("mbsMediaComps").items()) {
        if (component.is_null()) { // removed
            continue;
        }
        const auto number = std::to_string(component.at("mbsMedCompNum").template get<int>());
        int five_qi = 0;
        std::uint64_t guaranteed = 0;
        std::uint64_t most = 0;
        json decision{{"mbsQosId", "qos-" + number}};
        const auto asked = component.value("mbsQoSReq", json::object());
        const auto media = component.value("mbsMediaInfo", json::object());
        if (asked.contains("5qi")) { // the application knows what it needs
            five_qi = asked.at("5qi").template get<int>();
            if (!read(asked, "guarBitRate", guaranteed) || !read(asked, "maxBitRate", most)) {
                return invalid("component " + number + ": a bit rate cannot be read");
            }
            for (const char* name : {"reqMbsArp", "averWindow"}) {
                if (asked.contains(name)) {
                    decision[name == std::string("reqMbsArp") ? "arp" : name] = asked.at(name);
                }
            }
        } else {
            const Quality* quality = nullptr;
            if (component.contains("qosRef")) {
                quality = quality_for(
                    [&](const Quality& one) { return component.at("qosRef") == one.name; });
            } else if (media.contains("mbsMedType")) {
                const auto type = media.at("mbsMedType").template get<std::string>();
                quality = quality_for([&](const Quality& one) {
                    return std::ranges::find(one.media_types, type) != one.media_types.end();
                });
            }
            if (quality == nullptr) {
                return invalid("component " + number + ": the operator has no such quality");
            }
            five_qi = quality->five_qi;
            guaranteed = quality->guaranteed;
            most = quality->most;
            std::uint64_t wanted = 0;
            std::uint64_t least = 0;
            if (!read(media, "maxReqMbsBwDl", wanted) || !read(media, "minReqMbsBwDl", least)) {
                return invalid("component " + number + ": a bit rate cannot be read");
            }
            if (std::max(wanted, least) > quality->most) {
                return not_authorized("component " + number + ": " + quality->name + " has " +
                                      bit_rate(quality->most) + " at most");
            }
            most = wanted != 0 ? wanted : most;
            guaranteed = least != 0 ? least : std::min(guaranteed, most);
            decision["arp"] = {{"priorityLevel", quality->priority},
                               {"preemptCap", "NOT_PREEMPT"},
                               {"preemptVuln", "PREEMPTABLE"}};
        }
        if (is_guaranteed(five_qi)) {
            guaranteed = guaranteed != 0 ? guaranteed : most;
            most = most != 0 ? most : guaranteed;
            if (most == 0) {
                return invalid("component " + number + ": 5QI " + std::to_string(five_qi) +
                               " needs a bit rate");
            }
            decision["gbrDl"] = bit_rate(guaranteed);
        }
        if (guaranteed > most && most != 0) {
            return invalid("component " + number + ": it guarantees more than its maximum");
        }
        decision["5qi"] = five_qi;
        if (most != 0) {
            decision["mbrDl"] = bit_rate(most);
        }
        sum += most;
        json rule{{"mbsPccRuleId", "rule-" + number},
                  {"precedence", ++precedence},
                  {"refMbsQosDec", json::array({"qos-" + number})}};
        if (component.contains("mbsFlowDescs")) {
            rule["mbsDlIpFlowInfo"] = component.at("mbsFlowDescs");
        }
        pcc["rule-" + number] = std::move(rule);
        qos["qos-" + number] = std::move(decision);
    }
    if (pcc.empty()) {
        return invalid("the service has no component");
    }
    json out{{"mbsPccRules", std::move(pcc)}, {"mbsQosDecs", std::move(qos)}};
    std::uint64_t whole = 0;
    if (!read(service_info, "mbsSessionAmbr", whole)) {
        return invalid("mbsSessionAmbr cannot be read");
    }
    if (rules.most_of_session != 0 && std::max(whole, sum) > rules.most_of_session) {
        return not_authorized("a session has " + bit_rate(rules.most_of_session) + " at most");
    }
    if (whole != 0 || sum != 0) {
        out["authMbsSessAmbr"] = bit_rate(whole != 0 ? whole : sum);
    }
    return out;
}

} // namespace mbs_policy
