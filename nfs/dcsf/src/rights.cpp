#include "rights.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <regex>

#include "aka_crypto/eap_aka_prime.hpp"

namespace dcsf {

using nlohmann::json;

namespace {

// TS 26.114 6.2.10.1: stream IDs below 1000 are for bootstrap data channels.
constexpr std::uint32_t kFirstApplicationStream = 1000;

std::optional<std::uint32_t> number(const std::string& text) {
    std::uint32_t out = 0;
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out);
    return r.ec == std::errc{} && r.ptr == end ? std::optional(out) : std::nullopt;
}

bool allowed(const Rights& rights, const json& media) {
    const auto spec = media.value("dcMediaSpec", json::object());
    const auto streams = spec.value("streams", json::object());
    std::map<std::int64_t, std::string> application_of;
    auto bindings = spec.value("multiAppBindingInfo", json::array());
    if (spec.contains("appBindingInfo")) {
        bindings.push_back(spec.at("appBindingInfo"));
    }
    for (const auto& binding : bindings) {
        for (const auto& stream : binding.value("appDcInfoList", json::array())) {
            application_of[stream.at("streamId").get<std::int64_t>()] =
                binding.at("applicationId").get<std::string>();
        }
    }
    return !streams.empty() && std::ranges::all_of(streams.items(), [&](const auto& entry) {
        const auto stream = number(entry.key());
        if (!stream) {
            return false;
        }
        if (*stream < kFirstApplicationStream) {
            return rights.bootstrap;
        }
        const auto application = application_of.find(*stream);
        return rights.all_applications || (application != application_of.end() &&
                                           rights.applications.contains(application->second));
    });
}

} // namespace

std::optional<Rights> parse_rights(const std::string& service_data) {
    const auto text = aka_crypto::eap::base64_decode(service_data);
    const auto body = text ? json::parse(*text, nullptr, false) : json();
    if (!body.is_object()) {
        return std::nullopt;
    }
    try {
        return Rights{.bootstrap = body.value("bootstrap", false),
                      .all_applications = body.value("allApplications", false),
                      .applications = body.value("applications", std::set<std::string>{})};
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

std::set<std::string> refused_media(const Rights& rights, const json& media_info_list) {
    std::set<std::string> out;
    for (const auto& [id, media] : media_info_list.items()) {
        if (media.at("mediaType") == "DC" && !allowed(rights, media)) {
            out.insert(media.at("mediaId").get<std::string>());
        }
    }
    return out;
}

std::string served_user(const json& notification) {
    const auto session = notification.value("sessionInfo", json::object());
    const auto what = session.value("sessionCase", "");
    return what == "ORIGINATING_IMS_SESSION"   ? session.value("callingIdentity", "")
           : what == "TERMINATING_IMS_SESSION" ? session.value("calledIdentity", "")
                                               : std::string();
}

std::string ims_as_instance(const std::string& user_agent) {
    static const std::regex kAgent(
        "^IMS_AS-([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})"
        "([- ].{0,256})?$");
    std::smatch parts;
    return std::regex_match(user_agent, parts, kAgent) ? parts[1].str() : std::string();
}

} // namespace dcsf
