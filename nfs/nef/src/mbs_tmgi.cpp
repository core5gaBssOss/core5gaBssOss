#include "mbs_tmgi.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <limits>
#include <utility>
#include <vector>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;

constexpr const char* kTmgis = "/nmbsmf-tmgi/v1/tmgi";

Response unknown() {
    return problem_response(
        404, "Not Found", "the application function has no such TMGI", "UNKNOWN_TMGI");
}
Response not_available() {
    return problem_response(
        500, "Internal Server Error", "no TMGI can be had now", "SYSTEM_FAILURE");
}

// "the NEF shall relay this error response to the AF with a corresponding application error".
Response refusal_of(const std::optional<ClientResponse>& resp) {
    const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
    if (status != 400 && status != 403 && status != 404) {
        spdlog::warn("nef: the MB-SMF did not do a TMGI request (status={})", status);
        return not_available();
    }
    const auto problem = json::parse(resp->body, nullptr, false);
    const auto cause = problem.is_object() ? problem.value("cause", std::string{}) : std::string{};
    return problem_response(status,
                            status == 400   ? "Bad Request"
                            : status == 403 ? "Forbidden"
                                            : "Not Found",
                            "the TMGI request is refused",
                            cause.empty() ? std::nullopt : std::optional(cause));
}

std::string key_of(const json& tmgi) {
    auto id = tmgi.at("mbsServiceId").get<std::string>();
    std::ranges::transform(
        id, id.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const auto& network = tmgi.at("plmnId");
    return network.at("mcc").get<std::string>() + "-" + network.at("mnc").get<std::string>() + "-" +
           id;
}

// The tracking areas of an MbsServiceArea.
std::vector<json> tracking_areas(const json& area) {
    auto out = area.value("taiList", std::vector<json>{});
    for (const auto& cells : area.value("ncgiList", json::array())) {
        out.push_back(cells.at("tai"));
    }
    return out;
}

bool is_in(const json& range, const std::string& tac) { // TacRange of TS 29.510
    if (range.contains("start") && range.contains("end")) {
        const auto start = range.at("start").get<std::string>();
        const auto end = range.at("end").get<std::string>();
        const auto lower = [](std::string text) {
            std::ranges::transform(text, text.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return text;
        };
        return tac.size() == start.size() && lower(start) <= lower(tac) && lower(tac) <= lower(end);
    }
    return false; // a pattern is not read: then another MB-SMF is taken, or none
}

// Table 6.1.6.2.85-1 of TS 29.510: without both lists it serves every tracking area.
bool serves(const json& info, const json& tai) {
    if (!info.contains("taiList") && !info.contains("taiRangeList")) {
        return true;
    }
    const auto same = [&](const json& one) {
        return one.at("plmnId") == tai.at("plmnId") && one.at("tac") == tai.at("tac");
    };
    return std::ranges::any_of(info.value("taiList", std::vector<json>{}), same) ||
           std::ranges::any_of(
               info.value("taiRangeList", std::vector<json>{}), [&](const json& range) {
                   return range.at("plmnId") == tai.at("plmnId") &&
                          std::ranges::any_of(range.at("tacRangeList"), [&](const json& tacs) {
                              return is_in(tacs, tai.at("tac").get<std::string>());
                          });
               });
}

} // namespace

tl::expected<std::string, std::string> mbsmf_for(const json& search_result, const json& area) {
    const auto areas = area.is_null() ? std::vector<json>{} : tracking_areas(area);
    bool some = false; // an MB-SMF serves a part of it
    bool any = false;
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        if (profile.value("nfStatus", "") != "REGISTERED") {
            continue;
        }
        const auto info = profile.value("mbSmfInfo", json::object());
        const auto served =
            std::ranges::count_if(areas, [&](const json& tai) { return serves(info, tai); });
        some = some || served > 0;
        for (const char* key : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(key, json::array())) {
                if (service.value("serviceName", "") != "nmbsmf-tmgi") {
                    continue;
                }
                any = true;
                const auto root = sbi_core::nrf::service_api_root(profile, service);
                if (root.has_value() && std::cmp_equal(served, areas.size())) {
                    return *root;
                }
            }
        }
    }
    if (!any) {
        return tl::unexpected(std::string{});
    }
    return tl::unexpected(
        std::string(some ? "MBS_SERVICE_AREA_TOO_LARGE" : "MBS_SERVICE_AREA_NOT_SUPPORTED"));
}

MbsTmgis::MbsTmgis(std::string nrf_base, sbi_core::StoreLimits limits, Send send, Notify notify)
    : nrf_base_(std::move(nrf_base)), limits_(limits), send_(std::move(send)),
      notify_(std::move(notify)) {}

