#include "analytics_exposure.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::Response;

constexpr const char* kApi = "/3gpp-analyticsexposure/v1/";
constexpr const char* kInfo = "/nnwdaf-analyticsinfo/v1/analytics";
constexpr const char* kSubscriptions = "/nnwdaf-eventssubscription/v1/subscriptions";

// AnalyticsEvent, NwdafEvent and the feature of table 5.6.4-1 that an AF needs for it. The slice
// load is SLICE_LOAD_LEVEL at the NWDAF: NSI_LOAD_LEVEL is per network slice instance, and
// TS 29.522 table 5.6.3.3.4-1 NOTE 6 leaves instances out.
struct Event {
    std::string_view af;
    std::string_view nwdaf;
    unsigned feature;
};
constexpr std::array<Event, 15> kEvents{{
    {"UE_MOBILITY", "UE_MOBILITY", 1},
    {"UE_COMM", "UE_COMMUNICATION", 2},
    {"ABNORMAL_BEHAVIOR", "ABNORMAL_BEHAVIOUR", 3},
    {"CONGESTION", "USER_DATA_CONGESTION", 4},
    {"NETWORK_PERFORMANCE", "NETWORK_PERFORMANCE", 5},
    {"QOS_SUSTAINABILITY", "QOS_SUSTAINABILITY", 6},
    {"DISPERSION", "DISPERSION", 9},
    {"DN_PERFORMANCE", "DN_PERFORMANCE", 11},
    {"SERVICE_EXPERIENCE", "SERVICE_EXPERIENCE", 12},
    {"E2E_DATA_VOL_TRANS_TIME", "E2E_DATA_VOL_TRANS_TIME", 28},
    {"MOVEMENT_BEHAVIOUR", "MOVEMENT_BEHAVIOUR", 31},
    {"WLAN_PERFORMANCE", "WLAN_PERFORMANCE", 32},
    {"NS_LOAD_LEVEL", "SLICE_LOAD_LEVEL", 33},
    {"RELATIVE_PROXIMITY", "RELATIVE_PROXIMITY", 35},
    {"SIGNALLING_STORM", "SIGNALLING_STORM", 40},
}};

// Filter attributes whose name or type differs at the NWDAF. The others have the same name and
// type in both APIs.
enum class As { Same, List, Area, AreaList };
struct Renamed {
    std::string_view af;
    std::string_view subscribed; // EventSubscription; empty: not an attribute there
    std::string_view fetched;    // EventFilter of Nnwdaf_AnalyticsInfo
    As as;
};
constexpr std::array<Renamed, 14> kRenamed{{
    {"locArea", "networkArea", "networkArea", As::Area},
    {"visitedLocAreas", "visitedAreas", "visitedAreas", As::AreaList},
    {"dnn", "dnns", "dnns", As::List},
    {"snssai", "snssaia", "snssais", As::List},
    {"snssais", "snssaia", "snssais", As::Same},
    {"nwPerfReqs", "nwPerfRequs", "", As::Same},
    {"qosReq", "qosRequ", "qosRequ", As::Same},
    {"reptThlds", "congThresholds", "", As::Same},
    {"maxNumOfTopAppUl", "maxTopAppUlNbr", "maxTopAppUlNbr", As::Same},
    {"maxNumOfTopAppDl", "maxTopAppDlNbr", "maxTopAppDlNbr", As::Same},
    {"userDataConReq", "", "userDataConReqs", As::List},
    {"dataVlTrnsTmReqs", "", "dataVlTrnsTmRqs", As::Same},
    {"nsLevelThrds", "", "", As::Same}, // a map there, a list here: refused
    {"nsiIdInfos", "", "", As::Same},   // slice instances are not for an AF
}};

Response incorrect(const std::string& pointer, const std::string& why) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        why,
        "OPTIONAL_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), why)});
}

Response not_found() {
    return sbi_core::http2::problem_response(
        404, "Not Found", "No such analytics exposure subscription", "SUBSCRIPTION_NOT_FOUND");
}

