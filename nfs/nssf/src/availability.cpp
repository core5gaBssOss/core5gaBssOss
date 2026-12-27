#include "availability.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <stdexcept>
#include <utility>

#include "selection.hpp"

namespace nssf {
namespace {

using nlohmann::json;

constexpr std::size_t kLongestPattern = 256;

std::string lower(std::string s) {
    std::ranges::transform(
        s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string text(const json& j, const char* key) {
    const auto it = j.is_object() ? j.find(key) : j.end();
    return j.is_object() && it != j.end() && it->is_string() ? it->get<std::string>()
                                                             : std::string();
}

const json& list(const json& j, const char* key) {
    static const json none = json::array();
    if (!j.is_object()) {
        return none;
    }
    const auto it = j.find(key);
    return it != j.end() && it->is_array() ? *it : none;
}

bool same_network(const json& a, const json& b) {
    if (!a.is_object() || !b.is_object() || !a.contains("plmnId") || !b.contains("plmnId")) {
        return false;
    }
    return a["plmnId"] == b["plmnId"] && lower(text(a, "nid")) == lower(text(b, "nid"));
}

bool same_tai(const json& a, const json& b) {
    return same_network(a, b) && lower(text(a, "tac")) == lower(text(b, "tac"));
}

bool tac_in(const std::string& tac, const json& range) {
    if (const auto pattern = text(range, "pattern"); !pattern.empty()) {
        if (pattern.size() > kLongestPattern) {
            return false;
        }
        try {
            const std::regex wanted(pattern, std::regex::ECMAScript | std::regex::icase);
            return std::regex_search(tac, wanted);
        } catch (const std::regex_error&) {
            return false;
        }
    }
    // A TAC has four or six digits: only within one length is the order of the text the numbers'.
    const auto start = lower(text(range, "start"));
    const auto end = lower(text(range, "end"));
    return !start.empty() && tac.size() == start.size() && tac.size() == end.size() &&
           start <= tac && tac <= end;
}

// Whether two TaiRanges may share a TAI. A pattern counts as shared: a notification too many, not
// one too few.
bool ranges_meet(const json& a, const json& b) {
    if (!same_network(a, b)) {
        return false;
    }
    for (const auto& x : list(a, "tacRangeList")) {
        for (const auto& y : list(b, "tacRangeList")) {
            if (!text(x, "pattern").empty() || !text(y, "pattern").empty()) {
                return true;
            }
            const auto start = lower(text(x, "start"));
            const auto other = lower(text(y, "start"));
            if (start.size() == other.size() && start <= lower(text(y, "end")) &&
                other <= lower(text(x, "end"))) {
                return true;
            }
        }
    }
    return false;
}

std::vector<json> single_tais(const json& entry) {
    std::vector<json> out;
    if (entry.contains("tai")) {
        out.push_back(entry["tai"]);
    }
    for (const auto& tai : list(entry, "taiList")) {
        out.push_back(tai);
    }
    return out;
}

bool wants(const json& subscription, const json& tai) {
    return std::ranges::any_of(list(subscription, "taiList"),
                               [&](const json& t) { return same_tai(t, tai); }) ||
           std::ranges::any_of(list(subscription, "taiRangeList"),
                               [&](const json& r) { return tai_in_range(tai, r); });
}

} // namespace

bool has_feature(std::string_view features, int number) {
    const auto digit = static_cast<std::size_t>((number - 1) / 4);
    if (number < 1 || digit >= features.size()) {
        return false;
    }
    const char c = features[features.size() - 1 - digit];
    if (std::isxdigit(static_cast<unsigned char>(c)) == 0) {
        return false;
    }
    return ((std::stoi(std::string(1, c), nullptr, 16) >> ((number - 1) % 4)) & 1) != 0;
}

std::string common_features(const std::optional<std::string>& theirs, char ours) {
    const std::string own(1, ours);
    if (!theirs.has_value()) {
        return own;
    }
    int both = 0;
    for (int number = 1; number <= 4; ++number) {
        if (has_feature(own, number) && has_feature(*theirs, number)) {
            both |= 1 << (number - 1);
        }
    }
    return std::string(1, "0123456789abcdef"[both]);
}

bool tai_in_range(const json& tai, const json& tai_range) {
    if (!same_network(tai, tai_range)) {
        return false;
    }
    const auto tac = lower(text(tai, "tac"));
    return std::ranges::any_of(list(tai_range, "tacRangeList"),
                               [&](const json& range) { return tac_in(tac, range); });
}

bool covers(const json& entry, const json& tai) {
    if (!entry.is_object()) {
        return false;
    }
    return (entry.contains("tai") && same_tai(entry["tai"], tai)) ||
           std::ranges::any_of(list(entry, "taiList"),
                               [&](const json& t) { return same_tai(t, tai); }) ||
           std::ranges::any_of(list(entry, "taiRangeList"),
                               [&](const json& r) { return tai_in_range(tai, r); });
}

SliceRestrictions::SliceRestrictions(json setting, std::vector<json> partners)
    : rules_(std::move(setting)), partners_(std::move(partners)) {
    if (!rules_.is_array()) {
        throw std::invalid_argument("must be a list");
    }
    for (auto& rule : rules_) {
        for (const auto& [key, unused] : rule.items()) {
            static const std::set<std::string> known{"homePlmnId",
                                                     "homePlmnIdList",
                                                     "roamingRestriction",
                                                     "sNssaiList",
                                                     "taiList",
                                                     "taiRangeList"};
            if (!known.contains(key)) {
                throw std::invalid_argument("unknown \"" + key + "\"");
            }
        }
        auto checked = rule;
        const bool all = rule.value("roamingRestriction", false);
        if (all) { // homePlmnId "shall be ignored" then, so the operator need not give one
            checked["homePlmnId"] = {{"mcc", "000"}, {"mnc", "00"}};
        }
        (void)checked.get<sbi_gen::RestrictedSnssai>();
        if (list(rule, "sNssaiList").empty()) {
            throw std::invalid_argument("an empty sNssaiList");
        }
        for (const auto& tai : list(rule, "taiList")) {
            (void)tai.get<sbi_gen::Tai_CommonData>();
        }
        for (const auto& range : list(rule, "taiRangeList")) {
            (void)range.get<sbi_gen::TaiRange>();
        }
    }
}

namespace {

bool in_whole_network(const json& rule) {
    return list(rule, "taiList").empty() && list(rule, "taiRangeList").empty();
}

bool is_for(const json& rule, const json& plmn) {
    const auto& more = list(rule, "homePlmnIdList");
    return rule.value("roamingRestriction", false) || rule.value("homePlmnId", json()) == plmn ||
           std::ranges::find(more, plmn) != more.end();
}

void add_new(json& to, const json& items) {
    for (const auto& item : items) {
        if (std::ranges::find(to, item) == to.end()) {
            to.push_back(item);
        }
    }
}

} // namespace

std::vector<json> SliceRestrictions::of(const json& home_plmn,
                                        const std::optional<sbi_gen::Tai_CommonData>& tai) const {
    std::vector<json> out;
    for (const auto& rule : rules_) {
        if (is_for(rule, home_plmn) &&
            (in_whole_network(rule) || (tai.has_value() && covers(rule, json(*tai))))) {
            const auto& slices = list(rule, "sNssaiList");
            out.insert(out.end(), slices.begin(), slices.end());
        }
    }
    return out;
}

std::vector<json> SliceRestrictions::state(const json& entry,
                                           const std::vector<sbi_gen::Snssai>& catalog) const {
    // A restriction says something here only about a slice that the area has.
    const auto here = [&](const json& ext) {
        return std::ranges::any_of(catalog, [&](const auto& s) {
            const auto& supported = list(entry, "supportedSnssaiList");
            return ext_snssai_matches(ext, s) && std::ranges::any_of(supported, [&](const json& e) {
                       return ext_snssai_matches(e, s);
                   });
        });
    };
    // RestrictedSnssais, one for each network, of the rules that `applies` is true for.
    const auto restricted = [&](const auto& applies) {
        json out = json::array();
        std::vector<json> networks = partners_;
        for (const auto& rule : rules_) {
            if (rule.contains("homePlmnId") && !rule.value("roamingRestriction", false)) {
                networks.push_back(rule["homePlmnId"]);
            }
            const auto& more = list(rule, "homePlmnIdList");
            networks.insert(networks.end(), more.begin(), more.end());
        }
        std::set<std::string> done;
        for (const auto& plmn : networks) {
            if (!done.insert(plmn.dump()).second) {
                continue;
            }
            json slices = json::array();
            for (const auto& rule : rules_) {
                if (is_for(rule, plmn) && applies(rule)) {
                    for (const auto& ext : list(rule, "sNssaiList")) {
                        if (here(ext)) {
                            add_new(slices, json::array({ext}));
                        }
                    }
                }
            }
            if (!slices.empty()) {
                out.push_back({{"homePlmnId", plmn}, {"sNssaiList", std::move(slices)}});
            }
        }
        return out;
    };

    const auto& ranges = list(entry, "taiRangeList");
    std::vector<std::pair<json, json>> groups; // the restrictions, and the TAIs that have them
    bool first = true;
    for (const auto& tai : single_tais(entry)) {
        auto mine = restricted([&](const json& rule) {
            return in_whole_network(rule) || covers(rule, tai) ||
                   (first && std::ranges::any_of(ranges, [&](const json& range) {
                        const auto& single = list(rule, "taiList");
                        const auto& theirs = list(rule, "taiRangeList");
                        return std::ranges::any_of(
                                   single, [&](const json& t) { return tai_in_range(t, range); }) ||
                               std::ranges::any_of(
                                   theirs, [&](const json& r) { return ranges_meet(r, range); });
                    }));
        });
        first = false;
        const auto same = std::ranges::find(groups, mine, &std::pair<json, json>::first);
        if (same != groups.end()) {
            same->second.push_back(tai);
        } else {
            groups.emplace_back(std::move(mine), json::array({tai}));
        }
    }
    std::vector<json> out;
    for (auto& [slices, tais] : groups) {
        json one = entry;
        if (!out.empty()) {
            one.erase("taiRangeList"); // with the first one
        }
        one.erase("taiList");
        one["tai"] = tais[0];
        tais.erase(0);
        if (!tais.empty()) {
            one["taiList"] = std::move(tais);
        }
        if (!slices.empty()) {
            one["restrictedSnssaiList"] = std::move(slices);
        }
        out.push_back(std::move(one));
    }
    return out;
}

namespace {

// The NsagInfos that are about one of these S-NSSAIs, without the others.
json nsags_of(const json& reported, const std::vector<sbi_gen::Snssai>& snssais) {
    json out = json::array();
    for (auto nsag : reported) {
        json slices = json::array();
        for (const auto& s : list(nsag, "snssaiList")) {
            if (std::ranges::any_of(snssais,
                                    [&](const auto& w) { return ext_snssai_matches(s, w); })) {
                slices.push_back(s);
            }
        }
        if (!slices.empty()) {
            nsag["snssaiList"] = std::move(slices);
            out.push_back(std::move(nsag));
        }
    }
    return out;
}

} // namespace

std::vector<sbi_gen::NsagInfo> nsag_infos(const std::vector<json>& availability_infos,
                                          const std::vector<sbi_gen::Snssai>& snssais) {
    json out = json::array();
    for (const auto& info : availability_infos) {
        for (const auto& entry : list(info, "supportedNssaiAvailabilityData")) {
            add_new(out, nsags_of(list(entry, "nsagInfos"), snssais));
        }
    }
    return out.get<std::vector<sbi_gen::NsagInfo>>();
}

json authorize(const json& info,
               const std::vector<sbi_gen::Snssai>& catalog,
               const SliceRestrictions& restrictions) {
    json out = json::array();
    for (const auto& entry : list(info, "supportedNssaiAvailabilityData")) {
        json slices = json::array();
        for (const auto& ext : list(entry, "supportedSnssaiList")) {
            if (std::ranges::any_of(catalog,
                                    [&](const auto& s) { return ext_snssai_matches(ext, s); })) {
                slices.push_back(ext);
            }
        }
        if (slices.empty()) {
            continue;
        }
        json data = entry;
        data["supportedSnssaiList"] = std::move(slices);
        data.erase("restrictedSnssaiList"); // only the NSSF states it
        if (auto nsags = nsags_of(list(entry, "nsagInfos"), catalog); !nsags.empty()) {
            data["nsagInfos"] = std::move(nsags);
        } else {
            data.erase("nsagInfos");
        }
        for (auto& one : restrictions.state(data, catalog)) {
            out.push_back(std::move(one));
        }
    }
    return out;
}

json notification_data(const json& subscription, const Update& update) {
    json out = json::array();
    const auto& more = list(subscription, "additionalEvents");
    constexpr const char* event = "SNSSAI_STATUS_CHANGE_REPORT";
    if (text(subscription, "event") != event &&
        std::ranges::find(more, json(event)) == more.end()) {
        return out;
    }
    // 5.3.2.3.1: "when updated by another AMF".
    if (text(subscription, "amfId") == update.nf_id) {
        return out;
    }
    const auto set = lower(text(subscription, "amfSetId"));
    if (!set.empty() && !update.amf_set.empty() && set != lower(update.amf_set)) {
        return out;
    }
    const auto& ranges = list(subscription, "taiRangeList");
    const auto& tais = list(subscription, "taiList");
    const bool everywhere =
        subscription.value("allAmfSetTaiInd", false) || (tais.empty() && ranges.empty());
    const bool lists = has_feature(text(subscription, "supportedFeatures"), kOnssai);

    for (const auto& entry : update.authorized) {
        const auto single = single_tais(entry);
        if (lists) {
            const bool wanted =
                everywhere ||
                std::ranges::any_of(single,
                                    [&](const json& t) { return wants(subscription, t); }) ||
                std::ranges::any_of(tais, [&](const json& t) { return covers(entry, t); }) ||
                std::ranges::any_of(ranges, [&](const json& mine) {
                    return std::ranges::any_of(list(entry, "taiRangeList"),
                                               [&](const json& r) { return ranges_meet(mine, r); });
                });
            if (wanted) {
                out.push_back(entry);
            }
            continue;
        }
        // Without ONSSAI an entry is about one TAI. One inside a range can be named only when the
        // subscriber named it.
        std::set<std::string> told;
        const auto tell = [&](const json& tai) {
            if (!told.insert(tai.dump()).second) {
                return;
            }
            json one = entry;
            one.erase("taiList");
            one.erase("taiRangeList");
            one["tai"] = tai;
            out.push_back(std::move(one));
        };
        for (const auto& tai : single) {
            if (everywhere || wants(subscription, tai)) {
                tell(tai);
            }
        }
        for (const auto& tai : tais) {
            if (covers(entry, tai) &&
                std::ranges::none_of(single, [&](const json& t) { return same_tai(t, tai); })) {
                tell(tai);
            }
        }
    }
    return out;
}

} // namespace nssf
