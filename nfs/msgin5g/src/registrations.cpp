#include "registrations.hpp"

#include "sbi_core/datetime.hpp"

namespace msgin5g {

using nlohmann::json;

namespace {

bool lives(const json& kept, Clock::time_point now) {
    return Clock::from_time_t(kept.at("until").get<std::time_t>()) > now;
}

} // namespace

Registrations::Registrations(nf_config::StateMap& state,
                             std::size_t most,
                             std::chrono::seconds longest)
    : all_(state, most), longest_(longest) {}

void Registrations::sweep(Clock::time_point now) {
    for (const auto& [id, kept] : all_.all()) {
        if (!lives(kept, now)) {
            all_.remove(id);
        }
    }
}

tl::expected<Registrations::Made, Refusal> Registrations::add(const json& body,
                                                              Clock::time_point now) {
    const auto as_svc_id = body.at("asSvcId").get<std::string>();
    const auto target = body.value("targetUri", "");
    if (!target.empty() && !target.starts_with("https://")) {
        return tl::unexpected(Refusal{400, "targetUri must be an https URI", "/targetUri"});
    }
    auto until = now + longest_;
    if (body.contains("reqExprTime")) {
        const auto wanted = sbi_core::parse_rfc3339(body.at("reqExprTime").get<std::string>());
        if (!wanted || *wanted <= now) {
            return tl::unexpected(
                Refusal{400, "reqExprTime must be a time in the future", "/reqExprTime"});
        }
        until = std::min(until, *wanted);
    }
    sweep(now);
    std::vector<std::string> old;
    for (const auto& [id, kept] : all_.all()) {
        if (kept.at("registration").at("asSvcId") == as_svc_id) {
            old.push_back(id);
        }
    }
    for (const auto& id : old) {
        all_.remove(id);
    }
    const auto id = all_.add({{"registration", body}, {"until", Clock::to_time_t(until)}});
    if (!id) {
        return tl::unexpected(Refusal{503, "too many applications are registered", ""});
    }
    return Made{.id = *id, .until = Clock::from_time_t(Clock::to_time_t(until))};
}

std::optional<std::string> Registrations::application_of(const std::string& id,
                                                         Clock::time_point now) const {
    const auto kept = all_.get(id);
    return kept && lives(*kept, now)
               ? std::optional(kept->at("registration").at("asSvcId").get<std::string>())
               : std::nullopt;
}

void Registrations::remove(const std::string& id) {
    all_.remove(id);
}

std::optional<Registrations::Registered> Registrations::find(const std::string& as_svc_id,
                                                             Clock::time_point now) const {
    for (const auto& [id, kept] : all_.all()) {
        const auto& registration = kept.at("registration");
        if (registration.at("asSvcId") == as_svc_id && lives(kept, now)) {
            return Registered{.target_uri = registration.value("targetUri", "")};
        }
    }
    return std::nullopt;
}

} // namespace msgin5g
