#include "profile_filter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <regex>
#include <vector>

namespace nrf {
namespace {

using nlohmann::json;

// The member `key` when it is an array, else an empty array: a profile is stored as it was sent.
const json& list(const json& object, const char* key) {
    static const json kEmpty = json::array();
    if (!object.is_object()) {
        return kEmpty;
    }
    const auto it = object.find(key);
    return it != object.end() && it->is_array() ? *it : kEmpty;
}

const json& member(const json& object, const char* key) {
    static const json kNull;
    if (!object.is_object()) {
        return kNull;
    }
    const auto it = object.find(key);
    return it != object.end() ? *it : kNull;
}

bool contains(const json& array, const json& value) {
    return std::find(array.begin(), array.end(), value) != array.end();
}

bool overlap(const json& a, const json& b) {
    return std::any_of(a.begin(), a.end(), [&](const json& x) { return contains(b, x); });
}

std::string lower(const json& value) {
    std::string text = value.is_string() ? value.get<std::string>() : std::string{};
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

// The NF-specific information of a profile: `<name>` and every value of the map `<name>List`.
std::vector<json> infos(const json& profile, const std::string& name) {
    std::vector<json> found;
    if (const auto& one = member(profile, name.c_str()); one.is_object()) {
        found.push_back(one);
    }
    if (const auto& many = member(profile, (name + "List").c_str()); many.is_object()) {
        for (const auto& entry : many) {
            found.push_back(entry);
        }
    }
    return found;
}

// The NFServices of a profile: the array nfServices and the map nfServiceList.
std::vector<json> services(const json& profile) {
    std::vector<json> found;
    for (const char* key : {"nfServices", "nfServiceList"}) {
        if (const auto& all = member(profile, key); all.is_array() || all.is_object()) {
            for (const auto& service : all) {
                found.push_back(service);
            }
        }
    }
    return found;
}

// Snssai against an ExtSnssai of a profile (TS29571_CommonData.yaml): SdRange start/end or any SD.
bool slice_matches(const json& wanted, const json& offered) {
    if (!wanted.is_object() || !offered.is_object() ||
        member(wanted, "sst") != member(offered, "sst")) {
        return false;
    }
    if (member(offered, "wildcardSd") == json(true)) {
        return true;
    }
    const auto sd = lower(member(wanted, "sd"));
    if (sd == lower(member(offered, "sd"))) {
        return true;
    }
    const auto& ranges = list(offered, "sdRanges");
    return !sd.empty() && std::any_of(ranges.begin(), ranges.end(), [&](const json& range) {
        return lower(member(range, "start")) <= sd && sd <= lower(member(range, "end"));
    });
}

// perPlmnSnssaiList overrides sNssais; with neither, the NF serves any S-NSSAI (6.1.6.2.2).
bool serves_a_slice(const json& profile, const json& wanted) {
    std::vector<json> offered;
    const auto& per_plmn = list(profile, "perPlmnSnssaiList");
    for (const auto& entry : per_plmn) {
        const auto& slices = list(entry, "sNssaiList");
        offered.insert(offered.end(), slices.begin(), slices.end());
    }
    if (per_plmn.empty()) {
        const auto& slices = list(profile, "sNssais");
        if (slices.empty()) {
            return true;
        }
        offered.assign(slices.begin(), slices.end());
    }
    return std::any_of(wanted.begin(), wanted.end(), [&](const json& w) {
        return std::any_of(
            offered.begin(), offered.end(), [&](const json& o) { return slice_matches(w, o); });
    });
}

bool same_network(const json& a, const json& b) {
    return member(a, "plmnId") == member(b, "plmnId") &&
           lower(member(a, "nid")) == lower(member(b, "nid"));
}

bool tac_in(const std::string& tac, const json& range) {
    if (const auto& pattern = member(range, "pattern"); pattern.is_string()) {
        try {
            return std::regex_search(
                tac, std::regex(pattern.get<std::string>(), std::regex::ECMAScript));
        } catch (const std::regex_error&) {
            return false;
        }
    }
    const auto start = lower(member(range, "start"));
    const auto end = lower(member(range, "end"));
    return tac.size() == start.size() && start <= tac && tac <= end;
}

bool tai_in(const json& tai, const json& tai_range) {
    if (!same_network(tai, tai_range)) {
        return false;
    }
    const auto& ranges = list(tai_range, "tacRangeList");
    return std::any_of(ranges.begin(), ranges.end(), [&](const json& range) {
        return tac_in(lower(member(tai, "tac")), range);
    });
}

bool same_tai(const json& a, const json& b) {
    return same_network(a, b) && lower(member(a, "tac")) == lower(member(b, "tac"));
}

// Two TaiRanges given by start and end. A pattern is refused in a subscription, and one in a
// profile counts as overlapping: a notification too many, not one too few.
bool ranges_overlap(const json& a, const json& b) {
    if (!same_network(a, b)) {
        return false;
    }
    for (const auto& x : list(a, "tacRangeList")) {
        for (const auto& y : list(b, "tacRangeList")) {
            if (y.contains("pattern")) {
                return true;
            }
            const auto start = lower(member(x, "start"));
            const auto other = lower(member(y, "start"));
            if (start.size() == other.size() && start <= lower(member(y, "end")) &&
                other <= lower(member(x, "end"))) {
                return true;
            }
        }
    }
    return false;
}

// The taiList and taiRangeList of a condition against those of an NF. An NF that lists neither has
// stated no limit, and matches.
bool serves_the_area(const json& cond, const json& info) {
    const auto& want_tais = list(cond, "taiList");
    const auto& want_ranges = list(cond, "taiRangeList");
    const auto& tais = list(info, "taiList");
    const auto& ranges = list(info, "taiRangeList");
    if ((want_tais.empty() && want_ranges.empty()) || (tais.empty() && ranges.empty())) {
        return true;
    }
    for (const auto& want : want_tais) {
        for (const auto& tai : tais) {
            if (same_tai(want, tai)) {
                return true;
            }
        }
        for (const auto& range : ranges) {
            if (tai_in(want, range)) {
                return true;
            }
        }
    }
    for (const auto& want : want_ranges) {
        for (const auto& tai : tais) {
            if (tai_in(tai, want)) {
                return true;
            }
        }
        for (const auto& range : ranges) {
            if (ranges_overlap(want, range)) {
                return true;
            }
        }
    }
    return false;
}

bool absent_or_overlaps(const json& cond, const char* key, const json& offered) {
    const auto& wanted = list(cond, key);
    return wanted.empty() || overlap(wanted, offered);
}

template <typename Test> bool any_info(const json& profile, const char* name, const Test& test) {
    const auto found = infos(profile, name);
    return std::any_of(found.begin(), found.end(), test);
}

// Like any_info, for an NF of the right type that sent no such information at all.
template <typename Test>
bool any_info_or_none(const json& profile, const char* name, const Test& test) {
    const auto found = infos(profile, name);
    return found.empty() ? test(json::object()) : std::any_of(found.begin(), found.end(), test);
}

bool offers_service(const json& profile, const json& names) {
    const auto all = services(profile);
    return std::any_of(all.begin(), all.end(), [&](const json& service) {
        return contains(names, member(service, "serviceName"));
    });
}

bool in_group(const json& profile, const json& nf_type, const json& groups) {
    if (member(profile, "nfType") != nf_type) {
        return false;
    }
    // udmInfo, ausfInfo, udrInfo, pcfInfo, chfInfo, hssInfoList, bsfInfo, udsfInfo: `groupId`.
    return any_info(profile, (lower(nf_type) + "Info").c_str(), [&](const json& info) {
        return contains(groups, member(info, "groupId"));
    });
}

bool in_scp_domain(const json& profile, const json& domains) {
    if (overlap(domains, list(profile, "scpDomains"))) {
        return true;
    }
    const auto& own = member(member(profile, "scpInfo"), "scpDomainInfoList"); // key: the domain
    return own.is_object() && std::any_of(domains.begin(), domains.end(), [&](const json& domain) {
               return domain.is_string() && own.contains(domain.get<std::string>());
           });
}

bool has_pattern(const json& cond) {
    for (const auto& range : list(cond, "taiRangeList")) {
        for (const auto& tacs : list(range, "tacRangeList")) {
            if (tacs.contains("pattern")) {
                return true;
            }
        }
    }
    return false;
}

constexpr std::array kAuthorizationAttributes{
    "allowedPlmns", "allowedSnpns", "allowedNfTypes", "allowedNfDomains", "allowedNssais"};

// NotificationData.nfProfile carries no allowed* attribute, on the profile or on a service.
json without_authorization(json profile) {
    for (const char* key : kAuthorizationAttributes) {
        profile.erase(key);
    }
    for (const char* services_key : {"nfServices", "nfServiceList"}) {
        if (profile.contains(services_key) && profile[services_key].is_structured()) {
            for (auto& service : profile[services_key]) {
                if (service.is_object()) {
                    for (const char* key : kAuthorizationAttributes) {
                        service.erase(key);
                    }
                }
            }
        }
    }
    return profile;
}

// The tokens of a JSON Pointer; an array index applies to every element of its array (NOTE 5).
std::vector<std::string> tokens(const std::string& pointer) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < pointer.size() && pointer[at] == '/') {
        const auto end = std::min(pointer.find('/', at + 1), pointer.size());
        auto token = pointer.substr(at + 1, end - at - 1);
        if (token == "-" ||
            (!token.empty() && std::all_of(token.begin(), token.end(), [](unsigned char c) {
                return std::isdigit(c) != 0;
            }))) {
            token = "*";
        }
        out.push_back(std::move(token));
        at = end;
    }
    return out;
}

bool is_prefix(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    return a.size() <= b.size() && std::equal(a.begin(), a.end(), b.begin());
}

bool change_is_monitored(const json& notif_condition, const json& changes) {
    const auto& only = list(notif_condition, "monitoredAttributes");
    const auto& except = list(notif_condition, "unmonitoredAttributes");
    return std::any_of(changes.begin(), changes.end(), [&](const json& change) {
        const auto path = tokens(change.at("path").get<std::string>());
        const auto listed = [&](const json& attributes, bool or_below) {
            return std::any_of(attributes.begin(), attributes.end(), [&](const json& attribute) {
                const auto wanted =
                    tokens(attribute.is_string() ? attribute.get<std::string>() : std::string{});
                return is_prefix(wanted, path) || (or_below && is_prefix(path, wanted));
            });
        };
        return only.empty() ? !listed(except, false) : listed(only, true);
    });
}

} // namespace

