#include "asti.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace tsctsf {
namespace {

using nlohmann::json;
using sbi_core::http2::Response;

constexpr const char* kApi = "/ntsctsf-asti/v1/configurations/";
constexpr const char* kCallback = "/ntsctsf-callback/v1/";
constexpr const char* kContexts = "/npcf-am-policyauthorization/v1/app-am-contexts";
constexpr const char* kPcfHere = "PCF_UE_BINDING_REGISTRATION"; // TS 29.521 BsfEvent
constexpr const char* kPcfGone = "PCF_UE_BINDING_DEREGISTRATION";
constexpr const char* kPresence = "PRESENCE_IN_AOI_REPORT"; // TS 29.518 AmfEventType
// TS 29.565 table 6.3.8-1: CoverageAreaSupport 1, ASTIConfigReport 2, SupportReport 4.
constexpr unsigned kFeatures = 0b1011;
constexpr unsigned kSupportReport = 0b1000;
constexpr std::int64_t kLargestBudget = 1'000'000; // ns, TS 38.413 9.3.1.220

Response incorrect(const std::string& pointer, const std::string& why) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        why,
        "OPTIONAL_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), why)});
}

Response no_answer(const std::string& of) {
    return sbi_core::http2::problem_response(
        500, "Internal Server Error", "The " + of + " gave no answer", "SYSTEM_FAILURE");
}

Response not_found() {
    return sbi_core::http2::problem_response(
        404, "Not Found", "No such ASTI configuration", std::nullopt);
}

unsigned features_of(const json& data) {
    const auto text = data.value("suppFeat", std::string{});
    if (text.empty()) {
        return 0;
    }
    const auto c = std::tolower(static_cast<unsigned char>(text.back()));
    return std::isdigit(c) != 0   ? static_cast<unsigned>(c - '0')
           : c >= 'a' && c <= 'f' ? static_cast<unsigned>(c - 'a' + 10)
                                  : 0;
}

json body_of(const Asti::Answer& answer) {
    return answer ? json::parse(answer->body, nullptr, false) : json();
}

json normal_tai(const json& plmn, const std::string& tac) {
    auto upper = tac;
    std::ranges::transform(
        upper, upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return {{"plmnId", {{"mcc", plmn.at("mcc")}, {"mnc", plmn.at("mnc")}}}, {"tac", upper}};
}

// covReq (ServiceAreaCoverageInfo) as Tai objects.
json areas_of(const json& cov_req, const json& serving_plmn) {
    json out = json::array();
    for (const auto& info : cov_req) {
        const auto& plmn =
            info.contains("servingNetwork") ? info.at("servingNetwork") : serving_plmn;
        for (const auto& tac : info.at("tacList")) {
            out.push_back(normal_tai(plmn, tac.get<std::string>()));
        }
    }
    return out;
}

std::optional<Asti::Clock::time_point> time_of(const json& validity, const char* key) {
    return validity.contains(key) ? sbi_core::parse_rfc3339(validity.at(key).get<std::string>())
                                  : std::nullopt;
}

std::string text_of(const char* key, const json& from) {
    return from.is_object() ? from.value(key, std::string{}) : std::string{};
}

// The path of a Location, which may be absolute.
std::string path_of(const std::string& location) {
    const auto scheme = location.find("://");
    const auto path = scheme == std::string::npos ? 0 : location.find('/', scheme + 3);
    return path == std::string::npos ? std::string{} : location.substr(path);
}

std::string pcf_root(const json& info) { // PcfForUeInfo
    if (info.contains("pcfIpEndPoints") && !info.at("pcfIpEndPoints").empty()) {
        const auto& point = info.at("pcfIpEndPoints").front();
        if (point.contains("ipv4Address")) {
            return "https://" + point.at("ipv4Address").get<std::string>() + ":" +
                   std::to_string(point.value("port", 443));
        }
    }
    const auto name = info.value("pcfFqdn", std::string{});
    return name.empty() ? name : "https://" + name;
}

} // namespace

