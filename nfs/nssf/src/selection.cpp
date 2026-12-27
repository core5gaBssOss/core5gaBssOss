#include "selection.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <stdexcept>

#include "availability.hpp"

namespace nssf {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool snssai_equal(const sbi_gen::Snssai& a, const sbi_gen::Snssai& b) {
    return a.sst == b.sst && lower(a.sd.value_or("")) == lower(b.sd.value_or(""));
}

bool in_list(const std::vector<sbi_gen::Snssai>& list, const sbi_gen::Snssai& s) {
    return std::any_of(list.begin(), list.end(), [&](const auto& c) { return snssai_equal(c, s); });
}

bool ta_allows(const std::optional<std::vector<nlohmann::json>>& ta_set, const sbi_gen::Snssai& s) {
    if (!ta_set.has_value()) {
        return true; // no TA-level information for this TAI: catalog decides alone
    }
    return std::any_of(ta_set->begin(), ta_set->end(), [&](const auto& ext) {
        return ext_snssai_matches(ext, s);
    });
}

} // namespace

bool ext_snssai_matches(const nlohmann::json& ext, const sbi_gen::Snssai& snssai) {
    if (!ext.is_object() || !ext.contains("sst") || !ext["sst"].is_number_integer() ||
        ext["sst"].get<std::int64_t>() != snssai.sst) {
        return false;
    }
    if (ext.value("wildcardSd", false)) {
        return true;
    }
    const std::string sd = lower(snssai.sd.value_or(""));
    if (auto it = ext.find("sdRanges"); it != ext.end() && it->is_array()) {
        if (sd.empty()) {
            return false;
        }
        // Six hex digits each (SdRange pattern), so lowercase string order is numeric order.
        return std::any_of(it->begin(), it->end(), [&](const nlohmann::json& range) {
            if (!range.is_object() || !range.contains("start") || !range.contains("end") ||
                !range["start"].is_string() || !range["end"].is_string()) {
                return false;
            }
            return lower(range["start"].get<std::string>()) <= sd &&
                   sd <= lower(range["end"].get<std::string>());
        });
    }
    const std::string ext_sd =
        ext.contains("sd") && ext["sd"].is_string() ? lower(ext["sd"].get<std::string>()) : "";
    return ext_sd == sd;
}

std::optional<std::vector<nlohmann::json>>
ta_supported_snssais(const std::vector<nlohmann::json>& availability_infos,
                     const sbi_gen::Tai_CommonData& tai) {
    std::optional<std::vector<nlohmann::json>> out;
    const nlohmann::json wanted = tai;
    for (const auto& info : availability_infos) {
        auto data = info.find("supportedNssaiAvailabilityData");
        if (data == info.end() || !data->is_array()) {
            continue;
        }
        for (const auto& entry : *data) {
            if (!covers(entry, wanted)) {
                continue;
            }
            if (!out.has_value()) {
                out.emplace();
            }
            if (auto list = entry.find("supportedSnssaiList");
                list != entry.end() && list->is_array()) {
                out->insert(out->end(), list->begin(), list->end());
            }
        }
    }
    return out;
}

std::string snssai_key(const sbi_gen::Snssai& s) {
    return std::to_string(s.sst) + (s.sd.has_value() ? "-" + *s.sd : "");
}

SliceMappings::SliceMappings(const nlohmann::json& setting,
                             const std::vector<sbi_gen::Snssai>& catalog) {
    if (!setting.is_array()) {
        throw std::invalid_argument("must be a list");
    }
    for (const auto& network : setting) {
        auto mapping = network.at("mappingOfNssai").get<std::vector<sbi_gen::MappingOfSnssai>>();
        for (const auto& m : mapping) {
            if (!in_list(catalog, m.servingSnssai)) {
                throw std::invalid_argument("servingSnssai " + snssai_key(m.servingSnssai) +
                                            " is not one of network_slices");
            }
        }
        (void)network.at("homePlmnId").get<sbi_gen::PlmnId_CommonData>();
        networks_.emplace_back(network.at("homePlmnId"), std::move(mapping));
    }
    // TS 23.003 28.4.2: SST 0 to 127 are standardised; without an SD.
    std::ranges::copy_if(catalog, std::back_inserter(standard_), [](const auto& s) {
        return s.sst <= 127 && !s.sd.has_value();
    });
}