bool condition_matches(const json& cond, const json& profile) {
    const auto& type = member(cond, "conditionType");
    const auto& nf_type = member(profile, "nfType");
    if (type == "UPF_COND") {
        return nf_type == "UPF" && any_info_or_none(profile, "upfInfo", [&](const json& info) {
                   const auto& areas = list(info, "smfServingArea");
                   return (areas.empty() || absent_or_overlaps(cond, "smfServingArea", areas)) &&
                          serves_the_area(cond, info);
               });
    }
    if (type == "NWDAF_COND") {
        return nf_type == "NWDAF" &&
               (!cond.contains("snssaiList") ||
                serves_a_slice(profile, list(cond, "snssaiList"))) &&
               any_info_or_none(profile, "nwdafInfo", [&](const json& info) {
                   const auto& ids = list(cond, "analyticsIds");
                   return (ids.empty() || overlap(ids, list(info, "eventIds")) ||
                           overlap(ids, list(info, "nwdafEvents"))) &&
                          absent_or_overlaps(
                              cond, "servingNfTypeList", list(info, "servingNfTypeList")) &&
                          absent_or_overlaps(
                              cond, "servingNfSetIdList", list(info, "servingNfSetIdList")) &&
                          serves_the_area(cond, info);
               });
    }
    if (type == "DCCF_COND") {
        return nf_type == "DCCF" && any_info_or_none(profile, "dccfInfo", [&](const json& info) {
                   return absent_or_overlaps(
                              cond, "servingNfTypeList", list(info, "servingNfTypeList")) &&
                          absent_or_overlaps(
                              cond, "servingNfSetIdList", list(info, "servingNfSetIdList")) &&
                          serves_the_area(cond, info);
               });
    }
    if (type == "NEF_COND") {
        return nf_type == "NEF" &&
               (!cond.contains("snssaiList") ||
                serves_a_slice(profile, list(cond, "snssaiList"))) &&
               any_info_or_none(profile, "nefInfo", [&](const json& info) {
                   return absent_or_overlaps(
                       cond, "afEvents", list(member(info, "afEeData"), "afEvents"));
               });
    }
    if (type == "SERVICE_NAME_LIST_COND") {
        return offers_service(profile, list(cond, "serviceNameList"));
    }
    if (type == "NF_GROUP_LIST_COND") {
        return in_group(profile, member(cond, "nfType"), list(cond, "nfGroupIdList"));
    }
    if (!type.is_null()) {
        return false;
    }
    if (cond.contains("nfInstanceId")) {
        return lower(cond["nfInstanceId"]) == lower(member(profile, "nfInstanceId"));
    }
    if (cond.contains("nfInstanceIdList")) {
        const auto& ids = list(cond, "nfInstanceIdList");
        return std::any_of(ids.begin(), ids.end(), [&](const json& id) {
            return lower(id) == lower(member(profile, "nfInstanceId"));
        });
    }
    if (cond.contains("nfGroupId")) {
        return in_group(profile, member(cond, "nfType"), json::array({cond["nfGroupId"]}));
    }
    if (cond.contains("nfType")) {
        return nf_type == cond["nfType"];
    }
    if (cond.contains("serviceName")) {
        return offers_service(profile, json::array({cond["serviceName"]}));
    }
    if (cond.contains("amfSetId") || cond.contains("amfRegionId")) {
        return any_info(profile, "amfInfo", [&](const json& info) {
            const auto same = [&](const char* key) {
                return !cond.contains(key) || lower(cond[key]) == lower(member(info, key));
            };
            return same("amfSetId") && same("amfRegionId");
        });
    }
    if (cond.contains("guamiList")) {
        return any_info(profile, "amfInfo", [&](const json& info) {
            return overlap(list(cond, "guamiList"), list(info, "guamiList"));
        });
    }
    if (cond.contains("snssaiList")) {
        const auto& nsis = list(profile, "nsiList"); // not provided: any NSI
        return serves_a_slice(profile, list(cond, "snssaiList")) &&
               (nsis.empty() || absent_or_overlaps(cond, "nsiList", nsis));
    }
    if (cond.contains("nfServiceSetId")) {
        const auto all = services(profile);
        return (!cond.contains("nfSetId") ||
                contains(list(profile, "nfSetIdList"), cond["nfSetId"])) &&
               std::any_of(all.begin(), all.end(), [&](const json& service) {
                   return contains(list(service, "nfServiceSetIdList"), cond["nfServiceSetId"]);
               });
    }
    if (cond.contains("nfSetId")) {
        return contains(list(profile, "nfSetIdList"), cond["nfSetId"]);
    }
    if (cond.contains("scpDomains")) {
        const auto& types = list(cond, "nfTypeList");
        return (types.empty() || contains(types, nf_type)) &&
               in_scp_domain(profile, list(cond, "scpDomains"));
    }
    return false;
}