Response failed(const std::string& why) {
    return sbi_core::http2::problem_response(500, "Internal Server Error", why, "SYSTEM_FAILURE");
}

Response not_offered() {
    return sbi_core::http2::problem_response(
        501, "Not Implemented", "no NWDAF is configured (nwdaf_base_url)", std::nullopt);
}

const Event* by_af(const std::string& name) {
    const auto* it = std::ranges::find(kEvents, name, &Event::af);
    return it == kEvents.end() ? nullptr : it;
}

const Event* by_nwdaf(const std::string& name) {
    const auto* it = std::ranges::find(kEvents, name, &Event::nwdaf);
    return it == kEvents.end() ? nullptr : it;
}

// The application errors of table 5.6.5.3-1, each with its status. Another error of a peer is
// ours to answer for.
Response relayed(const std::optional<sbi_core::http2::ClientResponse>& answer,
                 const std::string& peer) {
    static const std::map<std::string, int, std::less<>> known{
        {"BOTH_STAT_PRED_NOT_ALLOWED", 400},
        {"PREDICTION_NOT_ALLOWED", 400},
        {"USER_CONSENT_NOT_GRANTED", 403},
        {"NO_ROAMING_SUPPORT", 403},
        {"DATA_NOT_FOUND", 404},
        {"USER_NOT_FOUND", 404},
        {"GROUP_IDENTIFIER_NOT_FOUND", 404},
        {"UNAVAILABLE_DATA", 500},
        {"UNSATISFIED_REQUESTED_ANALYTICS_TIME", 500}};
    if (!answer) {
        return failed("the " + peer + " does not answer");
    }
    const auto problem = json::parse(answer->body, nullptr, false);
    const auto cause =
        problem.is_object() && problem.contains("cause") && problem.at("cause").is_string()
            ? problem.at("cause").get<std::string>()
            : std::string{};
    if (const auto it = known.find(cause); it != known.end()) {
        return sbi_core::http2::problem_response(
            it->second, "Analytics not available", "refused by the " + peer, cause);
    }
    if (answer->status == 400) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            "the " + peer + " cannot serve this request: " +
                (problem.is_object() ? problem.value("detail", std::string{}) : std::string{}),
            "UNSPECIFIED_MSG_FAILURE");
    }
    return failed("the " + peer + " answered " + std::to_string(answer->status));
}

// networkArea of a LocationArea5G, or why there is none.
std::expected<json, std::string> network_area(const json& loc_area) {
    if (loc_area.contains("geographicAreas") || loc_area.contains("civicAddresses")) {
        return std::unexpected("only nwAreaInfo is supported as an area");
    }
    if (!loc_area.contains("nwAreaInfo")) {
        return std::unexpected("the area is empty");
    }
    return loc_area.at("nwAreaInfo");
}

std::expected<void, Response>
add_filter(json& out, const json& filter, bool fetched, const std::string& where) {
    for (const auto& [name, value] : filter.items()) {
        const auto* rename = std::ranges::find(kRenamed, std::string_view(name), &Renamed::af);
        if (rename == kRenamed.end()) {
            out[name] = value;
            continue;
        }
        const std::string target(fetched ? rename->fetched : rename->subscribed);
        if (target.empty()) {
            return std::unexpected(incorrect(where + "/" + name, name + " is not supported"));
        }
        if (rename->as == As::Same) {
            out[target] = value;
        } else if (rename->as == As::List) {
            if (!out.contains(target)) { // next to its list, the single one adds nothing
                out[target] = json::array({value});
            }
        } else {
            const auto areas = rename->as == As::Area ? json::array({value}) : value;
            json translated = json::array();
            for (const auto& area : areas) {
                auto one = network_area(area);
                if (!one) {
                    return std::unexpected(incorrect(where + "/" + name, one.error()));
                }
                translated.push_back(std::move(*one));
            }
            out[target] = rename->as == As::Area ? translated.at(0) : translated;
        }
    }
    return {};
}