Asti::Asti(Settings settings, Outside outside)
    : settings_(std::move(settings)), outside_(std::move(outside)) {}

std::mutex& Asti::lock_of(const std::string& supi) {
    return locks_[std::hash<std::string>{}(supi) % locks_.size()];
}

std::optional<std::string> Asti::supi_of(const std::string& gpsi, std::optional<Refused>& refused) {
    const auto resp = outside_.udm("GET",
                                   "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(gpsi) +
                                       "/id-translation-result",
                                   {});
    if (resp && resp->status == 404) {
        return std::nullopt;
    }
    const auto supi = resp && resp->status == 200 ? text_of("supi", body_of(resp)) : std::string{};
    if (supi.empty()) {
        refused = Refused{no_answer("UDM")};
        return std::nullopt;
    }
    return supi;
}

std::optional<Asti::Refused> Asti::resolve(const json& wanted, Configuration& out) {
    std::optional<Refused> refused;
    if (wanted.contains("supis")) {
        for (const auto& supi : wanted.at("supis")) {
            out.targets[supi.get<std::string>()];
        }
    } else if (wanted.contains("gpsis")) {
        for (const auto& gpsi : wanted.at("gpsis")) {
            const auto supi = supi_of(gpsi.get<std::string>(), refused);
            if (refused) {
                return refused;
            }
            if (supi) {
                out.targets[*supi].gpsi = gpsi;
            }
        }
    } else {
        const bool external = wanted.contains("exterGrpId");
        const auto resp = outside_.udm(
            "GET",
            std::string("/nudm-sdm/v2/group-data/group-identifiers?ue-id-ind=true&") +
                (external ? "ext-group-id=" : "int-group-id=") +
                sbi_core::uri::encode_query_value(
                    wanted.at(external ? "exterGrpId" : "interGrpId").get<std::string>()),
            {});
        if (!resp || (resp->status != 200 && resp->status != 404)) {
            return Refused{no_answer("UDM")};
        }
        const auto group = resp->status == 200 ? body_of(resp) : json::object();
        for (const auto& ue : group.value("ueIdList", json::array())) {
            auto& target = out.targets[ue.at("supi").get<std::string>()];
            if (external && !ue.value("gpsiList", json::array()).empty()) {
                target.gpsi = ue.at("gpsiList").front();
            }
        }
    }
    if (out.targets.empty()) {
        return Refused{sbi_core::http2::problem_response(
            404, "Not Found", "The UDM knows none of the UEs", std::nullopt)};
    }
    return std::nullopt;
}

