#include "hierarchy.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace nsacf {
namespace {

using nlohmann::json;

constexpr const char* kPartnerHolder = "plmn:";

[[noreturn]] void wrong(const std::string& what) {
    throw std::invalid_argument("nsacf: " + what);
}

std::int64_t at_least(const json& from, const char* key, std::int64_t fallback, std::int64_t low) {
    const auto value = from.value(key, fallback);
    if (value < low) {
        wrong(std::string(key) + " is below " + std::to_string(low));
    }
    return value;
}

std::string checked_plmn(const json& plmn_id) {
    const auto text = plmn_text(plmn_id);
    if (text.size() < 5 || text.size() > 6 ||
        !std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; })) {
        wrong("'" + plmn_id.dump() + "' is not a PLMN");
    }
    return text;
}

std::string slice_of(const json& snssai) {
    return slice_key(snssai.at("sst").get<std::int64_t>(),
                     snssai.contains("sd") ? std::optional(snssai.at("sd").get<std::string>())
                                           : std::nullopt);
}

json snssai_of(const std::string& slice) {
    const auto dash = slice.find('-');
    json out{{"sst", std::stoll(slice.substr(0, dash))}};
    if (dash != std::string::npos) {
        out["sd"] = slice.substr(dash + 1);
    }
    return out;
}

bool of_another_network(const std::string& key) {
    return key.contains('/');
}

const char* name_of(Kind kind) {
    return kind == Kind::Ues ? "UE(s)" : "PDU session(s)";
}

} // namespace

std::string plmn_text(const json& plmn_id) {
    return plmn_id.value("mcc", std::string{}) + plmn_id.value("mnc", std::string{});
}

json plmn_json(const std::string& plmn) {
    return {{"mcc", plmn.substr(0, 3)}, {"mnc", plmn.substr(3)}};
}

const Partner* HierarchySettings::partner(const std::string& plmn) const {
    const auto found = std::ranges::find(partners, plmn, &Partner::plmn);
    return found == partners.end() ? nullptr : &*found;
}

bool HierarchySettings::is_home(const std::string& plmn) const {
    return std::ranges::find(home_plmns, plmn) != home_plmns.end();
}

HierarchySettings parse_hierarchy(const json& config) {
    HierarchySettings out;
    for (const auto& plmn : config.at("home_plmns")) {
        out.home_plmns.push_back(checked_plmn(plmn));
    }
    if (out.home_plmns.empty()) {
        wrong("home_plmns is empty");
    }
    out.service_area = config.value("nsac_service_area", std::string{});
    out.primary_base_url = config.value("primary_nsacf_base_url", std::string{});
    const auto primary = config.value("primary", json::object());
    out.primary_for_areas = primary.value("service_areas", std::vector<std::string>{});
    if (!out.primary_base_url.empty() && !out.primary_for_areas.empty()) {
        wrong("primary_nsacf_base_url and primary.service_areas are both set");
    }
    out.ues_per_request = at_least(primary, "ues_per_request", out.ues_per_request, 1);
    out.pdus_per_request = at_least(primary, "pdus_per_request", out.pdus_per_request, 1);
    out.reserved_percent = at_least(primary, "reserved_percent", out.reserved_percent, 0);
    if (out.reserved_percent > 99) {
        wrong("reserved_percent is above 99");
    }
    out.rebalance_seconds = at_least(primary, "rebalance_seconds", out.rebalance_seconds, 5);
    for (const auto& one : config.value("roaming_partners", json::array())) {
        Partner partner{.plmn = checked_plmn(one.at("plmn")),
                        .nsacf_base_url = one.value("nsacf_base_url", std::string{}),
                        .slices = {}};
        if (out.is_home(partner.plmn) || out.partner(partner.plmn) != nullptr) {
            wrong("roaming_partners has " + partner.plmn + " twice, or it is a home network");
        }
        for (const auto& slice : one.value("slices", json::array())) {
            PartnerSlice share;
            share.first_ues = at_least(slice, "first_ues", 0, 0);
            share.max_ues = at_least(slice, "max_ues", share.first_ues, share.first_ues);
            share.first_pdus = at_least(slice, "first_pdus", 0, 0);
            share.max_pdus = at_least(slice, "max_pdus", share.first_pdus, share.first_pdus);
            partner.slices[slice_of(slice)] = share;
        }
        out.partners.push_back(std::move(partner));
    }
    return out;
}

