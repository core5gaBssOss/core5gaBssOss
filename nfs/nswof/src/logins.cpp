#include "logins.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <regex>

namespace nswof {
namespace {

// RFC 3748 4.
constexpr std::uint8_t kResponse = 2;
constexpr std::uint8_t kFailure = 4;
constexpr std::uint8_t kIdentityType = 1;

bool is_response(const Bytes& eap) {
    return eap.size() >= 5 && eap[0] == kResponse &&
           (static_cast<std::size_t>(eap[2]) << 8 | eap[3]) == eap.size();
}

Bytes failure(const Bytes& response) {
    return {kFailure, response.size() > 1 ? response[1] : std::uint8_t{0}, 0, 4};
}

std::string realm_of(const Plmn& plmn) {
    return "5gc-nswo.mnc" + std::string(3 - plmn.mnc.size(), '0') + plmn.mnc + ".mcc" + plmn.mcc +
           ".3gppnetwork.org";
}

} // namespace

std::optional<std::string> suci_of(const std::string& nai, const std::vector<Plmn>& home) {
    const auto at = nai.rfind('@');
    if (at == std::string::npos || nai.size() > 1024) {
        return std::nullopt;
    }
    std::string user = nai.substr(0, at);
    std::string realm = nai.substr(at + 1);
    // Decorated for a visited network: "<home realm>!<username>@<visited realm>".
    if (const auto mark = user.find('!'); mark != std::string::npos) {
        realm = user.substr(0, mark);
        user.erase(0, mark + 1);
    }
    std::ranges::transform(realm, realm.begin(), [](unsigned char c) { // a domain name
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
    const auto plmn =
        std::ranges::find_if(home, [&](const Plmn& one) { return realm == realm_of(one); });
    if (plmn == home.end()) {
        return std::nullopt;
    }
    const std::string start = "suci-0-" + plmn->mcc + "-" + plmn->mnc + "-";
    static const std::regex null_scheme(R"(type0\.rid([0-9]{1,4})\.schid0\.userid([0-9]{5,12}))");
    static const std::regex ecies(R"(type0\.rid([0-9]{1,4})\.schid([12])\.hnkey([0-9]{1,3}))"
                                  R"(\.ecckey([0-9A-Fa-f]{64,66})\.cip([0-9A-Fa-f]{2,64}))"
                                  R"(\.mac([0-9A-Fa-f]{16}))");
    std::smatch part;
    if (std::regex_match(user, part, null_scheme)) {
        return start + part.str(1) + "-0-0-" + part.str(2);
    }
    if (std::regex_match(user, part, ecies)) {
        return start + part.str(1) + "-" + part.str(2) + "-" + part.str(3) + "-" + part.str(4) +
               part.str(5) + part.str(6);
    }
    return std::nullopt;
}

EapAnswer
Logins::handle(const std::string& peer, const EapRequest& request, Clock::time_point now) {
    if (!is_response(request.eap)) {
        return {.result = result::kInvalidAvpValue, .user_name = request.user_name};
    }
    const Key key{peer, request.session_id};
    std::optional<Login> login;
    {
        const std::lock_guard lock(mutex_);
        if (auto found = logins_.extract(key); !found.empty() && found.mapped().expires > now) {
            login = std::move(found.mapped());
        }
    }

    tl::expected<Ausf::Step, Ausf::Error> step = tl::make_unexpected(Ausf::Error::Rejected);
    if (request.eap[4] == kIdentityType) { // steps 3 to 5; also when the UE begins again
        const std::string identity(request.eap.begin() + 5, request.eap.end());
        const auto suci = suci_of(identity, config_.now()->home);
        if (!suci.has_value()) {
            spdlog::warn("nswof: {} sent an identity that is not a SUCI for NSWO of this network",
                         peer);
            return {.result = result::kAuthenticationRejected,
                    .eap = failure(request.eap),
                    .user_name = identity};
        }
        login = Login{.session = {}, .user_name = identity, .expires = {}};
        step = ausf_.begin(*suci);
    } else if (login.has_value()) { // step 14
        step = ausf_.go_on(login->session, request.eap);
    } else {
        return {.result = result::kUnknownSession, .user_name = request.user_name};
    }

    if (!step.has_value()) {
        const bool rejected = step.error() == Ausf::Error::Rejected;
        return {.result = rejected ? result::kAuthenticationRejected : result::kUnableToComply,
                .eap = failure(request.eap),
                .user_name = login->user_name};
    }
    EapAnswer out{.eap = std::move(step->eap), .user_name = login->user_name};
    if (!step->session.empty()) {
        login->session = std::move(step->session);
        login->expires = now + config_.now()->login_time;
        if (!keep(key, std::move(*login), now)) {
            spdlog::error("nswof: {} logins are open, no more", config_.now()->most_logins);
            return {.result = result::kTooBusy};
        }
        out.result = result::kMultiRoundAuth;
    } else if (!step->msk.empty()) {
        out.result = result::kSuccess;
        out.msk = std::move(step->msk);
        out.session_seconds = config_.now()->session_seconds;
    } else {
        out.result = result::kAuthenticationRejected;
    }
    return out;
}

bool Logins::keep(const Key& key, Login login, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    if (logins_.size() >= config_.now()->most_logins) {
        std::erase_if(logins_, [&](const auto& entry) { return entry.second.expires <= now; });
    }
    if (logins_.size() >= config_.now()->most_logins) {
        return false;
    }
    logins_.insert_or_assign(key, std::move(login));
    return true;
}

std::size_t Logins::open() const {
    const std::lock_guard lock(mutex_);
    return logins_.size();
}

} // namespace nswof