std::vector<sbi_gen::MappingOfSnssai> SliceMappings::of(const nlohmann::json& home_plmn) const {
    std::vector<sbi_gen::MappingOfSnssai> out;
    for (const auto& [plmn, mapping] : networks_) {
        if (plmn == home_plmn) {
            out.insert(out.end(), mapping.begin(), mapping.end());
        }
    }
    const auto agreed = out.size();
    for (const auto& s : standard_) {
        if (std::none_of(out.begin(),
                         out.begin() + static_cast<std::ptrdiff_t>(agreed),
                         [&](const auto& m) { return snssai_equal(m.homeSnssai, s); })) {
            out.push_back({.servingSnssai = s, .homeSnssai = s});
        }
    }
    return out;
}

std::optional<sbi_gen::AuthorizedNetworkSliceInfo>
map_slices(const std::vector<sbi_gen::Snssai>& catalog,
           const std::vector<sbi_gen::Snssai>& home_slices,
           const std::optional<std::vector<sbi_gen::MappingOfSnssai>>& visitor) {
    sbi_gen::AllowedNssai mapped;
    std::vector<sbi_gen::Snssai> rejected;
    const auto add = [&](const sbi_gen::Snssai& serving, const sbi_gen::Snssai& home) {
        sbi_gen::AllowedSnssai one;
        one.allowedSnssai = serving;
        one.mappedHomeSnssai = home;
        mapped.allowedSnssaiList.push_back(std::move(one));
    };
    for (const auto& s : home_slices) {
        const auto before = mapped.allowedSnssaiList.size();
        if (!visitor.has_value()) {
            if (in_list(catalog, s)) {
                add(s, s);
            }
        } else if (const auto m = std::ranges::find_if(
                       *visitor, [&](const auto& x) { return snssai_equal(x.homeSnssai, s); });
                   m != visitor->end()) {
            add(m->servingSnssai, s);
        }
        if (mapped.allowedSnssaiList.size() == before) {
            rejected.push_back(s);
        }
    }
    if (mapped.allowedSnssaiList.empty()) {
        return std::nullopt;
    }
    mapped.accessType.value = sbi_gen::AccessType_CommonData::V3GPP_ACCESS;
    sbi_gen::AuthorizedNetworkSliceInfo out;
    out.allowedNssaiList = std::vector<sbi_gen::AllowedNssai>{std::move(mapped)};
    if (visitor.has_value() && !rejected.empty()) { // "sNssaiForMapping" in the Roaming case
        out.rejectedNssaiInPlmn = std::move(rejected);
    }
    return out;
}

namespace {

// An S-NSSAI of this network that the phone's subscription gives it.
struct Offer {
    sbi_gen::Snssai serving;
    std::optional<sbi_gen::Snssai> home; // of another network
    bool is_default = false;
    std::vector<std::string> groups; // its NSSRGs
};

std::vector<Offer> offers_of(const std::vector<sbi_gen::Snssai>& catalog,
                             const SelectionRequest& request) {
    std::vector<Offer> out;
    if (!request.subscribed.has_value()) {
        if (request.visitor.has_value()) {
            for (const auto& m : *request.visitor) {
                out.push_back({m.servingSnssai, m.homeSnssai, false, {}});
            }
        } else {
            for (const auto& s : catalog) {
                out.push_back({s, std::nullopt, false, {}});
            }
        }
        return out;
    }
    for (const auto& s : *request.subscribed) {
        const bool is_default = s.defaultIndication.value_or(false);
        const auto groups = s.subscribedNsSrgList.value_or(std::vector<std::string>{});
        if (!request.visitor.has_value()) {
            out.push_back({s.subscribedSnssai, std::nullopt, is_default, groups});
            continue;
        }
        for (const auto& m : *request.visitor) {
            if (snssai_equal(m.homeSnssai, s.subscribedSnssai)) {
                out.push_back({m.servingSnssai, m.homeSnssai, is_default, groups});
                break; // one of this network's for each (TS 23.501 5.15.4.1.2)
            }
        }
    }
    return out;
}

} // namespace

std::vector<sbi_gen::Snssai> usable_slices(const std::vector<sbi_gen::Snssai>& catalog,
                                           const SelectionRequest& request) {
    std::vector<sbi_gen::Snssai> out;
    for (const auto& offer : offers_of(catalog, request)) {
        if (in_list(catalog, offer.serving)) {
            out.push_back(offer.serving);
        }
    }
    return out;
}