// SupportedFeatures (TS 29.571): hexadecimal, feature 1 is the lowest bit of the last digit.
std::string features_for(const std::string& asked) {
    std::set<unsigned> ours;
    for (const auto& event : kEvents) {
        ours.insert(event.feature);
    }
    std::string out;
    const auto digits = asked.size();
    for (std::size_t i = 0; i < digits; ++i) {
        const char c = asked[i];
        const unsigned value = c >= '0' && c <= '9'   ? static_cast<unsigned>(c - '0')
                               : c >= 'a' && c <= 'f' ? static_cast<unsigned>(c - 'a' + 10)
                               : c >= 'A' && c <= 'F' ? static_cast<unsigned>(c - 'A' + 10)
                                                      : 0U;
        unsigned kept = 0;
        for (unsigned bit = 0; bit < 4; ++bit) {
            const auto feature = static_cast<unsigned>((digits - 1 - i) * 4) + bit + 1;
            if ((value >> bit & 1U) != 0 && ours.contains(feature)) {
                kept |= 1U << bit;
            }
        }
        out.push_back("0123456789abcdef"[kept]);
    }
    return out.empty() ? "0" : out;
}

} // namespace

AnalyticsExposure::AnalyticsExposure(AnalyticsExposureConfig config,
                                     AfDocumentStore& store,
                                     Send send,
                                     Notify notify)
    : config_(std::move(config)), store_(store), send_(std::move(send)),
      notify_(std::move(notify)) {}

std::mutex& AnalyticsExposure::lock_of(const std::string& id) {
    return locks_[std::hash<std::string>{}(id) % locks_.size()];
}

AnalyticsExposure::Or<json> AnalyticsExposure::target(const json& tgt_ue,
                                                      const std::string& where) {
    const bool any = tgt_ue.value("anyUeInd", false);
    if (static_cast<int>(any) + static_cast<int>(tgt_ue.contains("gpsi")) +
            static_cast<int>(tgt_ue.contains("exterGroupId")) !=
        1) {
        return std::unexpected(
            incorrect(where, "one of gpsi, exterGroupId and anyUeInd must be given"));
    }
    if (any) {
        return json{{"anyUe", true}};
    }
    const bool user = tgt_ue.contains("gpsi");
    const auto url =
        config_.udm_base + "/nudm-sdm/v2/" +
        (user
             ? sbi_core::uri::encode_path_segment(tgt_ue.at("gpsi").get<std::string>()) +
                   "/id-translation-result"
             : "group-data/group-identifiers?ext-group-id=" +
                   sbi_core::uri::encode_query_value(tgt_ue.at("exterGroupId").get<std::string>()));
    const auto answer = send_("GET", url, "");
    if (!answer || answer->status != 200) {
        return std::unexpected(relayed(answer, "UDM"));
    }
    const auto found = json::parse(answer->body, nullptr, false);
    const char* name = user ? "supi" : "intGroupId";
    if (!found.is_object() || !found.contains(name) || !found.at(name).is_string()) {
        return std::unexpected(failed("the UDM names no " + std::string(name)));
    }
    return json{{user ? "supis" : "intGroupIds", json::array({found.at(name)})}};
}

std::optional<std::string> AnalyticsExposure::gpsi_of(const std::string& supi) {
    const auto answer =
        send_("GET",
              config_.udm_base + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
                  "/id-translation-result",
              "");
    if (!answer || answer->status != 200) {
        return std::nullopt;
    }
    const auto found = json::parse(answer->body, nullptr, false);
    return found.is_object() && found.contains("gpsi") && found.at("gpsi").is_string()
               ? std::optional(found.at("gpsi").get<std::string>())
               : std::nullopt;
}

