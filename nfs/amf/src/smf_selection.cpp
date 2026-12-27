#include "smf_selection.hpp"

#include "sbi_core/nf_service.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <tuple>
#include <utility>

namespace amf {

using nlohmann::json;
using sbi_core::uri::encode_query_value;

namespace {

// Slices, DNNs and tracking areas come from UEs, so the number of answers kept is bounded.
constexpr std::size_t kMaxCached = 1024;

std::string text(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::int64_t number(const json& object, const char* key, std::int64_t otherwise) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number_integer() ? it->get<std::int64_t>() : otherwise;
}

} // namespace

std::vector<std::string> smf_api_roots(const json& search_result) {
    std::vector<std::tuple<std::int64_t, std::int64_t, std::string>> found;
    const auto instances = search_result.find("nfInstances");
    if (instances == search_result.end() || !instances->is_array()) {
        return {};
    }
    for (const auto& profile : *instances) {
        if (!profile.is_object() || text(profile, "nfStatus") != "REGISTERED") {
            continue;
        }
        for (const char* key : {"nfServiceList", "nfServices"}) {
            const auto services = profile.find(key);
            if (services == profile.end() || !services->is_structured()) {
                continue;
            }
            for (const auto& service : *services) {
                if (!service.is_object() || text(service, "serviceName") != "nsmf-pdusession" ||
                    text(service, "nfServiceStatus") != "REGISTERED") {
                    continue;
                }
                if (auto root = sbi_core::nrf::service_api_root(profile, service)) {
                    found.emplace_back(number(profile, "priority", 65535),
                                       number(profile, "load", 0),
                                       std::move(*root));
                }
            }
        }
    }
    std::sort(found.begin(), found.end());
    std::vector<std::string> roots;
    for (auto& [priority, load, root] : found) {
        if (std::find(roots.begin(), roots.end(), root) == roots.end()) {
            roots.push_back(std::move(root));
        }
    }
    return roots;
}

// The answer's body, or its status (0: none, or not JSON).
tl::expected<json, long> SmfSelector::get(const std::string& url) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = url; // the token is added by the process-wide source (ADR-0499)
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("amf: SMF selection: {} did not answer: {}", url, resp.error());
        return tl::make_unexpected(0);
    }
    if (resp->status != 200) {
        spdlog::warn("amf: SMF selection: {} answered {}: {}", url, resp->status, resp->body);
        return tl::make_unexpected(resp->status);
    }
    auto body = json::parse(resp->body, nullptr, false);
    if (!body.is_object()) {
        spdlog::warn("amf: SMF selection: {} answered no JSON object", url);
        return tl::make_unexpected(0);
    }
    return body;
}

tl::expected<json, long>
SmfSelector::discover(const std::string& nrf_disc, const json& snssai, const std::string& query) {
    return get(nrf_disc + "/nf-instances?target-nf-type=SMF&requester-nf-type=AMF" +
               "&service-names=nsmf-pdusession&snssais=" +
               encode_query_value(json::array({snssai}).dump()) + query);
}

tl::expected<SmfSelector::Selected, SmfSelector::Refusal>
SmfSelector::select(const json& snssai, const std::string& dnn, const json& tai) {
    const auto key = json::array({snssai, dnn, tai}).dump();
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = cache_.find(key); it != cache_.end() && now < it->second.until) {
            return it->second.smfs;
        }
    }

    const auto tai_query = tai.is_null() ? std::string{} : "&tai=" + encode_query_value(tai.dump());
    std::string nrf_disc = settings_.nrf_base + "/nnrf-disc/v1";
    std::string nsi_query;
    if (!settings_.nssf_base.empty()) { // steps 1 and 2
        const json info{{"sNssai", snssai}, {"roamingIndication", "NON_ROAMING"}};
        const auto slice =
            get(settings_.nssf_base +
                "/nnssf-nsselection/v2/network-slice-information?nf-type=AMF&nf-id=" +
                settings_.amf_instance_id + "&slice-info-request-for-pdu-session=" +
                encode_query_value(info.dump()) + tai_query);
        if (!slice.has_value()) {
            return tl::make_unexpected(Refusal::PayloadNotForwarded);
        }
        const auto nsi = slice->value("nsiInformation", json::object());
        if (const auto named = nsi.is_object() ? text(nsi, "nrfId") : std::string{};
            !named.empty()) {
            nrf_disc = named;
        }
        if (const auto id = nsi.is_object() ? text(nsi, "nsiId") : std::string{}; !id.empty()) {
            nsi_query = "&nsi-list=" + encode_query_value(id);
        }
    }

    const auto dnn_query = "&dnn=" + encode_query_value(dnn); // steps 3 and 4
    const auto answer = discover(nrf_disc, snssai, dnn_query + tai_query + nsi_query);
    if (!answer.has_value()) {
        return tl::make_unexpected(Refusal::PayloadNotForwarded);
    }
    Selected found{.smfs = smf_api_roots(*answer), .anchors = {}};
    if (found.smfs.empty()) {
        const auto any_dnn = discover(nrf_disc, snssai, tai_query + nsi_query);
        if (any_dnn.has_value()) {
            found.smfs = smf_api_roots(*any_dnn);
        }
        const bool slice_served = !found.smfs.empty();
        if (slice_served && !tai.is_null()) { // TS 23.502 4.23.5.1
            const auto anywhere = discover(nrf_disc, snssai, dnn_query + nsi_query);
            if (anywhere.has_value()) {
                found.anchors = smf_api_roots(*anywhere);
            }
        }
        // An SMF that serves the slice without this DNN makes the DNN the reason.
        if (found.anchors.empty()) {
            spdlog::warn("amf: no SMF serves S-NSSAI {} with DNN {}{}",
                         snssai.dump(),
                         dnn,
                         slice_served ? "; the slice has SMFs for other DNNs" : "");
            return tl::make_unexpected(slice_served ? Refusal::DnnNotSupportedInSlice
                                                    : Refusal::PayloadNotForwarded);
        }
    }

    const std::chrono::seconds valid{
        std::clamp<std::int64_t>(number(*answer, "validityPeriod", 0), 0, 3600)};
    const std::lock_guard lock(mutex_);
    if (cache_.size() >= kMaxCached) {
        cache_.clear();
    }
    cache_[key] = Cached{found, now + valid};
    return found;
}

void SmfSelector::forget() {
    const std::lock_guard lock(mutex_);
    cache_.clear();
}

} // namespace amf
