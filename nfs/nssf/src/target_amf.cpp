#include "target_amf.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <regex>
#include <stdexcept>
#include <tuple>

#include "selection.hpp"

namespace nssf {
namespace {

using nlohmann::json;
using std::chrono::steady_clock;

constexpr auto kFresh = std::chrono::seconds(10);
constexpr auto kUsable = std::chrono::minutes(5);
constexpr std::size_t kMostAreas = 10000;

bool serves(const ServingAmf& amf, const sbi_gen::Snssai& slice) {
    return !amf.slices.has_value() || std::ranges::any_of(*amf.slices, [&](const json& ext) {
        return ext_snssai_matches(ext, slice);
    });
}

std::string text(const json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>()
                                                                  : std::string();
}

// The set of a NFProfile: the PLMN stands in its GUAMIs only.
std::string set_of(const json& profile) {
    const auto info = profile.value("amfInfo", json::object());
    const auto region = text(info, "amfRegionId");
    const auto set = text(info, "amfSetId");
    const auto guamis = info.is_object() ? info.value("guamiList", json::array()) : json::array();
    if (region.size() != 2 || set.size() != 3 || !guamis.is_array() || guamis.empty() ||
        !guamis[0].is_object()) {
        return {};
    }
    const auto plmn = guamis[0].value("plmnId", json::object());
    const auto mcc = text(plmn, "mcc");
    const auto mnc = text(plmn, "mnc");
    return mcc.empty() || mnc.empty() ? std::string() : mcc + "-" + mnc + "-" + region + "-" + set;
}

} // namespace

std::vector<ServingAmf> configured_amfs(const json& network_slices) {
    static const std::regex form("^[0-9]{3}-[0-9]{2,3}-[A-Fa-f0-9]{2}-[0-3][A-Fa-f0-9]{2}$");
    std::map<std::string, std::vector<json>> sets;
    for (const auto& slice : network_slices) {
        for (const auto& set : slice.value("amf_sets", json::array())) {
            const auto name = set.get<std::string>();
            if (!std::regex_match(name, form)) {
                throw std::invalid_argument(name + " is not <MCC>-<MNC>-<region>-<set>");
            }
            sets[name].push_back(slice.at("sNssai"));
        }
    }
    std::vector<ServingAmf> out;
    for (auto& [set, slices] : sets) {
        out.push_back({.nf_id = {}, .amf_set = set, .slices = std::move(slices)});
    }
    return out;
}

std::vector<ServingAmf> reporting_amfs(const std::vector<std::pair<std::string, json>>& records,
                                       const std::optional<sbi_gen::Tai_CommonData>& tai) {
    std::vector<ServingAmf> out;
    for (const auto& [nf_id, info] : records) {
        std::optional<std::vector<json>> slices;
        if (tai.has_value()) {
            slices = ta_supported_snssais({info}, *tai);
        } else {
            slices.emplace();
            for (const auto& entry : info.value("supportedNssaiAvailabilityData", json::array())) {
                const auto some = entry.value("supportedSnssaiList", json::array());
                slices->insert(slices->end(), some.begin(), some.end());
            }
        }
        if (slices.has_value()) {
            out.push_back(
                {.nf_id = nf_id, .amf_set = text(info, "amfSetId"), .slices = std::move(slices)});
        }
    }
    return out;
}

std::vector<ServingAmf> discovered_amfs(const json& search_result) {
    std::vector<ServingAmf> out;
    if (!search_result.is_object() || !search_result.contains("nfInstances") ||
        !search_result["nfInstances"].is_array()) {
        return out;
    }
    for (const auto& profile : search_result["nfInstances"]) {
        const auto id = text(profile, "nfInstanceId");
        if (id.empty()) {
            continue;
        }
        ServingAmf amf{.nf_id = id, .amf_set = set_of(profile), .slices = std::nullopt};
        if (const auto slices = profile.value("sNssais", json::array());
            slices.is_array() && !slices.empty()) {
            amf.slices = slices.get<std::vector<json>>();
        }
        out.push_back(std::move(amf));
    }
    return out;
}

bool name_target_amf(sbi_gen::AuthorizedNetworkSliceInfo& info,
                     const std::vector<ServingAmf>& amfs,
                     const std::string& requester) {
    if (!info.allowedNssaiList.has_value() || info.allowedNssaiList->empty()) {
        return false;
    }
    auto& allowed = info.allowedNssaiList->front().allowedSnssaiList;
    std::map<std::string, bool> asked_by; // a set, and whether the requester is in it
    for (const auto& amf : amfs) {
        asked_by[amf.amf_set] |= amf.nf_id == requester;
    }
    // How many slices, asked by this AMF or its set, a set is known.
    using Rank = std::tuple<std::size_t, bool, bool>;
    const auto rank = [&](const ServingAmf& amf) -> Rank {
        const auto served = std::ranges::count_if(
            allowed, [&](const auto& a) { return serves(amf, a.allowedSnssai); });
        const bool own =
            amf.nf_id == requester || (!amf.amf_set.empty() && asked_by.at(amf.amf_set));
        return {static_cast<std::size_t>(served), own, !amf.amf_set.empty()};
    };
    const ServingAmf* best = nullptr;
    for (const auto& amf : amfs) {
        if (best == nullptr || rank(amf) > rank(*best)) {
            best = &amf;
        }
    }
    if (best == nullptr || std::get<0>(rank(*best)) == 0) {
        return false;
    }

    const auto kept = std::ranges::stable_partition(
        allowed, [&](const auto& a) { return serves(*best, a.allowedSnssai); });
    for (const auto& gone : kept) {
        if (!info.rejectedNssaiInTa.has_value()) {
            info.rejectedNssaiInTa.emplace();
        }
        info.rejectedNssaiInTa->push_back(gone.allowedSnssai);
    }
    allowed.erase(kept.begin(), kept.end());

    if (!best->amf_set.empty()) { // never both (table 6.1.6.2.2-1 NOTE 3)
        info.targetAmfSet = best->amf_set;
        return true;
    }
    std::vector<sbi_gen::NfInstanceId> candidates{best->nf_id};
    for (const auto& amf : amfs) {
        if (&amf != best && amf.amf_set.empty() && std::ranges::all_of(allowed, [&](const auto& a) {
                return serves(amf, a.allowedSnssai);
            })) {
            candidates.push_back(amf.nf_id);
        }
    }
    info.candidateAmfList = std::move(candidates);
    return true;
}

AmfDirectory::AmfDirectory(std::string nrf_disc_api_uri, std::string nf_instance_id, Send send)
    : nrf_(std::move(nrf_disc_api_uri)), own_id_(std::move(nf_instance_id)),
      send_(std::move(send)) {}

std::optional<std::vector<ServingAmf>>
AmfDirectory::find(const std::optional<sbi_gen::Tai_CommonData>& tai) {
    const std::string area = tai.has_value() ? json(*tai).dump() : std::string();
    const auto now = steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = known_.find(area); it != known_.end() && now < it->second.at + kFresh) {
            return it->second.amfs;
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_ + "/nf-instances?target-nf-type=AMF&requester-nf-type=NSSF" +
              "&requester-nf-instance-id=" + own_id_ +
              (area.empty() ? "" : "&tai=" + sbi_core::uri::encode_query_value(area));
    const auto resp = send_(req);
    const auto body =
        resp.has_value() && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    const std::lock_guard lock(mutex_);
    if (body.is_object()) {
        if (known_.size() >= kMostAreas) {
            known_.clear();
        }
        return (known_[area] = {.amfs = discovered_amfs(body), .at = now}).amfs;
    }
    spdlog::warn("nssf: the NRF gives no AMFs: {}",
                 resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    if (const auto it = known_.find(area); it != known_.end() && now < it->second.at + kUsable) {
        return it->second.amfs;
    }
    return std::nullopt;
}

} // namespace nssf