json AnalyticsExposure::for_af(json value, bool hide_area) {
    if (value.is_array()) {
        for (auto& one : value) {
            one = for_af(std::move(one), hide_area);
        }
        return value;
    }
    if (!value.is_object()) {
        return value;
    }
    json gpsis = value.value("gpsis", json::array());
    for (const auto& supi : value.value("supis", json::array())) {
        const auto gpsi = gpsi_of(supi.get<std::string>());
        if (gpsi && std::ranges::find(gpsis, json(*gpsi)) == gpsis.end()) {
            gpsis.push_back(*gpsi);
        }
    }
    json out = json::object();
    for (auto& [name, one] : value.items()) {
        static const std::set<std::string, std::less<>> never{"supis",
                                                              "supi",
                                                              "intGroupIds",
                                                              "gpsis",
                                                              "nsiId",
                                                              "upfInfo",
                                                              "trafRateUeIds",
                                                              "packDelayUeIds",
                                                              "packLossUeIds"};
        static const std::set<std::string, std::less<>> own{"dnn", "dnns", "snssai", "snssais"};
        static const std::set<std::string, std::less<>> areas{
            "networkArea", "areaInfo", "ueLoc", "ueLocs", "spatialValidCon"};
        if (never.contains(name) || (config_.hide_dnn_and_slice && own.contains(name)) ||
            (hide_area && areas.contains(name))) {
            continue;
        }
        out[name] = for_af(std::move(one), hide_area);
    }
    if (!gpsis.empty()) {
        out["gpsis"] = std::move(gpsis);
    }
    return out;
}

json AnalyticsExposure::area_for_af(const json& network_area, bool hide_area) {
    // locArea is mandatory; all that LocationArea5G holds is optional.
    return hide_area ? json::object() : json{{"nwAreaInfo", network_area}};
}

json AnalyticsExposure::results(const json& from, bool fetched, bool hide_area) {
    json out = json::object();
    for (const char* same : {"start", "expiry"}) {
        if (from.contains(same)) {
            out[same] = from.at(same);
        }
    }
    const auto each = [&](const char* name, const char* as, const auto& make) {
        for (const auto& one : from.value(name, json::array())) {
            auto made = make(one);
            if (!made.is_null()) {
                out[as].push_back(std::move(made));
            }
        }
    };
    const auto keep = [&](const json& one) { return for_af(one, hide_area); };
    const auto with_area = [&](const char* area) {
        return [this, area, hide_area](const json& one) {
            auto made = for_af(one, hide_area);
            made.erase(area);
            made["locArea"] =
                area_for_af(one.contains(area) ? one.at(area) : json(json::object()), hide_area);
            return made;
        };
    };
    each("ueComms", "ueCommInfos", keep);
    each("svcExps", "svcExps", keep);
    each("dnPerfInfos", "dnPerfInfos", keep);
    each("movBehavInfos", "movBehavInfos", keep);
    each("relProxInfos", "relProxInfos", keep);
    each("signalStormInfos", "signalStorms", keep);
    each("dataVlTrnsTmInfos", fetched ? "dataVlTrnsTmInfos" : "dataVlTrnsTmIfs", keep);
    if (!fetched) { // AnalyticsData has no attribute for it
        each("disperInfos", "disperInfos", [this, hide_area](const json& one) {
            // A share of the data at a place or on a slice that the AF may not know tells nothing
            // (ADR-0941; the YAML has one of the two in each).
            auto made = for_af(one, hide_area);
            auto& all = made.at("disperCollects");
            std::erase_if(all.get_ref<json::array_t&>(), [](const json& part) {
                return !part.contains("ueLoc") && !part.contains("snssai");
            });
            return all.empty() ? json() : made;
        });
    }
    each("nwPerfs", "nwPerfInfos", with_area("networkArea"));
    each("qosSustainInfos", "qosSustainInfos", with_area("areaInfo"));
    each("wlanInfos", "wlanInfos", with_area("networkArea"));
    each("abnorBehavrs", "abnormalInfos", [this, hide_area](const json& one) {
        auto made = for_af(one, hide_area);
        // Behaviour of users that no AF may know: there is nothing to tell.
        return one.contains("supis") && !made.contains("gpsis") ? json() : made;
    });
    each("ueMobs", "ueMobilityInfos", [this, hide_area](const json& one) {
        auto made = for_af(one, hide_area);
        made.erase("locInfos");
        for (const auto& place : one.at("locInfos")) {
            auto info = for_af(place, hide_area);
            info.erase("distThreshold"); // not in UeLocationInfo
            json area = json::object();
            if (const auto nr = place.at("loc").find("nrLocation"); nr != place.at("loc").end()) {
                area = {{"tais", json::array({nr->at("tai")})},
                        {"ncgis", json::array({nr->at("ncgi")})}};
            } else if (const auto lte = place.at("loc").find("eutraLocation");
                       lte != place.at("loc").end()) {
                area = {{"tais", json::array({lte->at("tai")})},
                        {"ecgis", json::array({lte->at("ecgi")})}};
            }
            info["loc"] = area_for_af(area, hide_area);
            made["locInfo"].push_back(std::move(info));
        }
        return made;
    });
    // One congestion of one area each at the NWDAF.
    each("userDataCongInfos", "congestInfos", [this, hide_area](const json& one) {
        json analytics = for_af(one.at("congestionInfo"), hide_area);
        analytics["cngType"] = one.at("congestionInfo").at("congType");
        analytics["tmWdw"] = one.at("congestionInfo").at("timeIntev");
        analytics.erase("congType");
        analytics.erase("timeIntev");
        return json{{"locArea", area_for_af(one.at("networkArea"), hide_area)},
                    {"cngAnas", json::array({std::move(analytics)})}};
    });
    // The slices are the answer here, so they are told: an AF gets this event only where the
    // operator lets it ask, by its own slices.
    const auto slices = fetched ? from.value("sliceLoadLevelInfos", json::array())
                        : from.contains("sliceLoadLevelInfo")
                            ? json::array({from.at("sliceLoadLevelInfo")})
                            : json::array();
    for (const auto& level : slices) {
        for (const auto& slice : level.at("snssais")) {
            out[fetched ? "nsLoadLevelData" : "nsiLoadLevelData"].push_back(
                {{"loadLevelInformation", level.at("loadLevelInformation")}, {"snssai", slice}});
        }
    }
    return out;
}