// TS 23.501 5.27.1.11.
std::optional<Asti::Refused>
Asti::check_subscriber(const std::string& supi, Configuration& config, bool& allowed) {
    allowed = false;
    auto& target = config.targets.at(supi);
    const auto resp = outside_.udm(
        "GET", "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) + "/time-sync-data", {});
    if (!resp || (resp->status != 200 && resp->status != 404)) {
        return Refused{no_answer("UDM")};
    }
    const auto data = resp->status == 200 ? body_of(resp) : json::object();
    const auto info = data.is_object() ? data.value("afReqAuthorizations", json::object())
                                             .value("astiAllowedInfo", json::object())
                                       : json::object();
    if (!info.value("astiAllowed", false)) {
        return std::nullopt;
    }
    if (info.contains("uuTimeSyncErrBdgt")) {
        const auto least = info.at("uuTimeSyncErrBdgt").get<std::int64_t>();
        if (!config.data.at("asTimeDisParam").contains("timeSyncErrBdgt")) {
            target.budget = std::max(target.budget, least);
        } else if (target.budget < least) {
            return std::nullopt;
        }
    }
    if (info.contains("tempVals") &&
        std::ranges::none_of(info.at("tempVals"), [&](const json& period) {
            const auto from = time_of(period, "startTime");
            const auto to = time_of(period, "stopTime");
            // A start in the past means now (TS 23.502 4.15.9.4 step 6b).
            const auto start = std::max(config.start.value_or(outside_.now()), outside_.now());
            return (!from || *from <= start) && (!to || (config.stop && *config.stop <= *to));
        })) {
        return std::nullopt;
    }
    if (info.contains("coverageArea")) {
        json authorised = json::array();
        for (const auto& tai : info.at("coverageArea")) {
            authorised.push_back(normal_tai(tai.at("plmnId"), tai.at("tac").get<std::string>()));
        }
        if (target.areas.is_null()) {
            target.areas = std::move(authorised);
        } else {
            json both = json::array();
            for (const auto& tai : target.areas) {
                if (std::ranges::find(authorised, tai) != authorised.end()) {
                    both.push_back(tai);
                }
            }
            if (both.empty()) {
                return std::nullopt;
            }
            target.areas = std::move(both);
        }
    }
    allowed = true;
    return std::nullopt;
}

std::optional<Asti::Refused> Asti::authorise(const json& wanted, Configuration& out) {
    int kinds = 0;
    for (const char* key : {"supis", "gpsis", "interGrpId", "exterGrpId"}) {
        kinds += wanted.contains(key) ? 1 : 0;
    }
    if (kinds != 1) {
        return Refused{incorrect("/supis",
                                 "one of supis, gpsis, interGrpId and exterGrpId must be present, "
                                 "and only one")};
    }
    out.data = answer_of(wanted);
    const auto& param = out.data.at("asTimeDisParam");
    out.enabled = param.value("asTimeDisEnabled", false);
    if (const auto validity = param.find("tempValidity"); validity != param.end()) {
        out.start = time_of(*validity, "startTime");
        out.stop = time_of(*validity, "stopTime");
        if (out.stop && (*out.stop <= outside_.now() || (out.start && *out.stop <= *out.start))) {
            return Refused{incorrect("/asTimeDisParam/tempValidity/stopTime",
                                     "is in the past or not after startTime")};
        }
    }
    auto budget = settings_.default_error_budget_ns;
    if (param.contains("timeSyncErrBdgt")) {
        budget = param.at("timeSyncErrBdgt").get<std::int64_t>();
        if (budget < 1) {
            return Refused{incorrect("/asTimeDisParam/timeSyncErrBdgt", "must be 1 ns or more")};
        }
    }
    if (auto refused = resolve(wanted, out)) {
        return refused;
    }
    const auto areas =
        wanted.contains("covReq") ? areas_of(wanted.at("covReq"), settings_.serving_plmn) : json();
    for (auto one = out.targets.begin(); one != out.targets.end();) {
        one->second.budget = std::min(budget, kLargestBudget);
        one->second.areas = areas;
        bool allowed = false;
        if (auto refused = check_subscriber(one->first, out, allowed)) {
            return refused;
        }
        one = allowed ? std::next(one) : out.targets.erase(one);
    }
    if (out.targets.empty()) {
        // 5.4.2.2.2: the cause only with the feature SupportReport.
        const bool report = (features_of(wanted) & kSupportReport) != 0;
        return Refused{sbi_core::http2::problem_response(
            403,
            "Forbidden",
            "The subscription of no UE allows this time distribution",
            report ? std::optional<std::string>("UE_SERVICE_NOT_AUTHORIZED") : std::nullopt)};
    }
    return std::nullopt;
}

json Asti::answer_of(const json& wanted) const {
    auto out = wanted;
    auto& param = out["asTimeDisParam"];
    param.erase("clkQltDetLvl"); // without the feature NetTimeSyncStatus
    param.erase("clkQltAcptCri");
    if (wanted.contains("suppFeat")) {
        const auto common = features_of(wanted) & kFeatures;
        out["suppFeat"] = std::string(1, "0123456789abcdef"[common]);
    }
    return out;
}

Response Asti::create(const json& wanted) {
    {
        const std::lock_guard lock(mutex_);
        if (configurations_.size() >= settings_.max_configurations) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "No more ASTI configurations fit",
                                                     "INSUFFICIENT_RESOURCES");
        }
    }
    Configuration config;
    if (auto refused = authorise(wanted, config)) {
        return refused->response;
    }
    const auto id = sbi_core::generate_uuid_v4();
    const auto body = config.data.dump();
    {
        const std::lock_guard lock(mutex_);
        configurations_[id] = std::move(config);
    }
    const auto ues = ues_of(id);
    for (const auto& supi : ues) {
        follow(supi);
    }
    watch(id);
    for (const auto& supi : ues) {
        settle(id, supi);
    }
    spdlog::info("tsctsf: ASTI configuration {} for {} UE(s)", id, ues.size());
    Response resp;
    resp.status = 201;
    resp.headers.emplace("content-type", "application/json");
    resp.headers.emplace("location", settings_.self_base + kApi + id);
    resp.body = body;
    return resp;
}