std::string Operation::entry() const {
    return kind == Kind::Ues ? supi : supi + "/" + std::to_string(pdu_session_id);
}

Admission::Admission(HierarchySettings settings, SliceAdmissionStore& store, Peers peers)
    : settings_(std::move(settings)), store_(store), peers_(std::move(peers)),
      ready_(settings_.primary_for_areas.empty()) {}

std::string Admission::key_of(const json& item) const {
    const auto slice = slice_of(item.at("snssai"));
    const auto plmn = item.contains("plmnId") ? plmn_text(item.at("plmnId")) : std::string{};
    return plmn.empty() || settings_.is_home(plmn) ? slice : plmn + "/" + slice;
}

std::int64_t Admission::step(Kind kind) const {
    return kind == Kind::Ues ? settings_.ues_per_request : settings_.pdus_per_request;
}

std::int64_t Admission::reserve(Kind kind, const std::string& key) const {
    // Only UEs move with an entry (TS 23.502 4.2.11.2a); rounded up, so that a small slice has one.
    return kind == Kind::Pdus
               ? 0
               : (store_.maximum(kind, key).value_or(0) * settings_.reserved_percent + 99) / 100;
}

Outcome Admission::increase(const Operation& operation) {
    const auto key = key_of(operation.item);
    if (operation.from_nsacf.has_value()) {
        return share_for(operation, key);
    }
    auto local = store_.admit(operation.kind, key, operation.entry());
    if (local.admitted) {
        return {Outcome::Result::Admitted, {}};
    }
    if (settings_.primary_base_url.empty() && !of_another_network(key)) {
        return {local.slice_known ? Outcome::Result::Refused : Outcome::Result::UnknownSlice, {}};
    }
    const std::lock_guard lock(growing_);
    if (store_.admit(operation.kind, key, operation.entry()).admitted) {
        return {Outcome::Result::Admitted,
                {}}; // the answer to another request had room for this one
    }
    const auto answer = raise_own(operation, key);
    switch (answer.result) {
        case Answer::Result::Admitted:
            // Without a new maximum the primary keeps the entry.
            return {!answer.new_maximum.has_value() ||
                            store_.admit(operation.kind, key, operation.entry()).admitted
                        ? Outcome::Result::Admitted
                        : Outcome::Result::Refused,
                    {}};
        case Answer::Result::UnknownSlice:
            return {Outcome::Result::UnknownSlice, {}};
        case Answer::Result::Trouble:
            spdlog::warn(
                "nsacf: slice {}: no answer about more {}, and the share is used up: refused",
                key,
                name_of(operation.kind));
            break;
        case Answer::Result::Refused:
            break;
    }
    return {Outcome::Result::Refused, {}};
}

Answer Admission::raise_own(const Operation& operation, const std::string& key) {
    Answer answer;
    if (!settings_.primary_base_url.empty()) {
        answer = peers_.ask(settings_.primary_base_url, operation);
    } else {
        const auto plmn = key.substr(0, key.find('/'));
        const auto* partner = settings_.partner(plmn);
        if (partner == nullptr || partner->nsacf_base_url.empty()) {
            return {Answer::Result::UnknownSlice, {}};
        }
        const auto& serving = settings_.home_plmns.front();
        if (operation.item.value("nsacMode", std::string{}) == "VPLMN_WITH_HPLMN_ASSISTANCE") {
            auto up = operation;
            up.item["servingPlmnId"] = plmn_json(serving);
            up.item.erase("ueRegInd"); // about areas of this network
            answer = peers_.ask(partner->nsacf_base_url, up);
        } else {
            const auto what = std::string(name_of(operation.kind)) + key;
            if (fetched_.contains(what)) {
                return {Answer::Result::Refused, {}}; // TS 23.501 5.15.11.3.1: nothing beyond it
            }
            const auto quota = peers_.quota(
                partner->nsacf_base_url, operation.item.at("snssai"), operation.kind, serving);
            if (!quota.has_value()) {
                return {Answer::Result::Trouble, {}};
            }
            fetched_.insert(what);
            answer = {Answer::Result::Admitted, quota};
        }
    }
    if (answer.new_maximum.has_value()) {
        store_.set_maximum(operation.kind, key, *answer.new_maximum);
        spdlog::info("nsacf: slice {} admits {} {} here now",
                     key,
                     *answer.new_maximum,
                     name_of(operation.kind));
    }
    return answer;
}