Response AnalyticsExposure::fetch(const std::string& consumer, const json& request) {
    if (config_.nwdaf_base.empty()) {
        return not_offered();
    }
    const auto* event = by_af(request.at("analyEvent").get<std::string>());
    if (event == nullptr) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            "this analyEvent is not known",
            "MANDATORY_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer("/analyEvent"), "not known")});
    }
    std::string url = config_.nwdaf_base + kInfo + "?event-id=" + std::string(event->nwdaf);
    if (request.contains("analyRep")) {
        url += "&ana-req=" + sbi_core::uri::encode_query_value(request.at("analyRep").dump());
    }
    if (request.contains("analyEventFilter")) {
        json filter = json::object();
        if (auto done =
                add_filter(filter, request.at("analyEventFilter"), true, "/analyEventFilter");
            !done) {
            return done.error();
        }
        url += "&event-filter=" + sbi_core::uri::encode_query_value(filter.dump());
    }
    if (request.contains("tgtUe")) {
        const auto who = target(request.at("tgtUe"), "/tgtUe");
        if (!who) {
            return who.error();
        }
        url += "&tgt-ue=" + sbi_core::uri::encode_query_value(who->dump());
    }
    const auto answer = send_("GET", url, "");
    if (answer && answer->status == 204) {
        Response none;
        none.status = 204;
        return none;
    }
    if (answer && answer->status == 404) { // analytics that this NWDAF does not have
        return sbi_core::http2::problem_response(
            500, "Internal Server Error", "the NWDAF has no such analytics", "UNAVAILABLE_DATA");
    }
    if (!answer || answer->status != 200) {
        return relayed(answer, "NWDAF");
    }
    const auto data = json::parse(answer->body, nullptr, false);
    if (!data.is_object()) {
        return failed("the NWDAF's answer is not JSON");
    }
    json out;
    try {
        out = results(data,
                      true,
                      config_.hide_network_area &&
                          !config_.network_area_consumers.contains(consumer));
    } catch (const json::exception& e) {
        return failed(std::string("the NWDAF's answer: ") + e.what());
    }
    const bool any = std::ranges::any_of(out.items(), [](const auto& one) {
        return one.value().is_array() && !one.value().empty();
    });
    if (!any) {
        Response none;
        none.status = 204;
        return none;
    }
    out["timeStampGen"] = data.contains("timeStampGen")
                              ? data.at("timeStampGen")
                              : json(sbi_core::format_rfc3339(std::chrono::system_clock::now()));
    out["suppFeat"] = features_for(request.at("suppFeat").get<std::string>());
    return Response::json(200, out.dump());
}