Response Asti::replace(const std::string& id, const json& wanted) {
    {
        const std::lock_guard lock(mutex_);
        if (!configurations_.contains(id)) {
            return not_found();
        }
    }
    Configuration config;
    if (auto refused = authorise(wanted, config)) {
        return refused->response;
    }
    const auto body = config.data.dump();
    std::vector<std::string> added;
    std::vector<std::string> removed;
    std::vector<std::string> contexts;
    {
        const std::lock_guard lock(mutex_);
        const auto found = configurations_.find(id);
        if (found == configurations_.end()) {
            return not_found();
        }
        auto& before = found->second;
        for (auto& [supi, target] : config.targets) {
            const auto old = before.targets.find(supi);
            if (old == before.targets.end()) {
                added.push_back(supi);
                continue;
            }
            target.context = old->second.context;
            target.given = old->second.given;
            target.active = old->second.active;
            if (target.areas == old->second.areas) {
                target.seen_by = old->second.seen_by;
            }
        }
        for (const auto& [supi, target] : before.targets) {
            if (!config.targets.contains(supi)) {
                removed.push_back(supi);
                contexts.push_back(target.context);
            }
        }
        config.at_amfs = std::move(before.at_amfs);
        before = std::move(config);
    }
    for (const auto& supi : added) {
        follow(supi);
    }
    for (std::size_t i = 0; i < removed.size(); ++i) {
        const std::lock_guard one(lock_of(removed[i]));
        end_context(contexts[i]);
        unfollow(removed[i]);
    }
    watch(id);
    for (const auto& supi : ues_of(id)) {
        settle(id, supi);
    }
    return Response::json(200, body);
}

Response Asti::remove(const std::string& id) {
    Configuration gone;
    {
        const std::lock_guard lock(mutex_);
        const auto found = configurations_.find(id);
        if (found == configurations_.end()) {
            return not_found();
        }
        gone = std::move(found->second);
        configurations_.erase(found);
    }
    unwatch(gone.at_amfs);
    for (const auto& [supi, target] : gone.targets) {
        const std::lock_guard one(lock_of(supi)); // settle() sees that the configuration is gone
        end_context(target.context);
        unfollow(supi);
    }
    Response resp;
    resp.status = 204;
    return resp;
}

Response Asti::status(const json& request) {
    const bool by_gpsi = request.contains("gpsis");
    if (by_gpsi == request.contains("supis")) {
        return incorrect("/supis", "one of supis and gpsis must be present, and only one");
    }
    json active = json::array();
    json inactive = json::array();
    for (const auto& name : request.at(by_gpsi ? "gpsis" : "supis")) {
        std::optional<Refused> refused;
        const auto supi = by_gpsi ? supi_of(name.get<std::string>(), refused)
                                  : std::optional(name.get<std::string>());
        if (refused) {
            return refused->response;
        }
        std::optional<std::int64_t> budget;
        if (supi) {
            const std::lock_guard lock(mutex_);
            for (const auto& [id, config] : configurations_) {
                const auto target = config.targets.find(*supi);
                if (target != config.targets.end() && target->second.active) {
                    budget =
                        std::min(budget.value_or(target->second.budget), target->second.budget);
                }
            }
        }
        if (budget) {
            active.push_back({{by_gpsi ? "gpsi" : "supi", name}, {"timeSyncErrBdgt", *budget}});
        } else {
            inactive.push_back(name);
        }
    }
    json out = json::object();
    if (!active.empty()) {
        out["activeUes"] = std::move(active);
    }
    if (!inactive.empty()) {
        out[by_gpsi ? "inactiveGpsis" : "inactiveUes"] = std::move(inactive);
    }
    return Response::json(200, out.dump());
}

