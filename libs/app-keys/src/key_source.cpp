#include "app_keys/key_source.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/impi.hpp"

#include <nlohmann/json.hpp>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

#include "TS29309_Nbsp_GBA.hpp"
#include "TS29535_Naanf_AKMA.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace app_keys {
namespace {

using nlohmann::json;

constexpr std::size_t kMostContexts = 100'000;
// TS29535_Naanf_AKMA.yaml, oAuth2ClientCredentials: the second scope is for the SUPI in the answer.
constexpr const char* kScope = "naanf-akma naanf-akma:applicationkeyget:supi-access";
// ADR-0911: how the P-TIDs of this AF begin. No B-TID does: "-" is not in Base64.
const std::string kPushed = "ptid-";
// A pushed key is made before there is a connection, so its cipher suite is chosen here:
// TLS_AES_256_GCM_SHA384, which this AF's server prefers.
constexpr std::uint16_t kPushCipherSuite = 0x1302;

tl::unexpected<KeySource::NoKey> no_key(bool refused, std::string why) {
    return tl::make_unexpected(
        KeySource::NoKey{.refused = refused, .renew = false, .why = std::move(why)});
}

// Without its expiry. Only customers whose IMPI has the IMSI are known to the BSS here.
std::optional<PhoneContext> context_of(const std::string& key_hex,
                                       const std::optional<std::string>& impi) {
    const auto key = aka_crypto::from_hex<32>(key_hex);
    const auto imsi = impi ? sbi_core::impi::imsi_of(*impi) : std::nullopt;
    if (!key.has_value() || !imsi.has_value()) {
        return std::nullopt;
    }
    return PhoneContext{.key = *key, .supi = "imsi-" + *imsi, .gpsi = "", .until = {}};
}

} // namespace

std::string password_of(const PhoneContext& context) {
    return aka_crypto::eap::base64_encode({context.key.begin(), context.key.end()});
}

std::string digest_protocol(std::uint16_t cipher_suite) {
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "010001%04x", cipher_suite);
    return text.data();
}

std::string af_id(const std::string& fqdn, const std::string& protocol) {
    return fqdn + "." + protocol;
}

KeySource::KeySource(std::string aanf_base,
                     const std::string& nrf_base,
                     const std::string& nf_instance_id,
                     std::string fqdn,
                     std::chrono::seconds keep,
                     std::chrono::milliseconds timeout,
                     sbi_core::http2::TlsConfig tls,
                     Identity identity)
    : aanf_base_(std::move(aanf_base)), fqdn_(std::move(fqdn)), keep_(keep), identity_(identity),
      client_(tls), token_client_(std::move(tls)),
      token_(token_client_, nrf_base + "/oauth2/token", nf_instance_id, kScope, "AANF") {
    client_.set_timeouts(timeout, timeout);
    token_client_.set_timeouts(timeout, timeout);
}

tl::expected<PhoneContext, KeySource::NoKey> KeySource::get(const std::string& a_kid,
                                                            const std::string& protocol) {
    const auto id = af_id(fqdn_, protocol);
    const auto name = a_kid + "\n" + id;
    const auto now = std::chrono::system_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = contexts_.find(name); it != contexts_.end()) {
            if (it->second.until > now) {
                return it->second;
            }
            contexts_.erase(it);
        }
    }
    sbi_gen::AkmaAfKeyRequest ask{};
    ask.afId = id;
    ask.aKId = a_kid;
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = aanf_base_ + "/naanf-akma/v1/retrieve-applicationkey";
    req.headers.emplace("content-type", "application/json");
    if (const auto token = token_.get_bearer_token(); token.has_value()) {
        req.headers.emplace("authorization", "Bearer " + *token);
    }
    req.body = json(ask).dump();
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        return no_key(false, "the AAnF did not answer: " + resp.error());
    }
    if (resp->status != 200) {
        // 403: no KAKMA for this A-KID, a roaming UE, or an AF that may not ask.
        return no_key(resp->status == 403, "the AAnF answered " + std::to_string(resp->status));
    }
    PhoneContext out;
    try {
        const auto data = json::parse(resp->body).get<sbi_gen::AkmaAfKeyData>();
        const auto kaf = aka_crypto::from_hex<32>(data.kaf);
        const auto expiry = sbi_core::parse_rfc3339(data.expiry);
        const auto& who = identity_ == Identity::Supi ? data.supi : data.gpsi;
        if (!kaf.has_value() || !expiry.has_value() || !who.has_value()) {
            return no_key(false, "the AAnF's answer has no usable key, expiry or identity");
        }
        out.key = *kaf;
        out.supi = data.supi.value_or("");
        out.gpsi = data.gpsi.value_or("");
        out.until = std::min(*expiry, now + keep_);
    } catch (const std::exception& e) {
        return no_key(false, std::string("the AAnF's answer: ") + e.what());
    }
    const std::lock_guard lock(mutex_);
    if (contexts_.size() >= kMostContexts) {
        std::erase_if(contexts_, [&](const auto& entry) { return entry.second.until <= now; });
    }
    if (contexts_.size() < kMostContexts) {
        contexts_.insert_or_assign(name, out);
    }
    return out;
}

