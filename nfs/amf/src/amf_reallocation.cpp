#include "amf_reallocation.hpp"

#include "sbi_core/multipart.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace amf {

using nlohmann::json;
using sbi_core::uri::encode_query_value;

namespace {

constexpr std::chrono::milliseconds kTimeout{3000};

bool contains(const Nssai& slices, const ngap::SNssaiBytes& slice) {
    return std::ranges::find(slices, slice) != slices.end();
}

std::string text(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

} // namespace

bool needs_other_amf(const std::optional<Nssai>& requested,
                     const SubscribedNssai& subscribed,
                     const Nssai& supported) {
    bool may_have_one = false;
    for (const auto& slice : requested.value_or(Nssai{})) {
        if (contains(subscribed.defaults, slice) || contains(subscribed.others, slice)) {
            may_have_one = true;
            if (!contains(supported, slice)) {
                return true;
            }
        }
    }
    return !may_have_one && !subscribed.defaults.empty() &&
           std::ranges::none_of(subscribed.defaults,
                                [&](const auto& slice) { return contains(supported, slice); });
}

json slice_info_for_registration(const std::optional<Nssai>& requested,
                                 const SubscribedNssai& subscribed) {
    json info = json::object();
    for (const auto* part : {&subscribed.defaults, &subscribed.others}) {
        for (const auto& slice : *part) {
            json one{{"subscribedSnssai", to_json(slice)}};
            if (part == &subscribed.defaults) {
                one["defaultIndication"] = true;
            }
            for (const auto& [grouped, groups] : subscribed.groups) {
                if (grouped == slice) {
                    one["subscribedNsSrgList"] = groups;
                }
            }
            info["subscribedNssai"].push_back(std::move(one));
        }
    }
    if (subscribed.all_despite_groups) {
        info["suppressNssrgInd"] = true;
    }
    for (const auto& slice : requested.value_or(Nssai{})) {
        info["requestedNssai"].push_back(to_json(slice));
    }
    return info;
}

std::vector<std::string> n1_callbacks(const json& search_result,
                                      const std::string& amf_set,
                                      const std::vector<std::string>& candidates,
                                      const std::string& own_instance) {
    std::vector<std::string> out;
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        const auto id = text(profile, "nfInstanceId");
        if (id == own_instance || text(profile, "nfStatus") != "REGISTERED") {
            continue;
        }
        if (amf_set.empty()) {
            if (std::ranges::find(candidates, id) == candidates.end()) {
                continue;
            }
        } else {
            const auto info = profile.value("amfInfo", json::object());
            const auto set = "-" + text(info, "amfRegionId") + "-" + text(info, "amfSetId");
            if (!lower(amf_set).ends_with(lower(set))) {
                continue;
            }
        }
        for (const auto& wanted :
             profile.value("defaultNotificationSubscriptions", json::array())) {
            if (text(wanted, "notificationType") == "N1_MESSAGES" &&
                text(wanted, "n1MessageClass") == "5GMM" && !text(wanted, "callbackUri").empty()) {
                out.push_back(text(wanted, "callbackUri"));
                break;
            }
        }
    }
    return out;
}

json reallocation_notice(const ReallocatedUe& ue) {
    // At this point both NAS COUNTs are those of the next message (TS 29.518 MmContext).
    return {{"n1MessageContainer",
             {{"n1MessageClass", "5GMM"},
              {"n1MessageContent", {{"contentId", kReallocatedRequestId}}}}},
            {"registrationCtxtContainer",
             {{"ueContext",
               ue_context_for_transfer(ue.ue.security,
                                       ue.ue.security.uplink_count,
                                       ue.ue.security.downlink_count,
                                       json::object(),
                                       "")},
              {"anType", "3GPP_ACCESS"},
              {"anN2ApId", ue.ran_ue_id},
              {"ranNodeId", ue.ran_node_id},
              {"initialAmfName", ue.initial_amf_name},
              {"userLocation", ue.location}}}};
}

tl::expected<ReallocatedUe, std::string> read_reallocation(const json& notice,
                                                           std::vector<std::uint8_t> registration) {
    ReallocatedUe out;
    try {
        if (notice.at("n1MessageContainer").at("n1MessageClass") != "5GMM") {
            return tl::make_unexpected("an N1 message that is not of the class 5GMM");
        }
        const auto& container = notice.at("registrationCtxtContainer");
        if (container.at("anType") != "3GPP_ACCESS") {
            return tl::make_unexpected("a UE that is not on 3GPP access");
        }
        auto ue = read_transferred_ue(container.at("ueContext"));
        if (!ue.has_value()) {
            return tl::make_unexpected(ue.error());
        }
        out.ue = std::move(*ue);
        // The NAS security was set up just now, by one SECURITY MODE COMMAND or two.
        if (const auto& security = out.ue.security;
            security.uplink_count == 0 || security.uplink_count != security.downlink_count) {
            return tl::make_unexpected(
                "NAS COUNTs that are not those after a security mode command");
        }
        out.ran_ue_id = container.at("anN2ApId").get<std::uint32_t>();
        out.ran_node_id = container.at("ranNodeId");
        out.initial_amf_name = container.at("initialAmfName").get<std::string>();
        out.location = container.at("userLocation");
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string("an incomplete registration context: ") + e.what());
    }
    if (registration.empty()) {
        return tl::make_unexpected("no registration request");
    }
    out.registration = std::move(registration);
    return out;
}