// --- the PCF for the UE, from the BSF (TS 23.502 4.15.9.4 steps 7 and 8) ---

bool Asti::subscribe_at_bsf(const std::string& supi) {
    const json body{{"events", json::array({kPcfHere, kPcfGone})},
                    {"notifUri",
                     settings_.self_base + kCallback + "pcf-for-ue/" +
                         sbi_core::uri::encode_path_segment(supi)},
                    {"notifCorreId", supi},
                    {"supi", supi}};
    const auto resp = outside_.bsf("POST", "/nbsf-management/v1/subscriptions", body.dump());
    const auto location = resp && resp->status == 201 ? resp->headers.find("location")
                                                      : decltype(resp->headers.end()){};
    if (!resp || resp->status != 201 || location == resp->headers.end()) {
        spdlog::warn("tsctsf: the BSF did not take the subscription for {} ({})",
                     supi,
                     resp ? resp->status : 0);
        return false;
    }
    {
        const std::lock_guard lock(mutex_);
        const auto ue = ues_.find(supi);
        if (ue != ues_.end()) {
            ue->second.subscription = path_of(location->second);
        }
    }
    const auto answer = body_of(resp);
    if (answer.is_object() && answer.contains("eventNotifs")) {
        for (const auto& event : answer.at("eventNotifs")) {
            if (text_of("event", event) == kPcfHere) {
                const std::lock_guard lock(mutex_);
                if (const auto ue = ues_.find(supi); ue != ues_.end()) {
                    ue->second.pcf = pcf_root(event.value("pcfForUeInfo", json::object()));
                }
            }
        }
    }
    return true;
}

void Asti::follow(const std::string& supi) {
    const std::lock_guard one(lock_of(supi));
    {
        const std::lock_guard lock(mutex_);
        if (++ues_[supi].users > 1) {
            return;
        }
    }
    subscribe_at_bsf(supi);
}

// lock_of(supi) is held.
void Asti::unfollow(const std::string& supi) {
    std::string subscription;
    {
        const std::lock_guard lock(mutex_);
        const auto ue = ues_.find(supi);
        if (ue == ues_.end() || --ue->second.users > 0) {
            return;
        }
        subscription = ue->second.subscription;
        ues_.erase(ue);
    }
    if (!subscription.empty()) {
        outside_.bsf("DELETE", subscription, {});
    }
}

void Asti::pcf_for_ue(const std::string& supi, const json& notification) {
    std::vector<std::string> affected;
    {
        const std::lock_guard one(lock_of(supi));
        const std::lock_guard lock(mutex_);
        const auto ue = ues_.find(supi);
        if (ue == ues_.end()) {
            return;
        }
        for (const auto& event : notification.value("eventNotifs", json::array())) {
            const auto kind = text_of("event", event);
            if (kind == kPcfHere) {
                ue->second.pcf = pcf_root(event.value("pcfForUeInfo", json::object()));
            } else if (kind == kPcfGone) {
                ue->second.pcf.clear();
            } else {
                continue;
            }
            // The PCF forgets the contexts of a UE that left.
            for (auto& [id, config] : configurations_) {
                if (const auto target = config.targets.find(supi); target != config.targets.end()) {
                    target->second.context.clear();
                    target->second.given = nullptr;
                }
            }
        }
        for (const auto& [id, config] : configurations_) {
            if (config.targets.contains(supi)) {
                affected.push_back(id);
            }
        }
    }
    for (const auto& id : affected) {
        settle(id, supi);
    }
}

