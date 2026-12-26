#include "sbi_core/http_digest.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace sbi_core::http_digest {
namespace {

std::string hex_hash(Hash hash, const std::string& text) {
    constexpr const char* kDigits = "0123456789abcdef";
    std::array<unsigned char, EVP_MAX_MD_SIZE> raw{};
    unsigned int size = 0;
    if (EVP_Digest(text.data(),
                   text.size(),
                   raw.data(),
                   &size,
                   hash == Hash::kMd5 ? EVP_md5() : EVP_sha256(),
                   nullptr) != 1) {
        throw std::runtime_error("the hash of HTTP Digest failed");
    }
    std::string out;
    for (unsigned int i = 0; i < size; ++i) {
        out += kDigits[raw.at(i) >> 4U];
        out += kDigits[raw.at(i) & 0x0FU];
    }
    return out;
}

} // namespace

std::optional<Parameters> parse(const std::string& header) {
    constexpr std::string_view kScheme = "digest ";
    if (header.size() < kScheme.size() ||
        !std::equal(kScheme.begin(), kScheme.end(), header.begin(), [](char a, char b) {
            return a == std::tolower(static_cast<unsigned char>(b));
        })) {
        return std::nullopt;
    }
    Parameters out;
    std::size_t at = kScheme.size();
    const auto skip = [&](const char* these) {
        at = std::min(header.find_first_not_of(these, at), header.size());
    };
    for (skip(" \t,"); at < header.size(); skip(" \t,")) {
        const auto equals = header.find('=', at);
        if (equals == std::string::npos) {
            return std::nullopt;
        }
        auto name = header.substr(at, equals - at);
        name.erase(name.find_last_not_of(" \t") + 1);
        std::ranges::transform(
            name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        at = equals + 1;
        skip(" \t");
        std::string value;
        if (at < header.size() && header[at] == '"') {
            for (++at; at < header.size() && header[at] != '"'; ++at) {
                if (header[at] == '\\' && ++at == header.size()) {
                    return std::nullopt;
                }
                value += header[at];
            }
            if (at++ >= header.size()) {
                return std::nullopt; // no closing quote
            }
        } else {
            const auto end = std::min(header.find_first_of(" \t,", at), header.size());
            value = header.substr(at, end - at);
            at = end;
        }
        skip(" \t");
        if (name.empty() || (at < header.size() && header[at] != ',') ||
            !out.emplace(std::move(name), std::move(value)).second) {
            return std::nullopt; // also a parameter that is there twice
        }
    }
    return out;
}

std::string value_of(const Parameters& digest, const std::string& name) {
    const auto it = digest.find(name);
    return it == digest.end() ? std::string() : it->second;
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

std::string response(Hash hash,
                     const Parameters& digest,
                     const std::string& password,
                     const std::string& method,
                     const std::string& body) {
    const auto of = [&](const char* name) { return value_of(digest, name); };
    auto a2 = method + ":" + of("uri");
    if (of("qop") == "auth-int") {
        a2 += ":" + hex_hash(hash, body);
    }
    return hex_hash(hash,
                    hex_hash(hash, of("username") + ":" + of("realm") + ":" + password) + ":" +
                        of("nonce") + ":" + of("nc") + ":" + of("cnonce") + ":" + of("qop") + ":" +
                        hex_hash(hash, a2));
}

std::string authentication_info(Hash hash,
                                const Parameters& digest,
                                const std::string& password,
                                const std::string& response_body) {
    return "qop=" + value_of(digest, "qop") + ", rspauth=\"" +
           response(hash, digest, password, "", response_body) +
           "\", cnonce=" + quoted(value_of(digest, "cnonce")) + ", nc=" + value_of(digest, "nc");
}

bool same(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

} // namespace sbi_core::http_digest