AmfReallocation::AmfReallocation(std::string nssf_base,
                                 std::string nrf_base,
                                 std::string amf_instance_id,
                                 std::string own_amf_set,
                                 sbi_core::http2::TlsConfig tls)
    : nssf_base_(std::move(nssf_base)), nrf_base_(std::move(nrf_base)),
      instance_(std::move(amf_instance_id)), own_set_(std::move(own_amf_set)),
      client_(std::move(tls)) {
    client_.set_timeouts(kTimeout, kTimeout);
}

std::optional<json> AmfReallocation::get(const std::string& url) {
    sbi_core::http2::ClientRequest req; // the token is added by the process-wide source (ADR-0499)
    req.method = "GET";
    req.url = url;
    const auto resp = client_.send(req);
    auto body =
        resp.has_value() ? json::parse(resp->body, nullptr, false) : json(json::value_t::discarded);
    if (!resp.has_value() || resp->status != 200 || !body.is_object()) {
        spdlog::warn("amf: looking for an AMF that serves a slice: {}",
                     resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                      : resp.error());
        return std::nullopt;
    }
    return body;
}

bool AmfReallocation::hand_over(const std::optional<Nssai>& requested,
                                const SubscribedNssai& subscribed,
                                const json& tai,
                                const ReallocatedUe& ue) {
    const auto& supi = ue.ue.security.supi;
    const auto advice =
        get(nssf_base_ + "/nnssf-nsselection/v2/network-slice-information?nf-type=AMF&nf-id=" +
            instance_ + "&slice-info-request-for-registration=" +
            encode_query_value(slice_info_for_registration(requested, subscribed).dump()) +
            "&tai=" + encode_query_value(tai.dump()));
    if (!advice.has_value()) {
        return false;
    }
    const auto set = text(*advice, "targetAmfSet");
    const auto candidates =
        advice->contains("candidateAmfList") && advice->at("candidateAmfList").is_array()
            ? advice->at("candidateAmfList").get<std::vector<std::string>>()
            : std::vector<std::string>{};
    if (lower(set) == lower(own_set_) ||
        std::ranges::find(candidates, instance_) != candidates.end() ||
        (set.empty() && candidates.empty())) {
        return false;
    }
    std::string of_set;
    if (set.size() > 6) { // mcc-mnc-RR-SSS
        of_set = "&amf-region-id=" + set.substr(set.size() - 6, 2) +
                 "&amf-set-id=" + set.substr(set.size() - 3);
    }
    const auto found = get(
        nrf_base_ + "/nnrf-disc/v1/nf-instances?target-nf-type=AMF&requester-nf-type=AMF" + of_set);
    if (!found.has_value()) {
        return false;
    }

    sbi_core::multipart::Part data;
    data.content_type = "application/json";
    data.body = reallocation_notice(ue).dump();
    sbi_core::multipart::Part nas;
    nas.content_type = "application/vnd.3gpp.5gnas";
    nas.content_id = kReallocatedRequestId;
    nas.body.assign(ue.registration.begin(), ue.registration.end());
    const auto encoded = sbi_core::multipart::encode({data, nas});
    for (const auto& callback : n1_callbacks(*found, set, candidates, instance_)) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = callback;
        req.headers.emplace("content-type", encoded.content_type_header);
        req.body = encoded.body;
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status == 204) {
            spdlog::info("amf: SUPI {} goes on at another AMF, {}", supi, callback);
            return true;
        }
        spdlog::warn("amf: {} did not take SUPI {}: {}",
                     callback,
                     supi,
                     resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                      : resp.error());
        if (!resp.has_value()) {
            // It may have the UE all the same: a second AMF, or this one, must not go on with it.
            return true;
        }
    }
    spdlog::warn("amf: no AMF of {} takes SUPI {}, it stays here", set, supi);
    return false;
}

void UeArrivals::open(const json& ran_node_id, const void* connection, Take take) {
    const std::lock_guard lock(mutex_);
    gnbs_[connection] = Gnb{ran_node_id, std::move(take)};
}

void UeArrivals::close(const void* connection) {
    const std::lock_guard lock(mutex_);
    gnbs_.erase(connection);
}

bool UeArrivals::offer(ReallocatedUe ue) {
    const std::lock_guard lock(mutex_);
    for (const auto& [connection, gnb] : gnbs_) {
        if (gnb.id == ue.ran_node_id) {
            gnb.take(std::move(ue));
            return true;
        }
    }
    return false;
}

} // namespace amf