std::optional<SubscriptionProblem> subscription_problem(const json& data) {
    if (const auto& notif = member(data, "notifCondition");
        notif.contains("monitoredAttributes") && notif.contains("unmonitoredAttributes")) {
        return SubscriptionProblem{
            400,
            "NotifCondition carries monitoredAttributes and unmonitoredAttributes",
            "/notifCondition"};
    }
    if (!data.contains("subscrCond")) {
        return std::nullopt;
    }
    const auto& cond = data["subscrCond"];
    static constexpr std::array kTypes{"UPF_COND",
                                       "NWDAF_COND",
                                       "DCCF_COND",
                                       "NEF_COND",
                                       "SERVICE_NAME_LIST_COND",
                                       "NF_GROUP_LIST_COND"};
    static constexpr std::array kMembers{"nfInstanceId",
                                         "nfInstanceIdList",
                                         "nfType",
                                         "serviceName",
                                         "amfSetId",
                                         "amfRegionId",
                                         "guamiList",
                                         "snssaiList",
                                         "nfServiceSetId",
                                         "nfSetId",
                                         "scpDomains"};
    const auto& type = member(cond, "conditionType");
    const bool known =
        type.is_null() ? std::any_of(kMembers.begin(),
                                     kMembers.end(),
                                     [&](const char* key) { return !member(cond, key).is_null(); })
                       : std::any_of(kTypes.begin(), kTypes.end(), [&](const char* name) {
                             return type == name;
                         });
    if (!known) {
        return SubscriptionProblem{
            400, "subscrCond is none of the alternatives of SubscrCond", "/subscrCond"};
    }
    for (const char* key : {"mlAnalyticsList",
                            "pfdData",
                            "gpsiRanges",
                            "externalGroupIdentifiersRanges",
                            "servedFqdnList"}) {
        if (cond.contains(key)) {
            return SubscriptionProblem{501,
                                       std::string("this NRF does not filter on ") + key,
                                       std::string("/subscrCond/") + key};
        }
    }
    if (has_pattern(cond)) {
        return SubscriptionProblem{501,
                                   "this NRF does not filter on a TAC pattern, use start and end",
                                   "/subscrCond/taiRangeList"};
    }
    return std::nullopt;
}

