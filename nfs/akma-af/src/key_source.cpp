#include "key_source.hpp"

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

#include "TS29535_Naanf_AKMA.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace akma_af {
namespace {

using nlohmann::json;

constexpr std::size_t kMostContexts = 100'000;
// TS29535_Naanf_AKMA.yaml, oAuth2ClientCredentials: the second scope is for the SUPI in the answer.
constexpr const char* kScope = "naanf-akma naanf-akma:applicationkeyget:supi-access";

} // namespace

std::string af_id(const std::string& fqdn, std::uint16_t cipher_suite) {
    std::array<char, 16> protocol{};
    std::snprintf(protocol.data(), protocol.size(), ".010001%04x", cipher_suite);
    return fqdn + protocol.data();
}

KeySource::KeySource(std::string aanf_base,
                     const std::string& nrf_base,
                     const std::string& nf_instance_id,
                     std::string fqdn,
                     std::chrono::seconds keep,
                     std::chrono::milliseconds timeout,
                     sbi_core::http2::TlsConfig tls)
    : aanf_base_(std::move(aanf_base)), fqdn_(std::move(fqdn)), keep_(keep), client_(tls),
      token_client_(std::move(tls)),
      token_(token_client_, nrf_base + "/oauth2/token", nf_instance_id, kScope, "AANF") {
    client_.set_timeouts(timeout, timeout);
    token_client_.set_timeouts(timeout, timeout);
}

tl::expected<AkmaContext, KeySource::NoKey> KeySource::get(const std::string& a_kid,
                                                           std::uint16_t cipher_suite) {
    const auto id = af_id(fqdn_, cipher_suite);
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
    const auto no_key = [](bool refused, std::string why) {
        return tl::make_unexpected(NoKey{.refused = refused, .why = std::move(why)});
    };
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
    AkmaContext out;
    try {
        const auto data = json::parse(resp->body).get<sbi_gen::AkmaAfKeyData>();
        const auto kaf = aka_crypto::from_hex<32>(data.kaf);
        const auto expiry = sbi_core::parse_rfc3339(data.expiry);
        if (!kaf.has_value() || !expiry.has_value() || !data.supi.has_value()) {
            return no_key(false, "the AAnF's answer has no usable key, expiry or SUPI");
        }
        out.password = aka_crypto::eap::base64_encode({kaf->begin(), kaf->end()});
        out.supi = *data.supi;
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

} // namespace akma_af