AnalyticsExposure::Or<json>
AnalyticsExposure::at_nwdaf(const std::string& af_id, const std::string& id, const json& asked) {
    json out{{"eventSubscriptions", json::array()},
             {"notificationURI",
              config_.self_base + "/nnef-callback/v1/analytics-notify/" +
                  sbi_core::uri::encode_path_segment(af_id) + "/" + id},
             {"notifCorrId", id}};
    if (asked.contains("analyRepInfo")) {
        out["evtReq"] = asked.at("analyRepInfo");
    }
    const auto& events = asked.at("analyEventsSubs");
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto where = "/analyEventsSubs/" + std::to_string(i);
        const auto* event = by_af(events[i].at("analyEvent").get<std::string>());
        if (event == nullptr) {
            return std::unexpected(incorrect(where + "/analyEvent", "this event is not known"));
        }
        json one{{"event", event->nwdaf}};
        if (events[i].contains("analyEventFilter")) {
            if (auto done = add_filter(
                    one, events[i].at("analyEventFilter"), false, where + "/analyEventFilter");
                !done) {
                return std::unexpected(done.error());
            }
        }
        if (events[i].contains("tgtUe")) {
            auto who = target(events[i].at("tgtUe"), where + "/tgtUe");
            if (!who) {
                return std::unexpected(who.error());
            }
            one["tgtUe"] = std::move(*who);
        }
        out["eventSubscriptions"].push_back(std::move(one));
    }
    return out;
}

json AnalyticsExposure::event_for_af(const json& notification) {
    const auto* event = by_nwdaf(notification.at("event").get<std::string>());
    if (event == nullptr) {
        return {};
    }
    auto out = results(notification, false, config_.hide_network_area);
    out["analyEvent"] = event->af;
    out["timeStamp"] = notification.contains("timeStampGen")
                           ? notification.at("timeStampGen")
                           : json(sbi_core::format_rfc3339(std::chrono::system_clock::now()));
    for (const char* same : {"failNotifyCode", "rvWaitTime", "pauseInd", "resumeInd"}) {
        if (notification.contains(same)) {
            out[same] = notification.at(same);
        }
    }
    return out;
}

json AnalyticsExposure::as_resource(json asked, const json& answer) {
    for (const auto& one : answer.value("eventNotifications", json::array())) {
        if (auto made = event_for_af(one); !made.is_null()) {
            asked["eventNotifis"].push_back(std::move(made));
        }
    }
    for (const auto& one : answer.value("failEventReports", json::array())) {
        const auto* event = by_nwdaf(one.at("event").get<std::string>());
        if (event != nullptr) {
            asked["failEventReports"].push_back(
                {{"event", event->af}, {"failureCode", one.at("failureCode")}});
        }
    }
    return asked;
}

namespace {

// What the AF may not set, and the features both sides have.
json cleaned(json asked) {
    for (const char* of_answers : {"eventNotifis", "failEventReports", "self"}) {
        asked.erase(of_answers);
    }
    if (asked.contains("suppFeat")) {
        asked["suppFeat"] = features_for(asked.at("suppFeat").get<std::string>());
    }
    return asked;
}

} // namespace