DiscoveryRequester subscription_requester(const json& data) {
    const auto text = [&](const char* key) -> std::optional<std::string> {
        const auto& value = member(data, key);
        return value.is_string() ? std::make_optional(value.get<std::string>()) : std::nullopt;
    };
    return {.nf_type = text("reqNfType"),
            .plmns = member(data, "reqPlmnList"),
            .snssais = member(data, "reqSnssais"),
            .fqdn = text("reqNfFqdn")};
}

std::optional<json> notification_for(const json& data,
                                     const std::string& nf_instance_uri,
                                     const std::optional<json>& before,
                                     const std::optional<json>& after) {
    const std::string event = !before  ? "NF_REGISTERED"
                              : !after ? "NF_DEREGISTERED"
                                       : "NF_PROFILE_CHANGED";
    if (data.contains("reqNotifEvents") && !contains(list(data, "reqNotifEvents"), event)) {
        return std::nullopt;
    }
    const auto requester = subscription_requester(data);
    const auto authorized = [&](const std::optional<json>& profile) {
        return profile.has_value() && profile_discoverable_by(*profile, requester);
    };
    const auto monitored = [&](const std::optional<json>& profile) {
        return authorized(profile) &&
               (!data.contains("subscrCond") || condition_matches(data["subscrCond"], *profile)) &&
               absent_or_overlaps(data, "servingScope", list(*profile, "servingScope"));
    };
    const bool was = monitored(before);
    const bool is = monitored(after);
    if (!was && !is) {
        return std::nullopt;
    }
    json body{{"event", event}, {"nfInstanceUri", nf_instance_uri}};
    if (!after) {
        return body;
    }
    // A subscriber no longer authorized for the NF gets the profile it could see, not the new one.
    const json shown = without_authorization(authorized(after) ? *after : *before);
    if (before) {
        if (was != is) {
            body["conditionEvent"] = is ? "NF_ADDED" : "NF_REMOVED";
        } else {
            const json changes = json::diff(without_authorization(*before), shown);
            if (changes.empty() || !change_is_monitored(member(data, "notifCondition"), changes)) {
                return std::nullopt;
            }
        }
    }
    body["nfProfile"] = shown;
    return body;
}