Outcome Admission::share_for(const Operation& operation, const std::string& key) {
    const auto kind = operation.kind;
    if (store_.holds(kind, key, operation.entry())) {
        return {Outcome::Result::Admitted, {}};
    }
    if (!ready_) {
        spdlog::warn("nsacf: slice {}: the shares given before the start are not known yet", key);
        return {Outcome::Result::Refused, {}};
    }
    auto holder = *operation.from_nsacf;
    std::optional<std::int64_t> limit;
    const auto serving = operation.item.contains("servingPlmnId")
                             ? plmn_text(operation.item.at("servingPlmnId"))
                             : std::string{};
    const bool partner = !serving.empty() && !settings_.is_home(serving);
    if (partner) {
        const auto* agreement = settings_.partner(serving);
        if (agreement == nullptr || !agreement->slices.contains(key)) {
            spdlog::warn("nsacf: network {} has no agreement for slice {}", serving, key);
            return {Outcome::Result::Refused, {}};
        }
        holder = kPartnerHolder + serving;
        const auto& terms = agreement->slices.at(key);
        limit = kind == Kind::Ues ? terms.max_ues : terms.max_pdus;
    }
    if (!partner && settings_.primary_for_areas.empty()) {
        spdlog::warn("nsacf: {} asks for a share, but this is not a primary NSACF", holder);
        return {Outcome::Result::Refused, {}};
    }
    const auto grow = [&] {
        return store_.grow_share(kind, key, holder, step(kind), reserve(kind, key), limit);
    };
    auto share = grow();
    if (!share.has_value() && of_another_network(key)) {
        const std::lock_guard lock(growing_);
        share = grow();
        if (!share.has_value()) {
            const auto answer = raise_own(operation, key);
            if (answer.result == Answer::Result::UnknownSlice) {
                return {Outcome::Result::UnknownSlice, {}};
            }
            share = grow();
        }
    }
    if (share.has_value()) {
        spdlog::info("nsacf: slice {}: {} may admit {} {} now", key, holder, *share, name_of(kind));
        return {Outcome::Result::Admitted, share};
    }
    // TS 23.502 4.2.11.2a step 6: the primary keeps the entry of a UE that comes from another area.
    if (!partner && kind == Kind::Ues && operation.item.value("ueRegInd", false) &&
        store_.admit(kind, key, operation.entry()).admitted) {
        return {Outcome::Result::Admitted, {}};
    }
    return {store_.maximum(kind, key).has_value() ? Outcome::Result::Refused
                                                  : Outcome::Result::UnknownSlice,
            {}};
}

void Admission::decrease(const Operation& operation) {
    const auto key = key_of(operation.item);
    if (!store_.release(operation.kind, key, operation.entry()) &&
        !settings_.primary_base_url.empty()) {
        const auto answer = peers_.ask(settings_.primary_base_url, operation);
        if (answer.result == Answer::Result::Trouble) {
            spdlog::warn(
                "nsacf: slice {}: the primary NSACF may still count {}", key, operation.entry());
        }
    }
}

std::optional<std::int64_t>
Admission::partner_quota(const std::string& serving_plmn, const std::string& slice, Kind kind) {
    const auto* agreement = settings_.partner(serving_plmn);
    if (agreement == nullptr || !agreement->slices.contains(slice) ||
        !store_.maximum(kind, slice).has_value() || !ready_) {
        return std::nullopt;
    }
    const auto& terms = agreement->slices.at(slice);
    const auto first = kind == Kind::Ues ? terms.first_ues : terms.first_pdus;
    const auto holder = kPartnerHolder + serving_plmn;
    store_.grow_share(kind, slice, holder, first, reserve(kind, slice), first);
    const auto share = store_.share(kind, slice, holder);
    return share.has_value() ? share->maximum : 0;
}