namespace {

bool has_all(const std::vector<std::string>& groups, const std::vector<std::string>& wanted) {
    return std::ranges::all_of(
        wanted, [&](const auto& g) { return std::ranges::find(groups, g) != groups.end(); });
}

// TS 23.501 5.15.12.1: the Allowed NSSAI is of one NSSRG. The one that keeps most, and among equals
// the first slice's. True when some had to go.
bool keep_one_group(std::vector<Offer>& allowed) {
    std::string best;
    std::ptrdiff_t most = 0;
    for (const auto& offer : allowed) {
        for (const auto& g : offer.groups) {
            const auto count = std::ranges::count_if(
                allowed, [&](const auto& o) { return has_all(o.groups, {g}); });
            if (count > most) {
                most = count;
                best = g;
            }
        }
    }
    return most > 0 &&
           std::erase_if(allowed, [&](const auto& o) { return !has_all(o.groups, {best}); }) > 0;
}

} // namespace

std::optional<sbi_gen::AuthorizedNetworkSliceInfo>
decide_slice_selection(const std::vector<sbi_gen::Snssai>& catalog,
                       const SelectionRequest& request,
                       const std::vector<nlohmann::json>& availability_infos,
                       const std::string& nrf_disc_api_uri) {
    const bool registers = request.procedure == SelectionProcedure::Registration;
    const auto offers = offers_of(catalog, request);
    std::optional<std::vector<nlohmann::json>> ta_set;
    if (request.tai.has_value()) {
        ta_set = ta_supported_snssais(availability_infos, *request.tai);
    }
    const auto in_ta = [&](const sbi_gen::Snssai& s) {
        return ta_allows(ta_set, s) && std::ranges::none_of(request.restricted, [&](const auto& e) {
                   return ext_snssai_matches(e, s);
               });
    };

    std::vector<Offer> allowed;
    std::vector<sbi_gen::Snssai> rejected_plmn;
    std::vector<sbi_gen::Snssai> rejected_ta;
    const auto decide = [&](const Offer& offer) {
        if (!in_list(catalog, offer.serving)) {
            rejected_plmn.push_back(offer.serving);
        } else if (!in_ta(offer.serving)) {
            rejected_ta.push_back(offer.serving);
        } else if (std::ranges::none_of(allowed, [&](const auto& a) {
                       return snssai_equal(a.serving, offer.serving);
                   })) {
            allowed.push_back(offer);
        }
    };
    if (request.requested.has_value()) {
        // TS 23.501 5.15.5.2.1 (B): what the phone asks for is compared with its subscription. Only
        // these two procedures bring one.
        const bool compared = request.subscribed.has_value() || request.visitor.has_value();
        for (const auto& s : *request.requested) {
            const auto own = std::ranges::find_if(request.phone_mapping, [&](const auto& m) {
                return snssai_equal(m.servingSnssai, s);
            });
            const auto offer = std::ranges::find_if(offers, [&](const auto& o) {
                return snssai_equal(o.serving, s) &&
                       (own == request.phone_mapping.end() || !o.home.has_value() ||
                        snssai_equal(*o.home, own->homeSnssai));
            });
            if (offer != offers.end()) {
                decide(*offer);
            } else if (compared) {
                rejected_plmn.push_back(s);
            } else {
                decide({s, std::nullopt, false, {}});
            }
        }
    } else {
        // Table 6.1.6.2.2-1: a phone that asks for nothing gets its default ones.
        const bool defaults =
            registers && std::ranges::any_of(offers, [](const auto& o) { return o.is_default; });
        for (const auto& offer : offers) {
            if (!defaults || offer.is_default) {
                decide(offer);
            }
        }
    }

    const auto overloaded = [&](const Offer& o) { return in_list(request.overloaded, o.serving); };
    if (registers && !std::ranges::all_of(allowed, overloaded)) {
        const auto avoided =
            std::ranges::stable_partition(allowed, [&](const auto& o) { return !overloaded(o); });
        for (const auto& o : avoided) {
            rejected_ta.push_back(o.serving);
        }
        allowed.erase(avoided.begin(), avoided.end());
    }

    // Registration: none of the Requested NSSAI is permitted -> the subscribed S-NSSAIs marked
    // default that are available in the current TA (TS 29.531 Table 6.1.6.2.2-1 allowedNssaiList,
    // third condition).
    if (registers && allowed.empty() && request.requested.has_value()) {
        for (const auto& offer : offers) {
            if (offer.is_default && in_list(catalog, offer.serving) && in_ta(offer.serving)) {
                allowed.push_back(offer);
            }
        }
    }
    const bool too_many_groups = keep_one_group(allowed);

    sbi_gen::AuthorizedNetworkSliceInfo result;

    if (request.procedure == SelectionProcedure::PduSession) {
        // 5.2.2.2.3 step 2a: at least the NRF to select NFs within the slice (nsiInformation).
        if (allowed.empty()) {
            return std::nullopt;
        }
        sbi_gen::NsiInformation nsi;
        nsi.nrfId = nrf_disc_api_uri;
        result.nsiInformation = std::move(nsi);
        return result;
    }

    // Table 6.1.6.2.2-1: what these two procedures are answered with, and nothing else (NOTE 5 and
    // 6).
    if (request.procedure == SelectionProcedure::PdnConnection ||
        request.procedure == SelectionProcedure::OtherPurpose) {
        if (allowed.empty()) {
            return std::nullopt;
        }
        if (request.procedure == SelectionProcedure::PdnConnection) {
            result.mappingOfNssai.emplace();
            for (const auto& o : allowed) {
                result.mappingOfNssai->push_back(
                    {.servingSnssai = o.serving, .homeSnssai = o.home.value_or(o.serving)});
            }
        } else {
            result.snssaiInfoRspData.emplace(nlohmann::json::object());
            for (const auto& o : allowed) {
                (*result.snssaiInfoRspData)[snssai_key(o.serving)] = nlohmann::json::object();
            }
        }
        return result;
    }

    // configuredNssai (Table 6.1.6.2.2-1): registration without Requested NSSAI, or with one that
    // has an S-NSSAI not valid in the serving PLMN, or defaultConfiguredSnssaiInd; and always for
    // UE configuration update. The authorized configured S-NSSAIs: the subscribed ones the PLMN
    // supports, or the whole catalog when no subscription was given.
    const bool want_configured = request.procedure == SelectionProcedure::UeConfigurationUpdate ||
                                 (request.procedure == SelectionProcedure::Registration &&
                                  (!request.requested.has_value() || !rejected_plmn.empty())) ||
                                 request.default_configured || too_many_groups;
    std::vector<sbi_gen::ConfiguredSnssai> configured;
    if (want_configured) {
        // TS 23.501 5.15.12.2: a phone that does not know NSSRGs gets only the slices that go
        // together with all its default ones, unless the UDM says otherwise.
        std::vector<std::string> needed;
        if (!request.phone_knows_nssrg && !request.all_despite_nssrg) {
            for (const auto& o : offers) {
                if (o.is_default) {
                    needed.insert(needed.end(), o.groups.begin(), o.groups.end());
                }
            }
        }
        for (const auto& o : offers) {
            if (in_list(catalog, o.serving) && has_all(o.groups, needed)) {
                sbi_gen::ConfiguredSnssai cs;
                cs.configuredSnssai = o.serving;
                cs.mappedHomeSnssai = o.home;
                configured.push_back(std::move(cs));
            }
        }
    }

    // A registration's 200 has at least the Allowed NSSAI (5.2.2.2.2 step 2a).
    if (allowed.empty() &&
        (configured.empty() || request.procedure == SelectionProcedure::Registration)) {
        return std::nullopt;
    }

    if (!allowed.empty()) {
        std::vector<sbi_gen::AllowedSnssai> list;
        for (const auto& o : allowed) {
            sbi_gen::AllowedSnssai a;
            a.allowedSnssai = o.serving;
            a.mappedHomeSnssai = o.home;
            list.push_back(std::move(a));
        }
        sbi_gen::AllowedNssai an;
        an.allowedSnssaiList = std::move(list);
        an.accessType.value = sbi_gen::AccessType_CommonData::V3GPP_ACCESS;
        result.allowedNssaiList = std::vector<sbi_gen::AllowedNssai>{std::move(an)};
    }
    if (!configured.empty()) {
        result.configuredNssai = std::move(configured);
    }
    if (!rejected_plmn.empty()) {
        result.rejectedNssaiInPlmn = std::move(rejected_plmn);
    }
    if (!rejected_ta.empty()) {
        result.rejectedNssaiInTa = std::move(rejected_ta);
    }
    return result;
}

} // namespace nssf