namespace {

bool same_dnn(const json& offered, const std::string& wanted) {
    return offered == "*" || lower(offered) == lower(json(wanted));
}

// One SmfInfo or UpfInfo. `slices` is null when none is asked for.
bool info_serves(const json& info,
                 const char* items_key,
                 const char* dnns_key,
                 const json& slices,
                 const std::string& dnn) {
    const auto& items = list(info, items_key);
    return items.empty() || std::any_of(items.begin(), items.end(), [&](const json& item) {
               const bool slice = !slices.is_array() ||
                                  std::any_of(slices.begin(), slices.end(), [&](const json& want) {
                                      return slice_matches(want, member(item, "sNssai"));
                                  });
               const auto& dnns = list(item, dnns_key);
               return slice && (dnn.empty() || dnns.empty() ||
                                std::any_of(dnns.begin(), dnns.end(), [&](const json& entry) {
                                    return same_dnn(member(entry, "dnn"), dnn);
                                }));
           });
}

// ADR-0977. What a PCF does not say, it does not support (the default of each member is false).
bool pcf_supports(const json& profile, const json& wanted) {
    const auto has = [&](const json& info) {
        return std::all_of(wanted.items().begin(), wanted.items().end(), [&](const auto& want) {
            const auto& there = member(info, want.key().c_str());
            if (want.value().is_boolean()) {
                return (there == json(true)) == want.value().template get<bool>();
            }
            return std::all_of(want.value().items().begin(),
                               want.value().items().end(),
                               [&](const auto& capability) {
                                   return capability.value() != json(true) ||
                                          member(there, capability.key().c_str()) == json(true);
                               });
        });
    };
    return any_info_or_none(profile, "pcfInfo", has);
}

} // namespace

