#include "rating_evidence.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <utility>

#include "charging_engine.hpp"
#include "unit_pooling.hpp"

namespace chf {

using nlohmann::json;

namespace {

void add_grant(SettlementInputs& to, const SettlementInputs& from) {
    to.reserved += from.reserved;
    to.granted_volume += from.granted_volume;
    to.granted_service_units += from.granted_service_units;
    to.granted_time += from.granted_time;
}

void add_usage(SettlementInputs& to, double volume, double service_units, double time) {
    to.used_volume += volume;
    to.used_service_units += service_units;
    to.used_time += time;
}

void add_usage(SettlementInputs& to, const Units& used) {
    add_usage(to,
              static_cast<double>(used.volume),
              static_cast<double>(used.service_units),
              static_cast<double>(used.time));
}

json snapshot(const SettlementInputs& in) {
    json out{{"reservedTotal", in.reserved},
             {"grantedVolume", in.granted_volume},
             {"grantedServiceUnits", in.granted_service_units},
             {"grantedTime", in.granted_time},
             {"usedVolume", in.used_volume},
             {"usedServiceUnits", in.used_service_units},
             {"usedTime", in.used_time},
             {"poolOctetsPerSecond", in.pool_octets_per_second},
             {"poolOctetsPerServiceUnit", in.pool_octets_per_service_unit}};
    if (in.charged_part != 1.0) {
        out["chargedPart"] = in.charged_part;
    }
    if (in.free_below > 0.0) {
        out["freeBelow"] = in.free_below;
    }
    if (in.included > 0.0) {
        out["included"] = in.included;
        out["includedUnit"] = in.included_unit;
    }
    if (!in.share_to.empty()) {
        out["share"] = in.share;
        out["shareTo"] = in.share_to;
    }
    if (in.rating_group.has_value()) {
        out["ratingGroup"] = *in.rating_group;
    }
    return out;
}

SettlementInputs from_snapshot(const json& in) {
    return {.rating_group = in.contains("ratingGroup")
                                ? std::optional(in.at("ratingGroup").get<std::int64_t>())
                                : std::nullopt,
            .reserved = in.at("reservedTotal").get<double>(),
            .granted_volume = in.at("grantedVolume").get<double>(),
            .granted_service_units = in.at("grantedServiceUnits").get<double>(),
            .granted_time = in.at("grantedTime").get<double>(),
            .used_volume = in.at("usedVolume").get<double>(),
            .used_service_units = in.at("usedServiceUnits").get<double>(),
            .used_time = in.at("usedTime").get<double>(),
            .pool_octets_per_second = in.at("poolOctetsPerSecond").get<double>(),
            .pool_octets_per_service_unit = in.at("poolOctetsPerServiceUnit").get<double>(),
            .charged_part = in.value("chargedPart", 1.0),
            .free_below = in.value("freeBelow", 0.0),
            .share = in.value("share", 0.0),
            .share_to = in.value("shareTo", ""),
            .included = in.value("included", 0.0),
            .included_unit = in.value("includedUnit", ""),
            .holds = {}};
}

} // namespace

std::vector<SettlementInputs> settlement_parts(const SessionGrants& grants, const UsedUnits& used) {
    auto whole = grants.total;
    add_usage(whole, used);
    SettlementInputs granted;
    for (const auto& group : grants.groups) {
        add_grant(granted, group);
    }
    Units counted;
    for (const auto& [rating_group, units] : used.groups) {
        counted.volume += units.volume;
        counted.service_units += units.service_units;
        counted.time += units.time;
    }
    if (grants.groups.empty() || std::abs(granted.reserved - whole.reserved) > 0.5e-6 ||
        counted.volume != used.volume || counted.service_units != used.service_units ||
        counted.time != used.time) {
        return {whole};
    }
    auto parts = grants.groups;
    const auto find = [&parts](auto&& is) {
        const auto it = std::find_if(parts.begin(), parts.end(), is);
        return it != parts.end() ? &*it : nullptr;
    };
    for (const auto& [rating_group, units] : used.groups) {
        auto* part = find([&, rg = rating_group](const auto& p) { return p.rating_group == rg; });
        if (part == nullptr) {
            part = find([](const auto& p) {
                return p.pool_octets_per_second > 0.0 || p.pool_octets_per_service_unit > 0.0;
            });
        }
        if (part != nullptr) {
            add_usage(*part, units);
        } else if (units.volume + units.service_units + units.time > 0) {
            spdlog::warn("chf: rating group {} was used without a grant, it is not charged",
                         rating_group);
        }
    }
    return parts;
}

double settlement_amount(const std::vector<SettlementInputs>& parts) {
    double sum = 0.0;
    for (const auto& part : parts) {
        sum += settlement_amount(part);
    }
    return std::round(sum * 1e6) / 1e6; // each has 6 decimals (ADR-0867), their sum too
}

std::vector<Share> shares_of(const std::vector<SettlementInputs>& parts) {
    std::map<std::string, double> sums;
    for (const auto& part : parts) {
        if (!part.share_to.empty() && part.share > 0.0) {
            sums[part.share_to] += settlement_amount(part) * part.share;
        }
    }
    std::vector<Share> out;
    for (const auto& [to, sum] : sums) {
        if (const auto amount = std::round(sum * 1e6) / 1e6; amount > 0.0) {
            out.push_back({.person = to, .amount = amount});
        }
    }
    return out;
}

namespace {

double used_of(const SettlementInputs& in) {
    return in.included_unit == "octets"    ? in.used_volume
           : in.included_unit == "seconds" ? in.used_time
                                           : in.used_service_units;
}

} // namespace

double included_used(const SettlementInputs& in) {
    if (in.included <= 0.0 || in.used_time < in.free_below) {
        return 0.0;
    }
    // What costs nothing (ADR-1003) does not use up the included amount either.
    return std::round(std::min(in.included, used_of(in)) * in.charged_part);
}

std::vector<SettlementInputs> all_included_used(const SessionGrants& grants) {
    auto parts = grants.groups;
    for (auto& part : parts) {
        part.used_volume = part.used_service_units = part.used_time = part.included;
        part.free_below = 0.0;
    }
    return parts;
}

std::vector<IncludedHold> included_debits(const std::vector<SettlementInputs>& parts) {
    std::vector<IncludedHold> out;
    for (const auto& part : parts) {
        double left = included_used(part);
        for (const auto& hold : part.holds) {
            const double here = std::min(left, hold.units);
            left -= here;
            out.push_back({hold.bucket, here});
        }
    }
    return out;
}

std::vector<ClosingShare> closing_shares(const std::vector<SettlementInputs>& parts,
                                         const UsedUnits& used) {
    std::map<std::int64_t, ClosingShare> shares;
    std::int64_t volume = 0;
    for (const auto& [rating_group, units] : used.groups) {
        volume += units.volume;
        if (units.volume > 0 || units.service_units > 0 || units.time > 0) {
            shares[rating_group].volume = units.volume;
        }
    }
    for (const auto& part : parts) {
        if (!part.rating_group.has_value()) {
            return {}; // the whole session at one price
        }
        if (const auto cost = settlement_amount(part); cost > 0.0) {
            shares[*part.rating_group].cost += cost;
        }
    }
    if (volume != used.volume) {
        return {};
    }
    std::vector<ClosingShare> out;
    for (auto& [rating_group, share] : shares) {
        share.rating_group = rating_group;
        out.push_back(share);
    }
    return out;
}

std::vector<CdrRecord> closing_cdrs(const CdrRecord& last,
                                    const std::vector<ClosingShare>& shares) {
    if (shares.empty()) {
        return {last};
    }
    std::vector<CdrRecord> out;
    for (const auto& share : shares) {
        auto cdr = last;
        cdr.rating_group = share.rating_group;
        cdr.used_total_volume.reset();
        cdr.reserved_cost.reset();
        cdr.reserved_cost_currency.reset();
        if (share.volume > 0) {
            cdr.used_total_volume = share.volume;
        }
        if (share.cost > 0.0) {
            cdr.reserved_cost = share.cost;
            cdr.reserved_cost_currency = last.reserved_cost_currency;
        }
        out.push_back(std::move(cdr));
    }
    return out;
}

double settlement_amount(const SettlementInputs& in) {
    if (in.used_time < in.free_below) {
        return 0.0;
    }
    double volume = in.used_volume;
    double service_units = in.used_service_units;
    double time = in.used_time;
    if (in.included > 0.0) { // ADR-1006
        auto& used = in.included_unit == "octets"    ? volume
                     : in.included_unit == "seconds" ? time
                                                     : service_units;
        used = std::max(0.0, used - in.included);
    }
    if (in.pool_octets_per_second > 0.0 || in.pool_octets_per_service_unit > 0.0) {
        UnitPooling pooling;
        if (in.pool_octets_per_second > 0.0) {
            pooling.octets_per_second = in.pool_octets_per_second;
        }
        if (in.pool_octets_per_service_unit > 0.0) {
            pooling.octets_per_service_unit = in.pool_octets_per_service_unit;
        }
        // Drawn from the volume allowance, so not proportioned on their own as well.
        volume = pooled_used_volume(pooling, volume, service_units, time);
        service_units = 0.0;
        time = 0.0;
    }
    const auto cost = proportional_debit(in.reserved,
                                         in.granted_volume,
                                         volume,
                                         in.granted_service_units,
                                         service_units,
                                         in.granted_time,
                                         time);
    return in.charged_part == 1.0 ? cost : std::round(cost * in.charged_part * 1e6) / 1e6;
}

RatingDecisionRecord settlement_decision(const std::string& charging_data_ref,
                                         const std::string& supi,
                                         const std::vector<SettlementInputs>& parts,
                                         double amount,
                                         const std::optional<std::string>& currency) {
    RatingDecisionRecord out{};
    out.chargingDataRef = charging_data_ref;
    out.subscriberIdentifier = supi;
    out.tariffId = kSettlementRule;
    out.ruleFiredId = kSettlementRule;
    out.ratedAmount = amount;
    out.currency = currency;
    if (parts.size() == 1) {
        out.inputSnapshot = snapshot(parts.front());
    } else {
        SettlementInputs sum;
        json groups = json::array();
        for (const auto& part : parts) {
            add_grant(sum, part);
            add_usage(sum, part.used_volume, part.used_service_units, part.used_time);
            groups.push_back(snapshot(part));
        }
        out.inputSnapshot = snapshot(sum);
        out.inputSnapshot["ratingGroups"] = std::move(groups);
    }
    out.inputSnapshot["chargingDataRef"] = charging_data_ref;
    return out;
}

std::optional<json> rate_again(const std::vector<json>& decisions) {
    if (decisions.empty()) {
        return std::nullopt;
    }
    const auto same = [](double a, double b) { return std::abs(a - b) < 0.5e-6; };
    double reserved = 0.0;
    double reserved_again = 0.0;
    std::vector<SettlementInputs> end;
    double end_reserved = 0.0;
    json out = json::object();
    try {
        for (const auto& decision : decisions) {
            const auto& in = decision.at("input_snapshot");
            if (decision.value("ruleFiredId", "") == kSettlementRule) {
                end.clear();
                if (const auto groups = in.find("ratingGroups"); groups != in.end()) {
                    std::transform(
                        groups->begin(), groups->end(), std::back_inserter(end), from_snapshot);
                } else {
                    end.push_back(from_snapshot(in));
                }
                end_reserved = in.at("reservedTotal").get<double>();
                out["amount"] = decision.at("ratedAmount");
            } else if (in.value("reserved", false)) {
                reserved += decision.at("ratedAmount").get<double>();
                reserved_again += in.at("unitPrice").get<double>() *
                                  in.at("grantedUnits").get<double>() /
                                  in.at("unitSize").get<double>();
                out["currency"] = decision.at("currency");
            }
        }
    } catch (const json::exception&) {
        return std::nullopt;
    }
    out["reservedAmount"] = reserved;
    out["reservedAmountAgain"] = reserved_again;
    bool agrees = same(reserved, reserved_again);
    if (!end.empty()) {
        const auto again = settlement_amount(end);
        out["amountAgain"] = again;
        agrees = agrees && same(end_reserved, reserved) && same(out["amount"].get<double>(), again);
    }
    out["agrees"] = agrees;
    return out;
}

} // namespace chf