void Asti::pcf_ended(const std::string& id, const std::string& supi, const json& notification) {
    const auto ended = text_of("appAmContextId", notification);
    std::string context;
    {
        const std::lock_guard one(lock_of(supi));
        const std::lock_guard lock(mutex_);
        const auto config = configurations_.find(id);
        if (config == configurations_.end() || !config->second.targets.contains(supi)) {
            return;
        }
        auto& target = config->second.targets.at(supi);
        if (ended.empty() || !target.context.ends_with("/" + ended)) {
            return; // an earlier one
        }
        context = std::exchange(target.context, {});
        target.given = nullptr;
    }
    end_context(context); // TS 29.534 4.2.7.3: the consumer deletes it
    settle(id, supi);
}

// --- who is in the area, from the AMFs (N89) ---

void Asti::watch(const std::string& id) {
    const std::lock_guard round(watching_);
    std::map<json, std::vector<std::string>> by_area;
    std::vector<AtAmf> there;
    {
        const std::lock_guard lock(mutex_);
        const auto config = configurations_.find(id);
        if (config == configurations_.end()) {
            return;
        }
        for (const auto& [supi, target] : config->second.targets) {
            if (!target.areas.is_null()) {
                by_area[target.areas].push_back(supi);
            }
        }
        there = config->second.at_amfs;
    }
    std::vector<AtAmf> keep;
    std::vector<AtAmf> gone;
    std::vector<std::pair<std::string, AtAmf>> fresh; // apiRoot
    for (const auto& [areas, ues] : by_area) {
        // Changed UEs need a new subscription, which also reports where they are.
        const json filter{{"areas", areas}, {"ues", ues}};
        const auto amfs = outside_.amfs(areas);
        for (const auto& old : there) {
            if (old.areas == filter && (!amfs || std::ranges::any_of(*amfs, [&](const auto& amf) {
                    return amf.instance == old.instance;
                }))) {
                keep.push_back(old);
            }
        }
        for (const auto& amf : amfs.value_or(std::vector<Amf>{})) {
            if (std::ranges::none_of(keep, [&](const auto& old) {
                    return old.areas == filter && old.instance == amf.instance;
                })) {
                fresh.emplace_back(amf.root,
                                   AtAmf{.key = sbi_core::generate_uuid_v4(),
                                         .instance = amf.instance,
                                         .areas = filter,
                                         .location = {}});
            }
        }
    }
    for (const auto& old : there) {
        if (std::ranges::none_of(keep, [&](const auto& one) { return one.key == old.key; })) {
            gone.push_back(old);
        }
    }
    {
        const std::lock_guard lock(mutex_);
        const auto config = configurations_.find(id);
        if (config == configurations_.end()) {
            return; // remove() took the old ones back
        }
        config->second.at_amfs = keep;
        for (const auto& [root, one] : fresh) {
            config->second.at_amfs.push_back(one); // its reports may come before the answer
        }
        for (auto& [supi, target] : config->second.targets) {
            for (const auto& old : gone) {
                target.seen_by.erase(old.key);
            }
        }
    }
    unwatch(gone);
    for (const auto& [root, one] : fresh) {
        const json subscription{
            {"eventList",
             json::array(
                 {json{{"type", kPresence},
                       {"immediateFlag", true},
                       {"adjustAoIOnRa", true},
                       {"areaList",
                        json::array({json{
                            {"presenceInfo", {{"trackingAreaList", one.areas.at("areas")}}}}})},
                       {"notifyForSupiList", one.areas.at("ues")}}})},
            {"eventNotifyUri", settings_.self_base + kCallback + "presence/" + id},
            {"notifyCorrelationId", one.key},
            {"nfId", settings_.instance_id},
            {"anyUE", true},
            {"options", {{"trigger", "CONTINUOUS"}}}};
        const auto resp = outside_.direct("POST",
                                          root + "/namf-evts/v1/subscriptions",
                                          json{{"subscription", subscription}}.dump());
        const auto answer = body_of(resp);
        std::string location;
        if (resp && resp->status == 201) {
            const auto found = resp->headers.find("location");
            const auto path = found != resp->headers.end() ? path_of(found->second) : std::string{};
            location = path.empty() ? path : root + path;
        }
        bool kept = false;
        {
            const std::lock_guard lock(mutex_);
            if (const auto config = configurations_.find(id); config != configurations_.end()) {
                auto& all = config->second.at_amfs;
                const auto here = std::ranges::find(all, one.key, &AtAmf::key);
                if (here != all.end() && !location.empty()) {
                    here->location = location;
                    kept = true;
                } else if (here != all.end()) {
                    all.erase(here); // refresh() tries again
                }
            }
        }
        if (location.empty()) {
            spdlog::warn("tsctsf: the AMF at {} did not take the area of configuration {} ({})",
                         root,
                         id,
                         resp ? resp->status : 0);
        } else if (!kept) {
            outside_.direct("DELETE", location, {}); // the configuration ended meanwhile
        } else if (answer.is_object()) {
            arrived(id, one.key, answer.value("reportList", json::array()));
        }
    }
}