Response MbsTmgis::allocate(const json& request) {
    const auto& wanted = request.at("tmgiParams");
    if (wanted.contains("tmgiNumber") == wanted.contains("tmgiList")) {
        const std::string why = "one of tmgiNumber and tmgiList is needed, and only one";
        return problem_response(
            400,
            "Bad Request",
            why,
            "MANDATORY_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer("/tmgiParams"), why)});
    }
    if (request.contains("mbsServiceArea") && request.contains("extMbsServiceArea")) {
        const std::string why = "only one of mbsServiceArea and extMbsServiceArea can be there";
        return problem_response(
            400,
            "Bad Request",
            why,
            "OPTIONAL_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer("/extMbsServiceArea"), why)});
    }
    const std::lock_guard order(order_);
    auto resp = wanted.contains("tmgiList") ? refreshed(request) : fresh(request);
    if (resp.status == 200 && request.contains("suppFeat")) {
        auto body = json::parse(resp.body);
        body["suppFeat"] = "0"; // table 5.19.6-1: neither of the two
        resp.body = body.dump();
    }
    return resp;
}

Response MbsTmgis::fresh(const json& request) {
    const auto af_id = request.at("afId").get<std::string>();
    const auto number = request.at("tmgiParams").at("tmgiNumber").get<std::int64_t>();
    if (request.contains("extMbsServiceArea")) {
        return problem_response(403,
                                "Forbidden",
                                "only tracking areas and cells can be used",
                                "MBS_SERVICE_AREA_NOT_SUPPORTED");
    }
    {
        const std::lock_guard lock(mutex_);
        const auto mine = std::ranges::count_if(
            given_, [&](const auto& one) { return one.second.af_id == af_id; });
        if (number > 0 && std::cmp_greater(mine + number, limits_.max_per_consumer)) {
            return problem_response(403,
                                    "Forbidden",
                                    "the application function has reached its number of TMGIs",
                                    "QUOTA_EXCEEDED"); // TS 29.122
        }
        if (number > 0 && std::cmp_greater(static_cast<std::int64_t>(given_.size()) + number,
                                           limits_.max_entries)) {
            return problem_response(500,
                                    "Internal Server Error",
                                    "the NEF has no room for more TMGIs",
                                    "INSUFFICIENT_RESOURCES");
        }
    }
    const auto root = find(request.value("mbsServiceArea", json()));
    if (!root.has_value()) {
        return root.error();
    }
    const auto resp = send_("POST", *root + kTmgis, json{{"tmgiNumber", number}}.dump());
    if (!resp.has_value() || resp->status != 200) {
        return refusal_of(resp);
    }
    const auto info = json::parse(resp->body);
    const auto until =
        sbi_core::parse_rfc3339_to_time_t(info.at("expirationTime").get<std::string>());
    if (!until.has_value()) {
        return not_available();
    }
    const std::lock_guard lock(mutex_);
    for (const auto& tmgi : info.at("tmgiList")) {
        given_[key_of(tmgi)] = {.tmgi = tmgi,
                                .af_id = af_id,
                                .mbsmf = *root,
                                .notification_uri = request.value("notificationUri", ""),
                                .until = *until};
    }
    return Response::json(200, json{{"tmgiInfo", info}}.dump());
}

tl::expected<std::string, Response> MbsTmgis::find(const json& area) const {
    const auto found =
        send_("GET",
              nrf_base_ + "/nnrf-disc/v1/nf-instances?target-nf-type=MB_SMF&requester-nf-type=NEF"
                          "&service-names=nmbsmf-tmgi",
              "");
    const auto search = found.has_value() && found->status == 200
                            ? json::parse(found->body, nullptr, false)
                            : json();
    if (!search.is_object()) {
        spdlog::warn("nef: the NRF named no MB-SMF (status={})", found ? found->status : 0);
        return tl::unexpected(not_available());
    }
    const auto root = mbsmf_for(search, area);
    if (!root.has_value()) {
        if (root.error().empty()) {
            spdlog::warn("nef: no MB-SMF is registered at the NRF");
            return tl::unexpected(not_available());
        }
        return tl::unexpected(
            problem_response(403, "Forbidden", "no MB-SMF serves the whole area", root.error()));
    }
    return *root;
}

std::optional<std::string> MbsTmgis::mbsmf_of(const std::string& af_id, const json& tmgi) const {
    const std::lock_guard lock(mutex_);
    const auto it = given_.find(key_of(tmgi));
    return it == given_.end() || it->second.af_id != af_id ? std::nullopt
                                                           : std::optional(it->second.mbsmf);
}

void MbsTmgis::adopt(const std::string& af_id,
                     const std::string& mbsmf,
                     const json& tmgi,
                     std::time_t until) {
    const std::lock_guard lock(mutex_);
    given_[key_of(tmgi)] = {
        .tmgi = tmgi, .af_id = af_id, .mbsmf = mbsmf, .notification_uri = "", .until = until};
}

std::optional<std::map<std::string, std::set<std::string>>> MbsTmgis::of(const std::string& af_id,
                                                                         const json& tmgis) const {
    std::map<std::string, std::set<std::string>> out;
    const std::lock_guard lock(mutex_);
    for (const auto& tmgi : tmgis) {
        const auto it = given_.find(key_of(tmgi));
        if (it == given_.end() || it->second.af_id != af_id) {
            return std::nullopt;
        }
        out[it->second.mbsmf].insert(it->first);
    }
    return out;
}

json MbsTmgis::tmgis_of(const std::set<std::string>& keys) const {
    auto out = json::array();
    const std::lock_guard lock(mutex_);
    for (const auto& key : keys) {
        if (const auto it = given_.find(key); it != given_.end()) {
            out.push_back(it->second.tmgi);
        }
    }
    return out;
}

Response MbsTmgis::refreshed(const json& request) {
    const auto mine =
        of(request.at("afId").get<std::string>(), request.at("tmgiParams").at("tmgiList"));
    if (!mine.has_value()) {
        return unknown();
    }
    json info;
    auto earliest = std::numeric_limits<std::time_t>::max(); // of the MB-SMFs, as there is one time
    for (const auto& [mbsmf, keys] : *mine) {
        const auto resp = send_("POST", mbsmf + kTmgis, json{{"tmgiList", tmgis_of(keys)}}.dump());
        if (!resp.has_value() || resp->status != 200) {
            return refusal_of(resp);
        }
        const auto part = json::parse(resp->body);
        const auto until =
            sbi_core::parse_rfc3339_to_time_t(part.at("expirationTime").get<std::string>());
        if (!until.has_value()) {
            return not_available();
        }
        {
            const std::lock_guard lock(mutex_);
            for (const auto& key : keys) {
                if (const auto it = given_.find(key); it != given_.end()) {
                    it->second.until = *until;
                    it->second.notification_uri =
                        request.value("notificationUri", it->second.notification_uri);
                }
            }
        }
        auto all = info.is_null() ? json::array() : info.at("tmgiList");
        for (const auto& tmgi : part.at("tmgiList")) {
            all.push_back(tmgi);
        }
        if (*until < earliest) {
            earliest = *until;
            info = part;
        }
        info["tmgiList"] = std::move(all);
    }
    return Response::json(200, json{{"tmgiInfo", info}}.dump());
}

Response MbsTmgis::deallocate(const json& request) {
    const std::lock_guard order(order_);
    auto mine = of(request.at("afId").get<std::string>(), request.at("tmgis"));
    if (!mine.has_value()) {
        return unknown();
    }
    constexpr std::size_t kAtOnce = 100; // they are in the URI
    for (auto& [mbsmf, keys] : *mine) {
        while (!keys.empty()) {
            std::set<std::string> some;
            while (!keys.empty() && some.size() < kAtOnce) {
                some.insert(keys.extract(keys.begin()));
            }
            const auto list = sbi_core::uri::encode_query_value(tmgis_of(some).dump());
            const auto resp = send_("DELETE", mbsmf + kTmgis + "?tmgi-list=" + list, "");
            if (!resp.has_value() || resp->status != 204) {
                return refusal_of(resp);
            }
            const std::lock_guard lock(mutex_);
            for (const auto& key : some) {
                given_.erase(key);
            }
        }
    }
    Response done;
    done.status = 204;
    return done;
}

void MbsTmgis::sweep(std::chrono::system_clock::time_point now) {
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::map<std::pair<std::string, std::string>, json> over; // by application function and URI
    {
        const std::lock_guard lock(mutex_);
        for (auto it = given_.begin(); it != given_.end();) {
            if (it->second.until > time) {
                ++it;
                continue;
            }
            if (!it->second.notification_uri.empty()) {
                over[{it->second.af_id, it->second.notification_uri}].push_back(it->second.tmgi);
            }
            it = given_.erase(it);
        }
    }
    for (const auto& [whom, tmgis] : over) {
        notify_(whom.first, whom.second, {{"tmgis", tmgis}});
    }
}

} // namespace nef
