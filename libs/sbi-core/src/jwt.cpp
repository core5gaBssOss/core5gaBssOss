#include "sbi_core/jwt.hpp"

#include <spdlog/spdlog.h>

#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <stdexcept>

namespace sbi_core::jwt {

namespace {

using Traits = ::jwt::traits::nlohmann_json;

// Each throws when the file has no usable key.
std::string read_private_key(const std::string& path) {
    auto pem = read_text_file(path);
    ::jwt::algorithm::es256("", pem, "", "");
    return pem;
}

std::vector<std::string> read_public_keys(const std::string& path) {
    const auto pem = read_text_file(path);
    const std::string begin = "-----BEGIN PUBLIC KEY-----", end = "-----END PUBLIC KEY-----";
    std::vector<std::string> keys;
    for (auto at = pem.find(begin); at != std::string::npos; at = pem.find(begin, at + 1)) {
        const auto stop = pem.find(end, at);
        if (stop == std::string::npos) {
            throw std::runtime_error("sbi_core::jwt: half a key in " + path);
        }
        keys.push_back(pem.substr(at, stop + end.size() - at) + "\n");
        ::jwt::algorithm::es256(keys.back(), "", "", "");
    }
    if (keys.empty()) {
        throw std::runtime_error("sbi_core::jwt: no public key in " + path);
    }
    return keys;
}

} // namespace

Issuer::Issuer(std::string private_key_pem_path, std::string issuer_nf_instance_id)
    : path_(std::move(private_key_pem_path)), watch_({path_}),
      private_key_pem_(read_private_key(path_)),
      issuer_nf_instance_id_(std::move(issuer_nf_instance_id)) {}

std::string Issuer::key_pem() {
    const std::lock_guard lock(mutex_);
    if (watch_.changed()) {
        try {
            private_key_pem_ = read_private_key(path_);
            spdlog::info("sbi-core: tokens are signed with the new key of {}", path_);
        } catch (const std::exception& e) {
            spdlog::warn("sbi-core: the earlier key for tokens stays in use: {}", e.what());
        }
    }
    return private_key_pem_;
}

IssueResult Issuer::issue(const std::string& subject_nf_instance_id,
                          const std::string& audience_nf_type,
                          const std::string& scope,
                          std::chrono::seconds ttl,
                          const nlohmann::json& more_claims) {
    const auto now = std::chrono::system_clock::now();

    auto claims = ::jwt::create<Traits>()
                      .set_issuer(issuer_nf_instance_id_)
                      .set_subject(subject_nf_instance_id)
                      .set_audience(audience_nf_type)
                      .set_issued_at(now)
                      .set_expires_at(now + ttl)
                      .set_payload_claim("scope", ::jwt::basic_claim<Traits>(scope));
    for (const auto& [name, value] : more_claims.items()) {
        claims.set_payload_claim(name, ::jwt::basic_claim<Traits>(value));
    }
    auto token = claims.sign(::jwt::algorithm::es256("", key_pem(), "", ""));

    return IssueResult{.token = std::move(token), .token_type = "Bearer", .expires_in = ttl};
}

Verifier::Verifier(std::string public_key_pem_path, std::string expected_issuer_nf_instance_id)
    : path_(std::move(public_key_pem_path)), watch_({path_}), keys_(read_public_keys(path_)),
      expected_issuer_(std::move(expected_issuer_nf_instance_id)) {}

std::vector<std::string> Verifier::keys() {
    const std::lock_guard lock(mutex_);
    if (watch_.changed()) {
        try {
            keys_ = read_public_keys(path_);
            spdlog::info(
                "sbi-core: tokens are checked with the {} key(s) of {}", keys_.size(), path_);
        } catch (const std::exception& e) {
            spdlog::warn("sbi-core: the earlier keys for tokens stay in use: {}", e.what());
        }
    }
    return keys_;
}

VerifyResult Verifier::verify(const std::string& token) {
    VerifyResult result;
    try {
        const auto decoded = ::jwt::decode<Traits>(token);

        const auto keys = this->keys();
        for (std::size_t i = 0; i < keys.size(); ++i) {
            try {
                auto rules = ::jwt::verify<Traits>().allow_algorithm(
                    ::jwt::algorithm::es256(keys[i], "", "", ""));
                if (expected_issuer_ != kAnyIssuer) {
                    rules.with_issuer(expected_issuer_);
                }
                rules.verify(decoded);
                break;
            } catch (const ::jwt::error::signature_verification_exception&) {
                if (i + 1 == keys.size()) {
                    throw; // the signature of no key; every other error is the token's own
                }
            }
        }

        result.valid = true;
        result.claims = nlohmann::json::parse(decoded.get_payload(), nullptr, false);
        if (decoded.has_subject()) {
            result.subject = decoded.get_subject();
        } else {
            result.missing_claims.emplace_back("sub");
        }
        if (decoded.has_audience()) {
            const auto aud = decoded.get_audience();
            result.audiences.assign(aud.begin(), aud.end());
            if (!aud.empty()) {
                result.audience = *aud.begin();
            }
        }
        if (result.audiences.empty()) {
            result.missing_claims.emplace_back("aud");
        }
        if (decoded.has_payload_claim("scope")) {
            result.scope = decoded.get_payload_claim("scope").as_string();
        } else {
            result.missing_claims.emplace_back("scope");
        }
        if (!decoded.has_expires_at()) {
            result.missing_claims.emplace_back("exp");
        }
    } catch (const std::exception& e) {
        result.valid = false;
        result.error = e.what();
    }
    return result;
}

} // namespace sbi_core::jwt