bool Admission::is_nsacf(const std::string& instance_id) {
    if (settings_.primary_for_areas.empty()) {
        return false;
    }
    {
        const std::lock_guard lock(known_mutex_);
        const auto found = known_.find(instance_id);
        if (found != known_.end()) {
            return found->second;
        }
    }
    const auto nsacfs = peers_.discover();
    if (!nsacfs.has_value()) {
        return false;
    }
    const std::lock_guard lock(known_mutex_);
    constexpr std::size_t kMostKnown = 10000;
    if (known_.size() >= kMostKnown) {
        known_.clear();
    }
    known_[instance_id] =
        std::ranges::find(*nsacfs, instance_id, &Peers::Nsacf::instance_id) != nsacfs->end();
    return known_[instance_id];
}

int Admission::rebalance() {
    if (!settings_.primary_base_url.empty()) {
        return 0;
    }
    const auto known = peers_.discover();
    if (!known.has_value()) {
        return 0;
    }
    {
        const std::lock_guard lock(known_mutex_);
        known_.clear(); // one that was unknown may have registered since
        for (const auto& nf : *known) {
            known_[nf.instance_id] = true;
        }
    }
    int changed = 0;
    std::set<std::string> holders;
    for (const auto& share : store_.shares()) {
        if (!share.holder.starts_with(kPartnerHolder)) {
            holders.insert(share.holder);
        }
    }
    for (const auto& nf : *known) {
        const bool ours = std::ranges::any_of(nf.service_areas, [this](const auto& area) {
            return std::ranges::find(settings_.primary_for_areas, area) !=
                   settings_.primary_for_areas.end();
        });
        missing_.erase(nf.instance_id);
        if (!ours && !holders.contains(nf.instance_id)) {
            continue;
        }
        bool complete = true;
        for (const auto& slice : store_.slices()) {
            // Nnsacf_NSAC_LocalNumberUpdate names no network, so roamers' slices stay as they are.
            if (of_another_network(slice)) {
                continue;
            }
            const auto snssai = snssai_of(slice);
            for (const auto kind : {Kind::Ues, Kind::Pdus}) {
                const auto now = std::chrono::steady_clock::now();
                const auto share = store_.share(kind, slice, nf.instance_id);
                if (!share.has_value() && learned_.contains(nf.instance_id)) {
                    continue;
                }
                const auto count = peers_.count(nf.base_url, snssai, kind);
                if (!count.has_value()) {
                    complete = false;
                    continue;
                }
                if (share.has_value() && *count > share->maximum) {
                    changed += store_.set_share(kind, slice, nf.instance_id, *count, now) ? 1 : 0;
                    continue;
                }
                std::int64_t target = *count;
                if (share.has_value()) {
                    // Back to what it needs, when others may need it more. A share that was raised
                    // a moment ago is left alone: the answer may be under way.
                    target = *count + step(kind);
                    if (store_.available(kind, slice) - reserve(kind, slice) >= step(kind) ||
                        target >= share->maximum ||
                        now - share->changed < std::chrono::seconds(settings_.rebalance_seconds)) {
                        continue;
                    }
                }
                // Counted again afterwards: it may have admitted others before it had the new
                // maximum.
                const auto after = peers_.set_maximum(nf.base_url, snssai, kind, target)
                                       ? peers_.count(nf.base_url, snssai, kind)
                                       : std::nullopt;
                if (!after.has_value()) {
                    complete = false;
                    continue;
                }
                const auto held = std::max(target, *after);
                if (store_.set_share(kind,
                                     slice,
                                     nf.instance_id,
                                     held,
                                     share.has_value() ? share->changed : now)) {
                    ++changed;
                    spdlog::info("nsacf: slice {}: {} holds {} {} now",
                                 slice,
                                 nf.instance_id,
                                 held,
                                 name_of(kind));
                }
            }
        }
        if (complete) {
            learned_.insert(nf.instance_id);
        } else {
            spdlog::warn("nsacf: {} did not say what it holds", nf.instance_id);
        }
    }
    constexpr int kRoundsUntilGone = 3;
    for (const auto& holder : holders) {
        if (std::ranges::find(*known, holder, &Peers::Nsacf::instance_id) != known->end()) {
            continue;
        }
        if (++missing_[holder] >= kRoundsUntilGone) {
            spdlog::warn("nsacf: {} is gone, its shares are free again", holder);
            store_.drop_holder(holder);
            missing_.erase(holder);
            learned_.erase(holder);
            ++changed;
        }
    }
    ready_ = true;
    return changed;
}

} // namespace nsacf
