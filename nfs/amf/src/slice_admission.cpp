#include "slice_admission.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <fmt/format.h>
#include <string_view>

#include "pdu_session_resource_setup.hpp"
#include "peer_uris.hpp"

namespace amf {

namespace {

bool contains(const Nssai& nssai, const ngap::SNssaiBytes& slice) {
    return std::find(nssai.begin(), nssai.end(), slice) != nssai.end();
}

void add(Nssai& nssai, const ngap::SNssaiBytes& slice, std::size_t limit) {
    if (nssai.size() < limit && !contains(nssai, slice)) {
        nssai.push_back(slice);
    }
}

// An SD in hexadecimal digits and a DNN do not depend on the case.
bool same_text(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

const std::vector<std::string>& groups_of(const SubscribedNssai& subscribed,
                                          const ngap::SNssaiBytes& slice) {
    static const std::vector<std::string> none;
    const auto it = std::ranges::find(
        subscribed.groups, slice, &std::pair<ngap::SNssaiBytes, std::vector<std::string>>::first);
    return it == subscribed.groups.end() ? none : it->second;
}

bool in_group(const SubscribedNssai& subscribed,
              const ngap::SNssaiBytes& slice,
              const std::string& group) {
    const auto& groups = groups_of(subscribed, slice);
    return std::ranges::find(groups, group) != groups.end();
}

// Leaves the slices of one NSSRG, the one with most of them. True when some had to go.
bool keep_one_group(const SubscribedNssai& subscribed, Nssai& allowed, Nssai& pending) {
    std::string best;
    std::ptrdiff_t most = 0;
    for (const auto* part : {&allowed, &pending}) {
        for (const auto& slice : *part) {
            for (const auto& group : groups_of(subscribed, slice)) {
                const auto member = [&](const auto& s) { return in_group(subscribed, s, group); };
                const auto count =
                    std::ranges::count_if(allowed, member) + std::ranges::count_if(pending, member);
                if (count > most) {
                    most = count;
                    best = group;
                }
            }
        }
    }
    const auto other = [&](const auto& s) { return !in_group(subscribed, s, best); };
    return most > 0 && std::erase_if(allowed, other) + std::erase_if(pending, other) > 0;
}

} // namespace

SliceDecision decide_slices(const std::optional<Nssai>& requested,
                            const SubscribedNssai& subscribed,
                            const Nssai& supported,
                            bool can_authenticate) {
    SliceDecision out;
    const auto needs_authentication = [&](const ngap::SNssaiBytes& slice) {
        return contains(subscribed.needs_authentication, slice);
    };
    for (const auto* part : {&subscribed.defaults, &subscribed.others}) {
        for (const auto& slice : *part) {
            if (!contains(supported, slice) || (needs_authentication(slice) && !can_authenticate)) {
                continue;
            }
            add(out.configured, slice, kMaxConfiguredNssai);
            if (requested.has_value() && contains(*requested, slice)) {
                add(needs_authentication(slice) ? out.pending : out.allowed,
                    slice,
                    kMaxAllowedNssai);
            }
        }
    }
    if (requested.has_value()) {
        for (const auto& slice : *requested) {
            if (!contains(out.configured, slice)) {
                add(out.rejected, slice, kMaxAllowedNssai);
            }
        }
    }
    const bool left_out = keep_one_group(subscribed, out.allowed, out.pending);
    if (out.allowed.empty()) {
        for (const auto& slice : subscribed.defaults) {
            if (contains(out.configured, slice)) {
                add(needs_authentication(slice) ? out.pending : out.allowed,
                    slice,
                    kMaxAllowedNssai);
            }
        }
    }
    // With the pending slices, the default ones may be of another group.
    keep_one_group(subscribed, out.allowed, out.pending);
    if (requested.has_value() && out.rejected.empty() && !left_out) {
        out.configured.clear();
    } else if (!subscribed.all_despite_groups) {
        std::erase_if(out.configured, [&](const auto& slice) {
            return std::ranges::any_of(subscribed.defaults, [&](const auto& other) {
                return std::ranges::any_of(groups_of(subscribed, other), [&](const auto& group) {
                    return !in_group(subscribed, slice, group);
                });
            });
        });
    }
    return out;
}

std::optional<ngap::SNssaiBytes> session_slice(const std::optional<ngap::SNssaiBytes>& requested,
                                               const Nssai& allowed) {
    if (!requested.has_value()) {
        return allowed.empty() ? std::nullopt : std::optional(allowed.front());
    }
    return contains(allowed, *requested) ? requested : std::nullopt;
}

ngap::SNssaiBytes recorded_session_slice(const std::optional<nlohmann::json>& ue_context,
                                         const std::string& psi,
                                         const ngap::SNssaiBytes& fallback) {
    if (!ue_context.has_value() || !ue_context->is_object()) {
        return fallback;
    }
    const auto it = ue_context->find("smContextSnssais");
    if (it == ue_context->end() || !it->is_object() || !it->contains(psi)) {
        return fallback;
    }
    return slice_from_json(it->at(psi)).value_or(fallback);
}

nlohmann::json to_json(const ngap::SNssaiBytes& slice) {
    nlohmann::json out{{"sst", slice.sst}};
    if (slice.sd.has_value()) {
        out["sd"] =
            fmt::format("{:02x}{:02x}{:02x}", (*slice.sd)[0], (*slice.sd)[1], (*slice.sd)[2]);
    }
    return out;
}

std::optional<ngap::SNssaiBytes> slice_from_json(const nlohmann::json& snssai) {
    if (!snssai.is_object() || !snssai.contains("sst") || !snssai.at("sst").is_number_integer() ||
        snssai.at("sst").get<std::int64_t>() < 0 || snssai.at("sst").get<std::int64_t>() > 255) {
        return std::nullopt;
    }
    ngap::SNssaiBytes out;
    out.sst = snssai.at("sst").get<std::uint8_t>();
    if (snssai.contains("sd")) {
        if (!snssai.at("sd").is_string()) {
            return std::nullopt;
        }
        out.sd = ngap::parse_sd(snssai.at("sd").get<std::string>());
        if (!out.sd.has_value()) {
            return std::nullopt;
        }
    }
    return out;
}

Nssai nssai_from_json(const nlohmann::json& list) {
    Nssai out;
    if (list.is_array()) {
        for (const auto& item : list) {
            if (const auto slice = slice_from_json(item)) {
                out.push_back(*slice);
            }
        }
    }
    return out;
}

std::string to_string(const Nssai& nssai) {
    auto list = nlohmann::json::array();
    for (const auto& slice : nssai) {
        list.push_back(to_json(slice));
    }
    return list.dump();
}

SliceSubscriptions::SliceSubscriptions(std::string udm_base,
                                       const std::string& nrf_base,
                                       const std::string& amf_instance_id,
                                       sbi_core::http2::TlsConfig tls)
    : udm_base_(std::move(udm_base)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id, "nudm-sdm", "UDM") {}

tl::expected<std::optional<nlohmann::json>, std::string>
SliceSubscriptions::ask(const std::string& url) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        return tl::make_unexpected("no UDM token: " + token.error());
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::make_unexpected(resp.error());
    }
    if (resp->status == 404) {
        return std::nullopt;
    }
    auto body = nlohmann::json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    if (resp->status != 200 || !body.is_object()) {
        return tl::make_unexpected("UDM answered " + std::to_string(resp->status));
    }
    return body;
}