void Asti::unwatch(const std::vector<AtAmf>& gone) {
    for (const auto& one : gone) {
        if (!one.location.empty()) {
            outside_.direct("DELETE", one.location, {});
        }
    }
}

void Asti::arrived(const std::string& id, const std::string& key, const json& reports) {
    const std::lock_guard lock(mutex_);
    const auto config = configurations_.find(id);
    if (config == configurations_.end() ||
        std::ranges::find(config->second.at_amfs, key, &AtAmf::key) ==
            config->second.at_amfs.end()) {
        return;
    }
    for (const auto& report : reports) {
        const auto target = config->second.targets.find(text_of("supi", report));
        if (text_of("type", report) != kPresence || target == config->second.targets.end()) {
            continue;
        }
        const auto areas = report.value("areaList", json::array());
        if (std::ranges::any_of(areas, [](const json& area) {
                return text_of("presenceState", area.value("presenceInfo", json::object())) ==
                       "IN_AREA";
            })) {
            target->second.seen_by.insert(key);
        } else {
            target->second.seen_by.erase(key);
        }
    }
}

void Asti::presence(const std::string& id, const json& notification) {
    const auto reports = notification.value("reportList", json::array());
    arrived(id, text_of("notifyCorrelationId", notification), reports);
    for (const auto& report : reports) {
        if (const auto supi = text_of("supi", report); !supi.empty()) {
            settle(id, supi);
        }
    }
}

// --- the setting at the PCF (step 9) ---

std::vector<std::string> Asti::ues_of(const std::string& id) {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    if (const auto config = configurations_.find(id); config != configurations_.end()) {
        for (const auto& [supi, target] : config->second.targets) {
            out.push_back(supi);
        }
    }
    return out;
}

json Asti::wanted_at_pcf(const Configuration& config, const Target& target) const {
    const auto now = outside_.now();
    if (config.enabled && (!config.start || *config.start <= now) &&
        (!config.stop || now < *config.stop) &&
        (target.areas.is_null() || !target.seen_by.empty())) {
        return {{"asTimeDistInd", true}, {"uuErrorBudget", target.budget}};
    }
    // Off is said where it was on, or where the AF asks for it.
    return !config.enabled || !target.context.empty() ? json{{"asTimeDistInd", false}} : json();
}