Response AnalyticsExposure::create(const std::string& af_id,
                                   const std::string& consumer,
                                   const json& asked) {
    if (config_.nwdaf_base.empty()) {
        return not_offered();
    }
    const auto wanted = cleaned(asked);
    const auto made = store_.create(af_id, wanted, consumer);
    if (!made) {
        return sbi_core::http2::problem_response(500,
                                                 "Internal Server Error",
                                                 "no room for another analytics subscription",
                                                 "INSUFFICIENT_RESOURCES");
    }
    const auto& id = *made;
    const std::scoped_lock order(lock_of(id));
    const auto refuse = [&](Response why) {
        store_.remove(af_id, id);
        return why;
    };
    const auto body = at_nwdaf(af_id, id, wanted);
    if (!body) {
        return refuse(body.error());
    }
    const auto answer = send_("POST", config_.nwdaf_base + kSubscriptions, body->dump());
    if (!answer || answer->status != 201) {
        return refuse(relayed(answer, "NWDAF"));
    }
    const auto location = answer->headers.find("location");
    if (location == answer->headers.end()) {
        return refuse(failed("the NWDAF gave no Location"));
    }
    {
        const std::scoped_lock lock(mutex_);
        at_nwdaf_[id] = location->second.starts_with("/") ? config_.nwdaf_base + location->second
                                                          : location->second;
    }
    const auto told = json::parse(answer->body, nullptr, false);
    auto resp = Response::json(
        201, as_resource(wanted, told.is_object() ? told : json(json::object())).dump());
    resp.headers.emplace("location",
                         config_.self_base + kApi + sbi_core::uri::encode_path_segment(af_id) +
                             "/subscriptions/" + id);
    return resp;
}

Response
AnalyticsExposure::replace(const std::string& af_id, const std::string& id, const json& asked) {
    const std::scoped_lock order(lock_of(id));
    if (!store_.get(af_id, id)) {
        return not_found();
    }
    const auto wanted = cleaned(asked);
    const auto body = at_nwdaf(af_id, id, wanted);
    if (!body) {
        return body.error();
    }
    std::string location;
    {
        const std::scoped_lock lock(mutex_);
        location = at_nwdaf_.at(id);
    }
    const auto answer = send_("PUT", location, body->dump());
    if (!answer || (answer->status != 200 && answer->status != 204)) {
        return relayed(answer, "NWDAF");
    }
    store_.put(af_id, id, wanted);
    const auto told = json::parse(answer->body, nullptr, false);
    return Response::json(
        200, as_resource(wanted, told.is_object() ? told : json(json::object())).dump());
}

Response AnalyticsExposure::remove(const std::string& af_id, const std::string& id) {
    const std::scoped_lock order(lock_of(id));
    if (!store_.get(af_id, id)) {
        return not_found();
    }
    std::string location;
    {
        const std::scoped_lock lock(mutex_);
        location = at_nwdaf_.at(id);
    }
    const auto answer = send_("DELETE", location, "");
    if (!answer || (answer->status != 204 && answer->status != 404)) {
        return relayed(answer, "NWDAF"); // 4.4.14.1: then the resource stays
    }
    store_.remove(af_id, id);
    {
        const std::scoped_lock lock(mutex_);
        at_nwdaf_.erase(id);
    }
    Response resp;
    resp.status = 204;
    return resp;
}

Response AnalyticsExposure::notified(const std::string& af_id,
                                     const std::string& id,
                                     const json& notifications) {
    const auto resource = store_.get(af_id, id);
    if (!resource) {
        return not_found();
    }
    json events = json::array();
    json ended;
    try {
        for (const auto& notification : notifications) {
            for (const auto& one : notification.value("eventNotifications", json::array())) {
                if (auto made = event_for_af(one); !made.is_null()) {
                    events.push_back(std::move(made));
                }
            }
            if (notification.contains("termCause")) {
                ended = notification.at("termCause");
            }
        }
    } catch (const json::exception& e) {
        return sbi_core::http2::problem_response(
            400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
    }
    if (!events.empty()) {
        json out{{"notifId", resource->at("notifId")}, {"analyEventNotifs", std::move(events)}};
        if (!ended.is_null()) {
            out["termCause"] = ended;
        }
        notify_(af_id, resource->at("notifUri").get<std::string>(), out);
    }
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace nef