GbaKeySource::GbaKeySource(std::string bsf_base,
                           const std::string& nrf_base,
                           const std::string& nf_instance_id,
                           std::string fqdn,
                           std::chrono::seconds keep,
                           std::chrono::milliseconds timeout,
                           sbi_core::http2::TlsConfig tls)
    : bsf_base_(std::move(bsf_base)), fqdn_(std::move(fqdn)), keep_(keep), client_(tls),
      token_client_(std::move(tls)),
      token_(token_client_, nrf_base + "/oauth2/token", nf_instance_id, "nbsp-gba", "GBA_BSF") {
    client_.set_timeouts(timeout, timeout);
    token_client_.set_timeouts(timeout, timeout);
}

tl::expected<std::string, KeySource::NoKey> GbaKeySource::ask(const std::string& operation,
                                                              const std::string& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = bsf_base_ + "/nbsp-gba/v1/" + operation;
    req.headers.emplace("content-type", "application/json");
    if (const auto token = token_.get_bearer_token(); token.has_value()) {
        req.headers.emplace("authorization", "Bearer " + *token);
    }
    req.body = body;
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        return no_key(false, "the GBA BSF did not answer: " + resp.error());
    }
    if (resp->status != 200) {
        return tl::make_unexpected(
            KeySource::NoKey{.refused = resp->status == 403,
                             .renew = resp->status == 404,
                             .why = "the GBA BSF answered " + std::to_string(resp->status)});
    }
    return std::move(resp->body);
}

void GbaKeySource::keep(const std::string& name, const PhoneContext& context) {
    const auto now = std::chrono::system_clock::now();
    const std::lock_guard lock(mutex_);
    if (contexts_.size() >= kMostContexts) {
        std::erase_if(contexts_, [&](const auto& entry) { return entry.second.until <= now; });
    }
    if (contexts_.size() < kMostContexts) {
        contexts_.insert_or_assign(name, context);
    }
}

tl::expected<PhoneContext, KeySource::NoKey> GbaKeySource::get(const std::string& id,
                                                               const std::string& protocol) {
    const auto name = id + "\n" + protocol;
    const auto now = std::chrono::system_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = contexts_.find(name); it != contexts_.end()) {
            if (it->second.until > now) {
                return it->second;
            }
            contexts_.erase(it);
        }
    }
    if (id.starts_with(kPushed)) { // a pushed key is only here
        return tl::make_unexpected(KeySource::NoKey{
            .refused = false, .renew = true, .why = "there is no such pushed key, or no longer"});
    }
    sbi_gen::BootstrappingInfoRequest request{};
    request.btId = id;
    request.nafId.nafFqdn = fqdn_;
    request.nafId.uaSecProtId = protocol;
    const auto answer = ask("bootstrapping-info-retrieval", json(request).dump());
    if (!answer.has_value()) {
        return tl::make_unexpected(answer.error());
    }
    try {
        const auto data = json::parse(*answer).get<sbi_gen::BootstrappingInfoResponse>();
        auto out = context_of(data.meKeyMaterial, data.impi);
        const auto expiry = data.keyExpiryTime ? sbi_core::parse_rfc3339(*data.keyExpiryTime)
                                               : std::optional(now + keep_);
        if (!out.has_value() || !expiry.has_value()) {
            return no_key(false, "the GBA BSF's answer has no usable key, expiry or IMPI");
        }
        out->until = std::min(*expiry, now + keep_);
        keep(name, *out);
        return *out;
    } catch (const std::exception& e) {
        return no_key(false, std::string("the GBA BSF's answer: ") + e.what());
    }
}

tl::expected<GbaKeySource::Pushed, KeySource::NoKey>
GbaKeySource::push(const std::string& msisdn, std::chrono::seconds lifetime) {
    std::array<std::uint8_t, 16> random{};
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) {
        return no_key(false, "no random numbers");
    }
    sbi_gen::PushInfoRequest request{};
    request.ueId = msisdn;
    request.ueIdType.value = sbi_gen::UeIdType::PUBLIC;
    request.nafId.nafFqdn = fqdn_;
    request.nafId.uaSecProtId = digest_protocol(kPushCipherSuite);
    request.ptId = kPushed + aka_crypto::to_hex(random);
    request.uiccOrMe.value = sbi_gen::UiccOrMe::GBA_ME;
    request.requestedLifeTime =
        sbi_core::format_rfc3339(std::chrono::system_clock::now() + lifetime);
    request.privateIdRequest = true;
    const auto answer = ask("push-info-retrieval", json(request).dump());
    if (!answer.has_value()) {
        return tl::make_unexpected(answer.error());
    }
    try {
        const auto data = json::parse(*answer).get<sbi_gen::PushInfoResponse>();
        auto out = context_of(data.meKeyMaterial, data.impi);
        const auto expiry =
            sbi_core::parse_rfc3339(data.keyExpiryTime.value_or(request.requestedLifeTime));
        if (!out.has_value() || !expiry.has_value()) {
            return no_key(false, "the GBA BSF's answer has no usable key, expiry or IMPI");
        }
        out->until = *expiry;
        keep(request.ptId + "\n" + digest_protocol(kPushCipherSuite), *out);
        return Pushed{.push_info = data.gbaPushInfo, .until = *expiry};
    } catch (const std::exception& e) {
        return no_key(false, std::string("the GBA BSF's answer: ") + e.what());
    }
}

} // namespace app_keys