std::optional<json> profile_serving(const json& profile, const ServedQuery& query) {
    if (query.snssais.is_array() && !serves_a_slice(profile, query.snssais)) {
        return std::nullopt;
    }
    const auto type = lower(member(profile, "nfType"));
    if (query.guami.is_object() && type == "amf" &&
        !any_info(profile, "amfInfo", [&](const json& info) {
            return overlap(json::array({query.guami}), list(info, "guamiList"));
        })) {
        return std::nullopt;
    }
    for (const auto& [key, wanted] : {std::pair{"amfRegionId", &query.amf_region_id},
                                      std::pair{"amfSetId", &query.amf_set_id}}) {
        if (!wanted->empty() && type == "amf" &&
            !any_info(profile, "amfInfo", [&](const json& info) {
                return lower(member(info, key)) == lower(json(*wanted));
            })) {
            return std::nullopt;
        }
    }
    if (type == "pcf" && !query.pcf_info.empty() && !pcf_supports(profile, query.pcf_info)) {
        return std::nullopt;
    }
    const bool smf = type == "smf";
    const bool ok = any_info_or_none(profile, (type + "Info").c_str(), [&](const json& info) {
        if (!query.tai.is_null() && !serves_the_area({{"taiList", {query.tai}}}, info)) {
            return false;
        }
        if (smf || type == "upf") {
            return info_serves(info,
                               smf ? "sNssaiSmfInfoList" : "sNssaiUpfInfoList",
                               smf ? "dnnSmfInfoList" : "dnnUpfInfoList",
                               query.snssais,
                               query.dnn);
        }
        if (type == "pcf" || type == "bsf") {
            const auto& dnns = list(info, "dnnList");
            return query.dnn.empty() || dnns.empty() ||
                   std::any_of(dnns.begin(), dnns.end(), [&](const json& entry) {
                       return same_dnn(entry, query.dnn);
                   });
        }
        return true;
    });
    if (!ok) {
        return std::nullopt;
    }
    std::optional<json> shown;
    shown.emplace(profile);
    if (query.snssais.is_array() && profile.contains("sNssais")) {
        json served = json::array();
        for (const auto& offered : list(profile, "sNssais")) {
            if (std::any_of(query.snssais.begin(), query.snssais.end(), [&](const json& want) {
                    return slice_matches(want, offered);
                })) {
                served.push_back(offered);
            }
        }
        (*shown)["sNssais"] = served;
        if (served.empty()) {
            shown->erase("sNssais"); // the match came from perPlmnSnssaiList
        }
    }
    return shown;
}

} // namespace nrf
