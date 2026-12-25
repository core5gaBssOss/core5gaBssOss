#include "slice_logins.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <fmt/format.h>

namespace nssaaf {
namespace {

using radius::Bytes;

// RFC 3748 4 and 5.1.
enum EapCode : std::uint8_t { kRequest = 1, kResponse = 2, kSuccess = 3, kFailure = 4 };
constexpr std::uint8_t kIdentity = 1;

bool is_eap(const Bytes& packet, std::uint8_t code) {
    return packet.size() >= 4 && packet[0] == code &&
           static_cast<std::size_t>((packet[2] << 8) | packet[3]) == packet.size();
}

constexpr std::size_t kLongestText = 240; // what an attribute has room for

} // namespace

std::optional<radius::SliceId> slice_from_json(const nlohmann::json& snssai) {
    if (!snssai.is_object() || !snssai.contains("sst") || !snssai.at("sst").is_number_integer() ||
        snssai.at("sst") < 0 || snssai.at("sst") > 255) {
        return std::nullopt;
    }
    radius::SliceId out{.sst = snssai.at("sst").get<std::uint8_t>(), .sd = std::nullopt};
    if (snssai.contains("sd")) {
        const auto text = snssai.at("sd").is_string() ? snssai.at("sd").get<std::string>() : "";
        std::uint32_t value = 0;
        const auto [end, error] =
            std::from_chars(text.data(), text.data() + text.size(), value, 16);
        if (text.size() != 6 || error != std::errc{} || end != text.data() + text.size()) {
            return std::nullopt;
        }
        out.sd = std::array{static_cast<std::uint8_t>(value >> 16),
                            static_cast<std::uint8_t>(value >> 8),
                            static_cast<std::uint8_t>(value)};
    }
    return out;
}

nlohmann::json to_json(const radius::SliceId& slice) {
    nlohmann::json out{{"sst", slice.sst}};
    if (slice.sd.has_value()) {
        out["sd"] =
            fmt::format("{:02x}{:02x}{:02x}", (*slice.sd)[0], (*slice.sd)[1], (*slice.sd)[2]);
    }
    return out;
}

tl::expected<SliceLogins::Step, SliceLogins::Refusal>
SliceLogins::begin(const std::string& gpsi, const radius::SliceId& slice, const Bytes& eap) {
    if (std::ranges::none_of(settings_.slices,
                             [&](const auto& served) { return served.slice == slice; })) {
        return tl::make_unexpected(Refusal::SliceNotServed);
    }
    Login login;
    login.gpsi = gpsi;
    login.slice = slice;
    const auto id = sbi_core::generate_uuid_v4();
    if (!eap.empty()) {
        return ask(id, std::move(login), eap);
    }
    if (!keep(id, std::move(login))) {
        return tl::make_unexpected(Refusal::TooMany);
    }
    return Step{.id = id, .eap = {kRequest, 0, 0, 5, kIdentity}, .result = Result::Goes_On};
}

tl::expected<SliceLogins::Step, SliceLogins::Refusal>
SliceLogins::go_on(const std::string& id,
                   const std::string& gpsi,
                   const radius::SliceId& slice,
                   const Bytes& eap) {
    Login login;
    {
        // Out of the list meanwhile: a second answer for the same step finds nothing.
        const std::lock_guard lock(mutex_);
        const auto it = logins_.find(id);
        if (it == logins_.end() || it->second.until < std::chrono::steady_clock::now() ||
            it->second.gpsi != gpsi || it->second.slice != slice) {
            return tl::make_unexpected(Refusal::NoSuchLogin);
        }
        login = std::move(it->second);
        logins_.erase(it);
    }
    return ask(id, std::move(login), eap);
}

tl::expected<SliceLogins::Step, SliceLogins::Refusal>
SliceLogins::ask(const std::string& id, Login login, const Bytes& eap) {
    if (!is_eap(eap, kResponse)) {
        return tl::make_unexpected(Refusal::NotEap);
    }
    if (eap.size() > 5 && eap[4] == kIdentity) { // RFC 3579 2.1: copied into every User-Name
        login.user_name.assign(eap.begin() + 5, eap.end());
        login.user_name.resize(std::min(login.user_name.size(), kLongestText));
    }
    radius::AccessRequest request;
    request.eap = eap;
    request.state = login.state;
    request.user_name = login.user_name;
    request.nas_identifier = settings_.nas_identifier;
    if (login.gpsi.starts_with("msisdn-")) {
        request.calling_station = login.gpsi.substr(7);
    } else {
        request.external_identifier =
            login.gpsi.starts_with("extid-") ? login.gpsi.substr(6) : login.gpsi;
        if (request.external_identifier.size() > kLongestText) {
            return tl::make_unexpected(Refusal::SliceNotServed);
        }
    }

    std::vector<AaaServer> servers;
    if (login.server.has_value()) {
        servers = {*login.server};
    } else {
        request.slice = login.slice; // TS 29.561 table 16.3-2: in the initial Access-Request
        servers = std::ranges::find(settings_.slices, login.slice, &SliceAaa::slice)->servers;
    }
    auto failure = Refusal::Unreachable;
    for (const auto& server : servers) {
        auto answer = ask_aaa(server, request, settings_.times);
        if (!answer.has_value()) {
            failure =
                answer.error() == AaaFailure::NoAnswer ? Refusal::NoAnswer : Refusal::Unreachable;
            spdlog::warn("nssaaf: AAA server {} {}",
                         server.host,
                         failure == Refusal::NoAnswer ? "does not answer" : "cannot be reached");
            continue;
        }
        const bool asked_before = login.server.has_value();
        Step step{.id = id, .eap = std::move(answer->eap), .result = Result::Failure};
        if (answer->code == radius::kAccessChallenge && is_eap(step.eap, kRequest)) {
            login.server = server;
            login.state = std::move(answer->state);
            if (!keep(id, std::move(login))) {
                return tl::make_unexpected(Refusal::TooMany);
            }
            step.result = Result::Goes_On;
            return step;
        }
        if (answer->code == radius::kAccessAccept) {
            // The UE has to have proved something: an Accept for a name alone counts for nothing.
            if (asked_before) {
                step.result = Result::Success;
            } else {
                spdlog::error("nssaaf: AAA server {} accepts without a check", server.host);
                step.eap.clear();
            }
        } else if (answer->code != radius::kAccessReject) {
            spdlog::error("nssaaf: AAA server {} sent RADIUS code {} without an EAP request",
                          server.host,
                          answer->code);
            step.eap.clear();
        }
        const std::uint8_t code = step.result == Result::Success ? kSuccess : kFailure;
        if (!is_eap(step.eap, code)) {
            step.eap = {code, eap[1], 0, 4}; // RFC 3748 4.2
        }
        return step;
    }
    return tl::make_unexpected(failure);
}

bool SliceLogins::keep(const std::string& id, Login login) {
    const auto now = std::chrono::steady_clock::now();
    login.until = now + settings_.keep;
    const std::lock_guard lock(mutex_);
    if (logins_.size() >= settings_.most) {
        std::erase_if(logins_, [&](const auto& entry) { return entry.second.until < now; });
        if (logins_.size() >= settings_.most) {
            return false;
        }
    }
    logins_[id] = std::move(login);
    return true;
}

} // namespace nssaaf
