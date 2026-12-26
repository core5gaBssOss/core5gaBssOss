#include "bootstrapping.hpp"

#include "sbi_core/http_digest.hpp"

#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <stdexcept>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace gba_bsf {
namespace {

namespace digests = sbi_core::http_digest;
using aka_crypto::eap::base64_decode;
using aka_crypto::eap::base64_encode;

constexpr auto kMd5 = digests::Hash::kMd5; // AKAv1-MD5
constexpr const char* kTmpiProduct = "3gpp-gba-tmpi";

UbResponse answer(unsigned int status, const char* result) {
    UbResponse out;
    out.status = status;
    out.result = result;
    // TS 24.109 4.2: this BSF knows temporary identities.
    out.headers.emplace_back("Server", std::string("Bootstrapping-Server ") + kTmpiProduct);
    out.headers.emplace_back("Cache-Control", "no-store");
    return out;
}

// xs:dateTime in UTC, as in annex C.
std::string utc(Clock::time_point when) {
    const auto seconds = Clock::to_time_t(when);
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    std::array<char, 32> text{};
    std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text.data();
}

bool has_product(const std::string& user_agent, const std::string& product) {
    for (auto at = user_agent.find(product); at != std::string::npos;
         at = user_agent.find(product, at + 1)) {
        const auto after = at + product.size();
        const auto part_of_token = [&](std::size_t i) {
            return i < user_agent.size() &&
                   (std::isalnum(static_cast<unsigned char>(user_agent[i])) != 0 ||
                    user_agent[i] == '-');
        };
        if ((at == 0 || !part_of_token(at - 1)) && !part_of_token(after)) {
            return true;
        }
    }
    return false;
}

std::string xml_text(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

} // namespace

bool has_gba_u_uicc(const nlohmann::json& guss) {
    return guss.is_object() && guss.contains("bsfInfo") &&
           guss.at("bsfInfo").value("uiccType", "") == "GBA_U";
}

Bootstrapping::Bootstrapping(Config config, Subscribers& subscribers)
    : config_(std::move(config)), subscribers_(subscribers) {}

UbResponse Bootstrapping::handle(const UbRequest& request, Clock::time_point now) {
    if (request.method != "GET") {
        auto out = answer(405, "bad_request");
        out.headers.emplace_back("Allow", "GET");
        return out;
    }
    const auto digest = digests::parse(request.authorization);
    if (!digest.has_value()) {
        return answer(400, "bad_request"); // TS 24.109 4.2 a): also the first request has one
    }
    const auto of = [&](const char* name) { return digests::value_of(*digest, name); };
    const auto name = of("username");
    const auto realm = of("realm");
    // TS 24.109 4.2 a): "/" or the absolute URL of this BSF.
    if (name.empty() || name.size() > 512 || !config_.names.contains(realm) ||
        of("uri") != request.target ||
        (request.target != "/" && request.target != "http://" + realm + "/")) {
        return answer(400, "bad_request");
    }
    auto impi = name;
    if (is_tmpi(name)) {
        const std::lock_guard lock(mutex_);
        const auto it = impis_.find(name);
        if (it == impis_.end()) {
            // TS 33.220 4.5.2 step 2: the UE deletes it and comes back with its IMPI. The status
            // code is ours: neither this clause nor TS 24.109 names one.
            return answer(404, "unknown_tmpi");
        }
        impi = it->second;
    }
    const auto nonce = of("nonce");
    if (nonce.empty()) {
        return challenge(impi, realm, std::nullopt, 0, false, now);
    }

    std::optional<Challenge> open;
    {
        const std::lock_guard lock(mutex_);
        tidy(now);
        if (const auto it = challenges_.find(nonce);
            it != challenges_.end() && it->second.impi == impi && it->second.realm == realm &&
            it->second.expires > now) {
            open = it->second;
            drop(impi); // a challenge is answered once
        }
    }
    if (!open.has_value()) {
        return challenge(impi, realm, std::nullopt, 0, true, now);
    }

    const bool resync = digest->contains("auts");
    // RFC 3310 3.4: with "auts" the password is empty.
    const std::string password =
        resync ? std::string()
               : std::string(open->subscriber.av.xres.begin(), open->subscriber.av.xres.end());
    const bool right =
        of("opaque") == open->opaque && of("qop") == "auth-int" && of("algorithm") == "AKAv1-MD5" &&
        of("nc") == "00000001" && !of("cnonce").empty() &&
        digests::same(of("response"),
                      digests::response(kMd5, *digest, password, request.method, request.body));
    if (!right) {
        const auto failures = open->failures + 1;
        spdlog::warn("gba-bsf: wrong answer {} of {} to a challenge for {}",
                     failures,
                     config_.most_failures,
                     impi);
        return failures >= config_.most_failures
                   ? answer(403, "refused")
                   : challenge(impi, realm, std::nullopt, failures, false, now);
    }
    if (!resync) {
        return accept(*open, *digest, request, now);
    }
    const auto auts = base64_decode(of("auts"));
    if (!auts.has_value() || auts->size() != aka_crypto::Auts{}.size()) {
        return answer(400, "bad_request");
    }
    Resync info{.rand = open->subscriber.av.rand, .auts = {}};
    std::ranges::copy(*auts, info.auts.begin());
    // A UE that never gets in step is stopped like one that answers wrongly.
    return open->failures + 1 >= config_.most_failures
               ? answer(403, "refused")
               : challenge(impi, realm, info, open->failures + 1, false, now);
}

UbResponse Bootstrapping::challenge(const std::string& impi,
                                    const std::string& realm,
                                    const std::optional<Resync>& resync,
                                    unsigned int failures,
                                    bool stale,
                                    Clock::time_point now) {
    const auto send = [&](const std::string& nonce, const std::string& opaque) {
        auto out = answer(401, resync ? "resynchronised" : "challenged");
        out.headers.emplace_back("WWW-Authenticate",
                                 "Digest realm=" + digests::quoted(realm) + ", nonce=\"" + nonce +
                                     R"(", algorithm=AKAv1-MD5, qop="auth-int", opaque=")" +
                                     opaque + "\"" + (stale ? ", stale=true" : ""));
        return out;
    };
    const auto still_open = [&]() -> std::optional<UbResponse> { // with mutex_ held
        const auto nonce = nonces_.find(impi);
        if (nonce == nonces_.end()) {
            return std::nullopt;
        }
        const auto& open = challenges_.at(nonce->second);
        return open.realm == realm && open.expires > now
                   ? std::optional(send(nonce->second, open.opaque))
                   : std::nullopt;
    };
    {
        const std::lock_guard lock(mutex_);
        tidy(now);
        if (auto same = still_open()) {
            return *same;
        }
        if (challenges_.size() >= config_.most_challenges) {
            spdlog::error("gba-bsf: {} open challenges, no more", challenges_.size());
            return answer(503, "overload");
        }
    }

    auto subscriber = subscribers_.get("impi-" + impi, resync);
    if (!subscriber.has_value()) {
        switch (subscriber.error()) {
            case SourceError::UnknownUser:
            case SourceError::ResyncRefused:
                spdlog::warn("gba-bsf: no challenge for {}: {}",
                             impi,
                             subscriber.error() == SourceError::UnknownUser
                                 ? "unknown user"
                                 : "its AUTS is not genuine");
                return answer(403, "refused");
            case SourceError::Unavailable:
                break;
        }
        return answer(503, "no_vector");
    }
    Challenge made{.impi = impi,
                   .realm = realm,
                   .opaque = {},
                   .subscriber = std::move(*subscriber),
                   .gba_u = false,
                   .failures = failures,
                   .expires = now + config_.challenge_lifetime};
    if (has_gba_u_uicc(made.subscriber.guss)) {
        made.gba_u = true;
        made.subscriber.av = for_gba_u(std::move(made.subscriber.av));
    }
    std::array<std::uint8_t, 16> random{};
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
    made.opaque = aka_crypto::to_hex(random);
    Bytes nonce_bytes(made.subscriber.av.rand.begin(), made.subscriber.av.rand.end());
    nonce_bytes.insert(
        nonce_bytes.end(), made.subscriber.av.autn.begin(), made.subscriber.av.autn.end());
    const auto nonce = base64_encode(nonce_bytes);

    const std::lock_guard lock(mutex_);
    if (auto same = still_open()) {
        return *same; // two requests at the same time
    }
    drop(impi);
    auto out = send(nonce, made.opaque);
    challenges_.insert_or_assign(nonce, std::move(made));
    nonces_.insert_or_assign(impi, nonce);
    return out;
}

UbResponse Bootstrapping::accept(const Challenge& open,
                                 const std::map<std::string, std::string>& digest,
                                 const UbRequest& request,
                                 Clock::time_point now) {
    const auto& av = open.subscriber.av;
    Session made;
    made.b_tid = base64_encode({av.rand.begin(), av.rand.end()}) + "@" + open.realm;
    made.impi = open.impi;
    made.ks = ks_of(av);
    made.rand = av.rand;
    made.guss = open.subscriber.guss;
    made.gba_u = open.gba_u;
    // The time in the answer has no fractions of a second.
    made.created = std::chrono::floor<std::chrono::seconds>(now);
    auto lifetime = config_.key_lifetime;
    if (made.guss.is_object() && made.guss.contains("bsfInfo")) {
        // The operator's limit for this user can only be shorter than that for all.
        const auto own = made.guss.at("bsfInfo").value("lifeTime", std::int64_t{0});
        if (own > 0) {
            lifetime = std::min(lifetime, std::chrono::seconds(own));
        }
    }
    made.expires = made.created + lifetime;

    auto out = answer(200, "bootstrapped");
    out.headers.emplace_back("Content-Type", "application/vnd.3gpp.bsf+xml");
    out.body = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<BootstrappingInfo xmlns=\"uri:3gpp-gba\">\n"
               "  <btid>" +
               xml_text(made.b_tid) + "</btid>\n  <lifetime>" + utc(made.expires) +
               "</lifetime>\n  <Extension>\n    <currenttime>" + utc(now) +
               "</currenttime>\n  </Extension>\n</BootstrappingInfo>\n";
    out.headers.emplace_back(
        "Authentication-Info",
        digests::authentication_info(
            kMd5, digest, std::string(av.xres.begin(), av.xres.end()), out.body));

    const std::lock_guard lock(mutex_);
    const auto old = b_tids_.find(made.impi);
    if (old == b_tids_.end() && sessions_.size() >= config_.most_sessions) {
        spdlog::error("gba-bsf: {} keys, no more", sessions_.size());
        return answer(503, "overload");
    }
    if (old != b_tids_.end()) {
        sessions_.erase(old->second);
    }
    drop_tmpi(made.impi);
    if (has_product(request.user_agent, kTmpiProduct)) {
        const auto tmpi = tmpi_of(made.ks, made.rand, made.impi, open.realm);
        impis_.insert_or_assign(tmpi, made.impi);
        tmpis_.insert_or_assign(made.impi, tmpi);
    }
    b_tids_.insert_or_assign(made.impi, made.b_tid);
    const auto b_tid = made.b_tid;
    sessions_.insert_or_assign(b_tid, std::move(made));
    return out;
}

std::optional<Session> Bootstrapping::session(const std::string& b_tid, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(b_tid);
    return it == sessions_.end() || it->second.expires <= now ? std::nullopt
                                                              : std::optional(it->second);
}

void Bootstrapping::forget(const std::string& impi) {
    const std::lock_guard lock(mutex_);
    if (const auto it = b_tids_.find(impi); it != b_tids_.end()) {
        sessions_.erase(it->second);
        b_tids_.erase(it);
        drop_tmpi(impi);
    }
}

void Bootstrapping::drop_tmpi(const std::string& impi) {
    if (const auto it = tmpis_.find(impi); it != tmpis_.end()) {
        impis_.erase(it->second);
        tmpis_.erase(it);
    }
}

void Bootstrapping::drop(const std::string& impi) {
    if (const auto it = nonces_.find(impi); it != nonces_.end()) {
        challenges_.erase(it->second);
        nonces_.erase(it);
    }
}

// The temporary identity goes with the key: the UE then comes with its IMPI (TS 33.220 4.4.13 lets
// the BSF choose when).
void Bootstrapping::tidy(Clock::time_point now) {
    if (now < next_tidy_) {
        return;
    }
    next_tidy_ = now + std::chrono::seconds(10);
    std::erase_if(challenges_, [&](const auto& entry) {
        const bool over = entry.second.expires <= now;
        if (over) {
            nonces_.erase(entry.second.impi);
        }
        return over;
    });
    std::erase_if(sessions_, [&](const auto& entry) {
        const bool over = entry.second.expires <= now;
        if (over) {
            b_tids_.erase(entry.second.impi);
            drop_tmpi(entry.second.impi);
        }
        return over;
    });
}

} // namespace gba_bsf
