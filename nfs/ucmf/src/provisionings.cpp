#include "provisionings.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>

#include "TS29122_RacsParameterProvisioning.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace ucmf {

using nlohmann::json;
using Code = sbi_gen::RacsFailureCode;

namespace {

struct Wanted {
    std::string digits;
    std::set<std::string> tacs;
    Capability capability;
};

std::optional<std::string> base64(const json& config, const char* name) {
    const auto it = config.find(name);
    if (it == config.end() || it->is_null()) {
        return std::string{};
    }
    const auto bytes =
        it->is_string() ? aka_crypto::eap::base64_decode(it->get<std::string>()) : std::nullopt;
    if (!bytes.has_value() || bytes->empty()) {
        return std::nullopt;
    }
    return std::string(bytes->begin(), bytes->end());
}

bool is_tac(const std::string& text) { // TS 29.571, TypeAllocationCode
    return text.size() == 8 &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Nothing when the configuration cannot be used.
std::optional<Wanted> read(const std::string& racs_id, const json& config) {
    const auto digits = tbcd_core::radio_capability_id::valid(racs_id);
    if (!digits.has_value() || tbcd_core::radio_capability_id::by_network(*digits) ||
        !config.is_object() || config.value("racsId", json()) != json(racs_id)) {
        return std::nullopt;
    }
    Wanted out{*digits, {}, {}};
    const auto tacs = config.value("imeiTacs", json::array());
    if (!tacs.is_array() || tacs.empty()) {
        return std::nullopt;
    }
    for (const auto& tac : tacs) {
        if (!tac.is_string() || !is_tac(tac.get<std::string>())) {
            return std::nullopt;
        }
        out.tacs.insert(tac.get<std::string>());
    }
    const auto nr = base64(config, "racsParam5Gs");
    const auto eutra = base64(config, "racsParamEps");
    if (!nr.has_value() || !eutra.has_value() || (nr->empty() && eutra->empty())) {
        return std::nullopt;
    }
    if (!nr->empty()) {
        const auto message = as_ngap_capability(*nr);
        if (!message.has_value()) {
            return std::nullopt;
        }
        out.capability.nr = *message;
    }
    out.capability.eutra = *eutra; // kept as the AF gave it (ADR-0909)
    return out;
}

void report(json& reports, const std::string& racs_id, const std::string& code) {
    for (auto& r : reports) {
        if (r.at("failureCode") == code) {
            r.at("racsIds").push_back(racs_id);
            return;
        }
    }
    reports.push_back({{"racsIds", json::array({racs_id})}, {"failureCode", code}});
}

json racs_data(const std::map<std::string, json>& held, const json& reports) {
    json out{{"racsConfigs", held}};
    if (!reports.empty()) {
        for (std::size_t i = 0; i < reports.size(); ++i) {
            out["racsReports"][std::to_string(i + 1)] = reports[i]; // "any string value"
        }
    }
    return out;
}

} // namespace

Provisionings::Provisionings(Dictionary& dictionary, nf_config::StateMap& state, std::size_t most)
    : dictionary_(dictionary), state_(state), most_(most) {
    for (const auto& [id, value] : state_.load()) {
        resources_[id] = json::parse(value).get<Configs>();
    }
}

void Provisionings::store(const std::string& id, const Configs& held) {
    state_.put(id, json(held).dump());
}

// Each ID by itself (4.2.2.2): the others count when one fails.
Provisionings::Outcome
Provisionings::apply(const std::string& id, Configs& held, const json& wanted, json reports) {
    std::size_t done = 0;
    for (const auto& [racs_id, config] : wanted.items()) {
        const auto usable = read(racs_id, config);
        if (!usable.has_value()) {
            report(reports, racs_id, Code::OTHER_REASON);
            continue;
        }
        if (held.contains(racs_id)) {
            dictionary_.change(usable->digits, usable->tacs, usable->capability);
        } else if (const auto added =
                       dictionary_.add(usable->digits, usable->tacs, usable->capability);
                   !added.has_value()) {
            report(reports,
                   racs_id,
                   added.error() == Refusal::Duplicate ? Code::RACS_ID_DUPLICATED
                                                       : Code::RESOURCE_LIMITATION);
            continue;
        }
        held[racs_id] = config;
        ++done;
    }
    if (done == 0 && !wanted.empty()) {
        return NothingDone{reports};
    }
    return Done{id, racs_data(held, reports)};
}

Provisionings::Outcome Provisionings::create(const json& configs) {
    const std::lock_guard lock(mutex_);
    json reports = json::array();
    if (resources_.size() >= most_) {
        for (const auto& [racs_id, config] : configs.items()) {
            report(reports, racs_id, Code::RESOURCE_LIMITATION);
        }
        return NothingDone{reports};
    }
    const auto id = sbi_core::generate_uuid_v4();
    Configs held;
    auto outcome = apply(id, held, configs, reports);
    if (!held.empty()) {
        store(id, held);
        resources_[id] = std::move(held);
    }
    return outcome;
}

std::optional<Provisionings::Outcome> Provisionings::replace(const std::string& id,
                                                             const json& configs) {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    if (it == resources_.end()) {
        return std::nullopt;
    }
    auto held = it->second;
    auto outcome = apply(id, held, configs, json::array());
    if (std::holds_alternative<NothingDone>(outcome)) {
        return outcome;
    }
    std::erase_if(held, [&](const auto& entry) {
        if (configs.contains(entry.first)) {
            return false;
        }
        dictionary_.remove(*tbcd_core::radio_capability_id::valid(entry.first));
        return true;
    });
    auto& done = std::get<Done>(outcome);
    done.racs_data["racsConfigs"] = held;
    store(id, held);
    it->second = std::move(held);
    return outcome;
}

std::optional<Provisionings::Outcome> Provisionings::patch(const std::string& id,
                                                           const json& configs) {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    if (it == resources_.end()) {
        return std::nullopt;
    }
    auto held = it->second;
    json wanted = json::object();
    std::set<std::string> gone;
    json reports = json::array();
    for (const auto& [racs_id, change] : configs.items()) {
        const auto old = held.find(racs_id);
        if (change.is_null()) {
            if (old != held.end()) {
                gone.insert(racs_id);
            } else {
                report(reports, racs_id, Code::OTHER_REASON);
            }
            continue;
        }
        json merged = old != held.end() ? old->second : json{{"racsId", racs_id}};
        merged.merge_patch(change); // application/merge-patch+json, RFC 7396
        merged["racsId"] = racs_id; // RacsConfigurationRm has none
        wanted[racs_id] = std::move(merged);
    }
    if (gone.size() == held.size() && wanted.empty()) {
        for (const auto& racs_id : gone) { // racsConfigs has at least one: DELETE is for this
            report(reports, racs_id, Code::OTHER_REASON);
        }
        return NothingDone{reports};
    }
    if (wanted.empty() && gone.empty()) {
        return NothingDone{reports};
    }
    auto outcome = apply(id, held, wanted, reports);
    if (std::holds_alternative<NothingDone>(outcome) && gone.empty()) {
        return outcome;
    }
    if (gone.size() == held.size()) { // nothing new came in the place of what goes
        return outcome;
    }
    for (const auto& racs_id : gone) {
        dictionary_.remove(*tbcd_core::radio_capability_id::valid(racs_id));
        held.erase(racs_id);
    }
    if (const auto* none = std::get_if<NothingDone>(&outcome)) {
        outcome = Done{id, racs_data(held, none->reports)};
    } else {
        std::get<Done>(outcome).racs_data["racsConfigs"] = held;
    }
    store(id, held);
    it->second = std::move(held);
    return outcome;
}

std::optional<json> Provisionings::get(const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    return it == resources_.end() ? std::nullopt
                                  : std::make_optional<json>(racs_data(it->second, json::array()));
}

bool Provisionings::remove(const std::string& id) {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    if (it == resources_.end()) {
        return false;
    }
    for (const auto& [racs_id, config] : it->second) {
        dictionary_.remove(*tbcd_core::radio_capability_id::valid(racs_id));
    }
    resources_.erase(it);
    state_.remove(id);
    return true;
}

} // namespace ucmf