void Asti::settle(const std::string& id, const std::string& supi) {
    const std::lock_guard one(lock_of(supi));
    std::string pcf;
    std::string context;
    json param;
    bool same = false;
    {
        const std::lock_guard lock(mutex_);
        const auto config = configurations_.find(id);
        const auto ue = ues_.find(supi);
        if (config == configurations_.end() || ue == ues_.end() ||
            !config->second.targets.contains(supi)) {
            return;
        }
        const auto& target = config->second.targets.at(supi);
        pcf = ue->second.pcf;
        context = target.context;
        param = wanted_at_pcf(config->second, target);
        same = param.is_null() || param == target.given;
    }
    bool ok = same;
    if (!same && !pcf.empty()) {
        Answer resp;
        if (!context.empty()) {
            resp = outside_.direct("PATCH", context, json{{"asTimeDisParam", param}}.dump());
            if (resp && resp->status == 404) {
                context.clear();
            }
        }
        if (context.empty()) {
            resp = outside_.direct("POST",
                                   pcf + kContexts,
                                   json{{"supi", supi},
                                        {"termNotifUri",
                                         settings_.self_base + kCallback + "pcf-ended/" + id + "/" +
                                             sbi_core::uri::encode_path_segment(supi)},
                                        {"asTimeDisParam", param}}
                                       .dump());
            if (resp && resp->status == 201) {
                const auto location = resp->headers.find("location");
                const auto path =
                    location != resp->headers.end() ? path_of(location->second) : std::string{};
                context = path.empty() ? path : pcf + path;
            }
        }
        ok = resp && resp->status < 300 && !context.empty();
        if (!ok) {
            spdlog::warn("tsctsf: the PCF at {} did not take the time setting of {} ({})",
                         pcf,
                         supi,
                         resp ? resp->status : 0);
        }
    }
    bool orphan = false;
    {
        const std::lock_guard lock(mutex_);
        const auto config = configurations_.find(id);
        if (config == configurations_.end() || !config->second.targets.contains(supi)) {
            orphan = true;
        } else {
            auto& target = config->second.targets.at(supi);
            target.context = context;
            if (ok && !same) {
                target.given = param;
            } else if (context.empty()) {
                target.given = nullptr;
            }
            const bool active =
                target.given.is_object() && target.given.value("asTimeDistInd", false);
            if (std::exchange(target.active, active) != active) {
                tell(config->second, supi, active);
            }
        }
    }
    if (orphan) { // remove() or replace() did not see a context made just now
        end_context(context);
    }
}

void Asti::tell(const Configuration& config, const std::string& supi, bool active) {
    if (outside_.clock_exact) {
        outside_.clock_exact(supi, active);
    }
    const auto url = text_of("astiNotifUri", config.data);
    if (url.empty()) {
        return;
    }
    const auto& gpsi = config.targets.at(supi).gpsi;
    outside_.notify(
        url,
        {{"astiNotifId", text_of("astiNotifId", config.data)},
         {"stateConfigs",
          json::array({json{{gpsi.empty() ? "supi" : "gpsi", gpsi.empty() ? supi : gpsi},
                            {"event", active ? "ASTI_ENABLED" : "ASTI_DISABLED"}}})}});
}

void Asti::end_context(const std::string& url) {
    if (!url.empty()) {
        outside_.direct("DELETE", url, {});
    }
}

void Asti::tick() {
    const auto now = outside_.now();
    std::vector<std::string> over;
    std::vector<std::pair<std::string, std::string>> behind;
    std::vector<std::string> unknown;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [id, config] : configurations_) {
            if (config.stop && *config.stop <= now) {
                over.push_back(id);
            }
            for (const auto& [supi, target] : config.targets) {
                const auto wanted = wanted_at_pcf(config, target);
                if (!wanted.is_null() && wanted != target.given && ues_.contains(supi) &&
                    !ues_.at(supi).pcf.empty()) {
                    behind.emplace_back(id, supi);
                }
            }
        }
        for (const auto& [supi, ue] : ues_) {
            if (ue.subscription.empty()) {
                unknown.push_back(supi);
            }
        }
    }
    for (const auto& supi : unknown) {
        const std::lock_guard one(lock_of(supi));
        if (!subscribe_at_bsf(supi)) {
            break; // the others would fail too, slowly
        }
    }
    for (const auto& [id, supi] : behind) { // with a stop time that has come: off, and told
        settle(id, supi);
    }
    for (const auto& id : over) { // step 6b: as if Delete was received
        spdlog::info("tsctsf: ASTI configuration {} is over", id);
        remove(id);
    }
}

void Asti::refresh() {
    std::vector<std::string> ids;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [id, config] : configurations_) {
            ids.push_back(id);
        }
    }
    for (const auto& id : ids) {
        watch(id);
        for (const auto& supi : ues_of(id)) {
            settle(id, supi);
        }
    }
}

} // namespace tsctsf
