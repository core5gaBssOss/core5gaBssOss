#include "slice_logins.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <fmt/format.h>
#include <string_view>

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
constexpr std::string_view kNai = "nai-";

// TS 33.501 I.2.2.2.2 step 9: the Accept has the MSK (RFC 2548 2.4, the first half in
// MS-MPPE-Recv-Key) and, for an anonymous SUPI, who it is. A server speaks for its own realm only.
bool proves(const std::string& asked, const radius::Received& accept, SliceLogins::Step& step) {
    if (accept.recv_key.size() != 32 || accept.send_key.size() != 32) {
        return false;
    }
    const auto told = std::string(kNai) + accept.user_name;
    if (is_anonymous(asked)) {
        if (is_anonymous(told) || realm_of(told) != realm_of(asked)) {
            return false;
        }
        step.supi = told;
    } else {
        if (!accept.user_name.empty() && told != asked) {
            return false;
        }
        step.supi = asked;
    }
    step.msk = accept.recv_key;
    step.msk.insert(step.msk.end(), accept.send_key.begin(), accept.send_key.end());
    return true;
}

} // namespace

std::string realm_of(const std::string& supi) {
    const auto at = supi.rfind('@');
    return supi.starts_with(kNai) && at != std::string::npos ? supi.substr(at + 1) : std::string{};
}

bool is_anonymous(const std::string& supi) {
    return supi.starts_with("nai-@") || supi.starts_with("nai-anonymous@");
}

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
    Login login;
    login.ue = gpsi;
    login.slice = slice;
    if (servers_of(login) == nullptr) {
        return tl::make_unexpected(Refusal::SliceNotServed);
    }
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
    auto login = take(id, gpsi, slice);
    return login.has_value() ? ask(id, std::move(*login), eap) : tl::make_unexpected(login.error());
}

tl::expected<SliceLogins::Step, SliceLogins::Refusal>
SliceLogins::begin_primary(const std::string& supi, const Bytes& eap) {
    Login login;
    login.ue = supi;
    if (servers_of(login) == nullptr || supi.size() > kLongestText) {
        return tl::make_unexpected(Refusal::RealmNotServed);
    }
    auto identity = eap;
    if (identity.empty()) {
        const auto nai = supi.substr(kNai.size());
        identity = {kResponse, 0, 0, static_cast<std::uint8_t>(5 + nai.size()), kIdentity};
        identity.insert(identity.end(), nai.begin(), nai.end());
    }
    return ask(sbi_core::generate_uuid_v4(), std::move(login), identity);
}

tl::expected<SliceLogins::Step, SliceLogins::Refusal>
SliceLogins::go_on_primary(const std::string& id, const std::string& supi, const Bytes& eap) {
    auto login = take(id, supi, std::nullopt);
    return login.has_value() ? ask(id, std::move(*login), eap) : tl::make_unexpected(login.error());
}

// Out of the list meanwhile: a second answer for the same step finds nothing.
tl::expected<SliceLogins::Login, SliceLogins::Refusal> SliceLogins::take(
    const std::string& id, const std::string& ue, const std::optional<radius::SliceId>& slice) {
    const std::lock_guard lock(mutex_);
    const auto it = logins_.find(id);
    if (it == logins_.end() || it->second.until < std::chrono::steady_clock::now() ||
        it->second.ue != ue || it->second.slice != slice) {
        return tl::make_unexpected(Refusal::NoSuchLogin);
    }
    auto login = std::move(it->second);
    logins_.erase(it);
    return login;
}

const std::vector<AaaServer>* SliceLogins::servers_of(const Login& login) const {
    if (login.slice.has_value()) {
        const auto it = std::ranges::find(settings_.slices, *login.slice, &SliceAaa::slice);
        return it == settings_.slices.end() ? nullptr : &it->servers;
    }
    const auto it = std::ranges::find(settings_.realms, realm_of(login.ue), &RealmAaa::realm);
    return it == settings_.realms.end() || it->realm.empty() ? nullptr : &it->servers;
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
    if (!login.slice.has_value()) {
        // The User-Name says who it is.
    } else if (login.ue.starts_with("msisdn-")) {
        request.calling_station = login.ue.substr(7);
    } else {
        request.external_identifier =
            login.ue.starts_with("extid-") ? login.ue.substr(6) : login.ue;
        if (request.external_identifier.size() > kLongestText) {
            return tl::make_unexpected(Refusal::SliceNotServed);
        }
    }

    std::vector<AaaServer> servers;
    if (login.server.has_value()) {
        servers = {*login.server};
    } else {
        request.slice = login.slice; // TS 29.561 table 16.3-2: in the initial Access-Request
        servers = *servers_of(login);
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
                step.result = login.slice.has_value() || proves(login.ue, *answer, step)
                                  ? Result::Success
                                  : Result::Failure;
                if (step.result == Result::Failure) {
                    spdlog::error("nssaaf: AAA server {} accepts, but without the keys or for "
                                  "somebody else",
                                  server.host);
                }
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
