#include "managed_slices.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "TS28541_5GcNrm_grp.hpp"
#include "mns_core/managed_function.hpp"

namespace nsacf {

using nlohmann::json;

namespace {

constexpr const char* kAttribute = "nsacfInfoSnssai";

json entry_of(const json& plmn_id, const std::string& key, std::int64_t ues, std::int64_t pdus) {
    const auto dash = key.find('-');
    json snssai{{"sst", std::stoi(key.substr(0, dash))}};
    if (dash != std::string::npos) {
        snssai["sd"] = key.substr(dash + 1);
    }
    json entry{{"SnssaiInfo",
                {{"plmnInfo", {{"plmnId", plmn_id}, {"snssai", snssai}}},
                 {"administrativeState", "UNLOCKED"}}},
               {"isSubjectToNsac", ues != kNoLimit || pdus != kNoLimit}};
    if (ues != kNoLimit) {
        entry["maxNumberofUEs"] = ues;
    }
    if (pdus != kNoLimit) {
        entry["maxNumberofPDUSessions"] = pdus;
    }
    return entry;
}

} // namespace

ManagedSlices::ManagedSlices(SliceAdmissionStore& store, json plmn_id, bool has_primary)
    : store_(store), plmn_id_(std::move(plmn_id)), has_primary_(has_primary) {}

json ManagedSlices::list() {
    const std::lock_guard lock(mutex_);
    auto keys = store_.slices();
    std::ranges::sort(keys);
    json out = json::array();
    for (const auto& key : keys) {
        const auto quotas = store_.quotas(key);
        const auto given = set_.find(key);
        if (has_primary_ && given != set_.end()) {
            out.push_back(given->second); // the numbers here are what the primary gave so far
        } else if (quotas.has_value()) {
            out.push_back(entry_of(plmn_id_, key, quotas->first, quotas->second));
        }
    }
    return out;
}

mns::Result<void> ManagedSlices::set(const json& list) {
    struct Wanted {
        json entry;
        std::int64_t ues = kNoLimit;
        std::int64_t pdus = kNoLimit;
    };
    const auto bad = [](const std::string& why) {
        return tl::make_unexpected(mns::invalid_value(kAttribute, why));
    };
    std::map<std::string, Wanted> wanted;
    try {
        json plmn_infos = json::array();
        const auto entries = list.get<std::vector<sa5_gen::NsacfInfoSnssai>>();
        for (const auto& entry : entries) {
            if (!entry.SnssaiInfo_.has_value() || !entry.SnssaiInfo_->plmnInfo.has_value()) {
                return bad("an entry without SnssaiInfo.plmnInfo");
            }
            plmn_infos.push_back(*entry.SnssaiInfo_->plmnInfo);
        }
        const auto snssais = mns::snssais_of(plmn_infos, plmn_id_, kAttribute);
        if (!snssais.has_value()) {
            return tl::make_unexpected(snssais.error());
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& snssai = snssais->at(i);
            Wanted one{.entry = list.at(i)};
            if (entries[i].isSubjectToNsac.value_or(false)) {
                one.ues = entries[i].maxNumberofUEs.value_or(kNoLimit);
                one.pdus = entries[i].maxNumberofPDUSessions.value_or(kNoLimit);
            }
            if (one.ues < 0 || one.ues > kNoLimit || one.pdus < 0 || one.pdus > kNoLimit) {
                return bad("a number that cannot be");
            }
            const auto sd = snssai.contains("sd")
                                ? std::optional(snssai.at("sd").get<std::string>())
                                : std::nullopt;
            wanted.emplace(slice_key(snssai.at("sst").get<std::int64_t>(), sd), std::move(one));
        }
    } catch (const json::exception& e) {
        return bad(e.what());
    }
    const std::lock_guard lock(mutex_);
    for (const auto& key : store_.slices()) {
        if (!wanted.contains(key)) {
            store_.remove(key);
            set_.erase(key);
            spdlog::info("nsacf: slice {} is taken away", key);
        }
    }
    for (const auto& [key, one] : wanted) {
        const auto now = store_.quotas(key);
        set_[key] = one.entry;
        if (has_primary_) {
            if (!now.has_value()) {
                store_.configure(key, 0, 0);
            }
        } else if (now != std::pair(one.ues, one.pdus)) {
            store_.configure(key, one.ues, one.pdus);
            spdlog::info("nsacf: slice {} admits at most {} UE(s) and {} PDU session(s) now",
                         key,
                         one.ues,
                         one.pdus);
        }
    }
    return {};
}

tl::expected<void, std::string> ManagedSlices::set_configured(const json& slices) {
    json list = json::array();
    try {
        for (const auto& slice : slices) {
            const auto sd = slice.contains("sd") && !slice.at("sd").is_null()
                                ? std::optional(slice.at("sd").get<std::string>())
                                : std::nullopt;
            list.push_back(entry_of(plmn_id_,
                                    slice_key(slice.at("sst").get<std::int64_t>(), sd),
                                    slice.at("max_ues").get<std::int64_t>(),
                                    slice.at("max_pdus").get<std::int64_t>()));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
    if (const auto taken = set(list); !taken.has_value()) {
        return tl::make_unexpected(taken.error().title);
    }
    return {};
}

} // namespace nsacf