tl::expected<SubscribedNssai, std::string> SliceSubscriptions::get(const std::string& supi) {
    const auto body = ask(peer_uris::udm_nssai(udm_base_, supi));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    if (!body->has_value()) {
        return SubscribedNssai{};
    }
    const auto& nssai = **body;
    SubscribedNssai out{
        .defaults = nssai_from_json(nssai.value("defaultSingleNssais", nlohmann::json::array())),
        .others = nssai_from_json(nssai.value("singleNssais", nlohmann::json::array())),
        .needs_authentication = {}};
    out.all_despite_groups = nssai.value("suppressNssrgInd", false);
    // AdditionalSnssaiData by S-NSSAI, "sst" or "sst-sd" (TS 29.571 table 5.4.4.2).
    for (const auto& [key, data] :
         nssai.value("additionalSnssaiData", nlohmann::json::object()).items()) {
        if (!data.is_object()) {
            continue;
        }
        for (const auto* part : {&out.defaults, &out.others}) {
            for (const auto& slice : *part) {
                const auto as_json = to_json(slice);
                auto name = std::to_string(slice.sst);
                if (as_json.contains("sd")) {
                    name += "-" + as_json.at("sd").get<std::string>();
                }
                if (std::ranges::equal(name, key, [](unsigned char a, unsigned char b) {
                        return std::tolower(a) == std::tolower(b);
                    })) {
                    if (data.value("requiredAuthnAuthz", false)) {
                        add(out.needs_authentication, slice, kMaxConfiguredNssai);
                    }
                    if (const auto groups =
                            data.value("subscribedNsSrgList", std::vector<std::string>{});
                        !groups.empty()) {
                        out.groups.emplace_back(slice, groups);
                    }
                }
            }
        }
    }
    return out;
}

bool SliceSubscriptions::local_offloading_allowed(const std::string& supi,
                                                  const nlohmann::json& snssai,
                                                  const std::string& dnn) {
    const auto body = ask(peer_uris::udm_smf_select_data(udm_base_, supi));
    if (!body.has_value()) {
        spdlog::warn("amf: no SMF selection data of SUPI {}: {}", supi, body.error());
        return false;
    }
    return body->has_value() && allows_local_offloading(**body, snssai, dnn);
}

bool allows_local_offloading(const nlohmann::json& smf_selection_data,
                             const nlohmann::json& snssai,
                             const std::string& dnn) {
    auto slice = std::to_string(snssai.value("sst", 0));
    if (snssai.contains("sd")) {
        slice += "-" + snssai.at("sd").get<std::string>();
    }
    const auto infos = smf_selection_data.find("subscribedSnssaiInfos");
    if (infos == smf_selection_data.end() || !infos->is_object()) {
        return false;
    }
    for (const auto& [key, info] : infos->items()) {
        if (!same_text(slice, key) || !info.is_object()) {
            continue;
        }
        // The DNN by its name first, then "*" (TS 29.503 6.1.6.2.18).
        for (const auto* name : {dnn.c_str(), "*"}) {
            for (const auto& one : info.value("dnnInfos", nlohmann::json::array())) {
                const auto its = one.is_object() ? one.find("dnn") : one.end();
                if (its != one.end() && its->is_string() &&
                    same_text(its->get<std::string>(), name)) {
                    return one.value("localOffloadingMngtInd", false);
                }
            }
        }
    }
    return false;
}

tl::expected<std::optional<std::string>, std::string>
SliceSubscriptions::gpsi(const std::string& supi) {
    const auto body = ask(peer_uris::udm_am_data(udm_base_, supi));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    if (body->has_value()) {
        for (const auto& gpsi : (**body).value("gpsis", nlohmann::json::array())) {
            if (gpsi.is_string()) {
                return gpsi.get<std::string>();
            }
        }
    }
    return std::nullopt;
}

tl::expected<std::optional<std::string>, std::string>
SliceSubscriptions::known_gpsi(const std::string& supi) {
    constexpr std::size_t kMost = 100000;
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = gpsis_.find(supi); it != gpsis_.end() && it->second.until > now) {
            return it->second.gpsi;
        }
    }
    auto found = gpsi(supi);
    const std::lock_guard lock(mutex_);
    if (gpsis_.size() >= kMost) {
        gpsis_.clear();
    }
    gpsis_.insert_or_assign(supi,
                            Known{found, now + std::chrono::minutes(found.has_value() ? 10 : 1)});
    return found;
}

tl::expected<nlohmann::json, std::string> SliceSubscriptions::v2x(const std::string& supi) {
    const auto body = ask(peer_uris::udm_v2x_data(udm_base_, supi));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    return body->value_or(nlohmann::json::object());
}

tl::expected<SliceSubscriptions::Aerial, std::string>
SliceSubscriptions::aerial(const std::string& supi) {
    const auto body = ask(peer_uris::udm_am_data(udm_base_, supi));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    Aerial out;
    if (body->has_value()) {
        out.allowed = (**body).value("/aerialUeSubInfo/aerialUeInd"_json_pointer, std::string{}) ==
                      "AERIAL_UE_ALLOWED";
        for (const auto& gpsi : (**body).value("gpsis", nlohmann::json::array())) {
            if (gpsi.is_string() && out.gpsi.empty()) {
                out.gpsi = gpsi.get<std::string>();
            }
        }
    }
    return out;
}

tl::expected<std::optional<std::string>, std::string>
SliceSubscriptions::supi_of(const std::string& gpsi) {
    const auto body = ask(peer_uris::udm_id_translation(udm_base_, gpsi));
    if (!body.has_value()) {
        return tl::make_unexpected(body.error());
    }
    if (!body->has_value() || !(**body).contains("supi") || !(**body).at("supi").is_string()) {
        return std::nullopt;
    }
    return (**body).at("supi").get<std::string>();
}

} // namespace amf
