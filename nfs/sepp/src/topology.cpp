#include "topology.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <memory>
#include <stdexcept>

#include "n32.hpp"

namespace sepp {
namespace {

using json = nlohmann::json;
constexpr std::string_view kHidden = "hidden.";
constexpr std::size_t kTag = 16;
constexpr std::size_t kLongest =
    100; // octets of an address: a host name has at most 253 characters
constexpr std::string_view kAlphabet = "abcdefghijklmnopqrstuvwxyz234567"; // RFC 4648 base32

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}

std::string base32(std::string_view bytes) {
    std::string out;
    unsigned buffer = 0;
    int bits = 0;
    for (const unsigned char c : bytes) {
        buffer = (buffer << 8U) | c;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            out += kAlphabet[(buffer >> static_cast<unsigned>(bits)) & 31U];
        }
        buffer &= (1U << static_cast<unsigned>(bits)) - 1U;
    }
    if (bits > 0) {
        out += kAlphabet[(buffer << static_cast<unsigned>(5 - bits)) & 31U];
    }
    return out;
}

std::optional<std::string> from_base32(std::string_view text) {
    std::string out;
    unsigned buffer = 0;
    int bits = 0;
    for (const char c : text) {
        const auto value = kAlphabet.find(c);
        if (value == std::string_view::npos) {
            return std::nullopt;
        }
        buffer = (buffer << 5U) | static_cast<unsigned>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((buffer >> static_cast<unsigned>(bits)) & 255U);
        }
        buffer &= (1U << static_cast<unsigned>(bits)) - 1U;
    }
    return buffer == 0 ? std::optional{out} : std::nullopt;
}

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using Cipher = std::unique_ptr<EVP_CIPHER, decltype(&EVP_CIPHER_free)>;

const unsigned char* octets(std::string_view s) {
    return reinterpret_cast<const unsigned char*>(s.data()); // NOLINT
}
unsigned char* octets(std::string& s) {
    return reinterpret_cast<unsigned char*>(s.data()); // NOLINT
}

Cipher siv() {
    return {EVP_CIPHER_fetch(nullptr, "AES-256-SIV", nullptr), EVP_CIPHER_free};
}

bool is_json(std::string_view content_type) {
    const auto type = lower(content_type.substr(0, content_type.find(';')));
    return type.contains("json");
}

// Gives `change` the JSON of the body: all of it, or each JSON part of a multipart/related one
// (TS 29.500 6.1.2.4). `change` answers the new text, or nothing.
std::string with_json(const std::string& body,
                      std::string_view content_type,
                      const std::function<std::optional<std::string>(const std::string&)>& change) {
    if (body.empty()) {
        return body;
    }
    if (is_json(content_type)) {
        return change(body).value_or(body);
    }
    const auto type = lower(content_type);
    auto at = type.find("boundary=");
    if (!type.starts_with("multipart/") || at == std::string::npos) {
        return body;
    }
    at += std::string_view("boundary=").size();
    std::string boundary(content_type.substr(at, content_type.find(';', at) - at));
    std::erase(boundary, '"');
    const std::string line = "\r\n--" + boundary;
    std::string out;
    std::size_t done = 0;
    while (true) {
        const auto head_end = body.find("\r\n\r\n", done);
        if (head_end == std::string::npos) {
            break;
        }
        const auto part_end = body.find(line, head_end + 2);
        if (part_end == std::string::npos) {
            break;
        }
        const auto head = lower(std::string_view(body).substr(done, head_end - done));
        const auto field = head.find("content-type:");
        const auto start = std::min(head_end + 4, part_end);
        out.append(body, done, start - done);
        const std::string part = body.substr(start, part_end - start);
        const bool json_part =
            field != std::string::npos &&
            head.substr(field, head.find("\r\n", field) - field).find("json") != std::string::npos;
        out += json_part ? change(part).value_or(part) : part;
        done = part_end;
        if (body.compare(part_end + line.size(), 2, "--") == 0) {
            break;
        }
        // Past the boundary, to the headers of the next part.
        out.append(body, done, line.size());
        done += line.size();
    }
    out.append(body, done, std::string::npos);
    return out;
}

// The authority of an http(s) URI: [begin, end) in `value`.
std::optional<std::pair<std::size_t, std::size_t>> authority_of(const std::string& value) {
    const auto start = lower(std::string_view(value).substr(0, 8));
    const std::size_t begin = start.starts_with("https://")  ? 8
                              : start.starts_with("http://") ? 7
                                                             : 0;
    if (begin == 0) {
        return std::nullopt;
    }
    return std::pair{begin, std::min(value.find_first_of("/?#", begin), value.size())};
}

bool each_string(json& value, const std::function<std::string(const std::string&)>& change) {
    bool changed = false;
    if (value.is_string()) {
        const auto& old = value.get_ref<const std::string&>();
        auto now = change(old);
        if (now != old) {
            value = std::move(now);
            changed = true;
        }
    } else if (value.is_structured()) {
        for (auto& child : value) {
            changed = each_string(child, change) || changed;
        }
    }
    return changed;
}

bool has_key(const json& value, const std::string& key) {
    if (value.is_object() && value.contains(key)) {
        return true;
    }
    return value.is_structured() &&
           std::ranges::any_of(value, [&](const json& child) { return has_key(child, key); });
}

} // namespace

TopologyHider::TopologyHider(std::string key,
                             std::string own_domain,
                             std::string own_fqdn,
                             std::vector<std::string> internal_domains)
    : key_(std::move(key)), own_domain_(std::move(own_domain)), own_fqdn_(std::move(own_fqdn)),
      internal_domains_(std::move(internal_domains)) {
    if (key_.size() != 64) {
        throw std::invalid_argument("the topology key needs 64 octets");
    }
    if (!siv()) {
        throw std::runtime_error("this OpenSSL has no AES-256-SIV");
    }
}

bool TopologyHider::internal(std::string_view authority) const {
    const auto host = host_of(authority);
    if (host.empty() || host == own_fqdn_ || host.ends_with("." + own_fqdn_)) {
        return false; // a telescopic name of this SEPP is made for others too
    }
    if (host.ends_with("." + std::string(kHidden) + own_domain_)) {
        return false;
    }
    const auto within = [&](const std::string& domain) {
        return host == domain || host.ends_with("." + domain);
    };
    const bool address = host.front() == '[' || host.contains(':') ||
                         host.find_first_not_of("0123456789.") == std::string::npos;
    return address || !host.contains('.') || within(own_domain_) ||
           std::ranges::any_of(internal_domains_, within);
}

std::string TopologyHider::hide(std::string_view authority, bool https) const {
    const std::string end = std::string(kHidden) + own_domain_;
    if (authority.size() > kLongest) {
        return "too-long." + end; // leads nowhere, and shows nothing
    }
    const std::string plain = (https ? "s" : "p") + lower(authority);
    const auto cipher = siv();
    const CipherContext context{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    std::string out(kTag + plain.size(), '\0');
    int size = 0;
    if (!context ||
        EVP_EncryptInit_ex2(context.get(), cipher.get(), octets(key_), nullptr, nullptr) != 1 ||
        EVP_EncryptUpdate(context.get(),
                          octets(out) + kTag,
                          &size,
                          octets(plain),
                          static_cast<int>(plain.size())) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_GET_TAG, kTag, octets(out)) != 1) {
        throw std::runtime_error("an address could not be hidden");
    }
    const auto text = base32(out);
    std::string name;
    for (std::size_t i = 0; i < text.size(); i += 63) { // a label has at most 63 characters
        name += text.substr(i, 63) + ".";
    }
    return name + end;
}

std::optional<std::string> TopologyHider::reveal(std::string_view authority) const {
    const auto host = host_of(authority);
    const std::string end = "." + std::string(kHidden) + own_domain_;
    if (!host.ends_with(end)) {
        return std::nullopt;
    }
    std::string text = host.substr(0, host.size() - end.size());
    std::erase(text, '.');
    auto bytes = from_base32(text);
    if (!bytes || bytes->size() <= kTag + 1) {
        return std::nullopt;
    }
    std::string tag = bytes->substr(0, kTag);
    const std::string body = bytes->substr(kTag);
    const auto cipher = siv();
    const CipherContext context{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    std::string plain(body.size(), '\0');
    int size = 0;
    if (!context ||
        EVP_DecryptInit_ex2(context.get(), cipher.get(), octets(key_), nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_SET_TAG, kTag, octets(tag)) != 1 ||
        EVP_DecryptUpdate(
            context.get(), octets(plain), &size, octets(body), static_cast<int>(body.size())) !=
            1 ||
        EVP_DecryptFinal_ex(context.get(), octets(plain), &size) != 1) {
        return std::nullopt; // not made by a SEPP of this PLMN
    }
    return (plain.front() == 's' ? "https://" : "http://") + plain.substr(1);
}

std::string TopologyHider::hide_uri(const std::string& value) const {
    const auto at = authority_of(value);
    if (!at) {
        return value;
    }
    const auto authority = value.substr(at->first, at->second - at->first);
    if (!internal(authority)) {
        return value;
    }
    return "https://" + hide(authority, at->first == 8) + value.substr(at->second);
}

std::string TopologyHider::reveal_uri(const std::string& value) const {
    const auto at = authority_of(value);
    if (!at) {
        return value;
    }
    const auto root = reveal(value.substr(at->first, at->second - at->first));
    return root ? *root + value.substr(at->second) : value;
}

bool TopologyHider::hide_json(json& value, const std::string& host) const {
    bool changed = false;
    std::string own = host;
    if (value.is_object() &&
        (value.contains("nfInstanceId") || value.contains("serviceInstanceId"))) {
        // The address that others reach it at: interPlmnFqdn is made for that (TS 29.510).
        const auto text = [&](const json& from, const char* key) {
            const auto it = from.find(key);
            return it != from.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };
        const auto first = [&](const char* key) {
            const auto it = value.find(key);
            return it != value.end() && it->is_array() && !it->empty() ? it->front() : json{};
        };
        const auto ipv6 = [](const std::string& a) { return a.empty() ? a : "[" + a + "]"; };
        std::string port;
        std::string address = text(value, "fqdn");
        if (const auto point = first("ipEndPoints"); point.is_object()) {
            if (const auto p = point.find("port"); p != point.end() && p->is_number_unsigned()) {
                port = ":" + std::to_string(p->get<unsigned>());
            }
            for (const auto& a : {text(point, "ipv4Address"), ipv6(text(point, "ipv6Address"))}) {
                address = address.empty() ? a : address;
            }
        }
        if (const auto a = first("ipv4Addresses"); address.empty() && a.is_string()) {
            address = a.get<std::string>();
        }
        if (const auto a = first("ipv6Addresses"); address.empty() && a.is_string()) {
            address = ipv6(a.get<std::string>());
        }
        own = address.empty() ? host : address;
        const bool names = !address.empty() || !port.empty();
        for (const char* key : {"ipv4Addresses", "ipv6Addresses", "ipEndPoints"}) {
            changed = value.erase(key) > 0 || changed;
        }
        if (names && !own.empty() && internal(own)) {
            value["fqdn"] = hide(own + port);
            changed = true;
        }
    }
    if (value.is_string()) {
        const auto& old = value.get_ref<const std::string&>();
        if (auto now = hide_uri(old); now != old) {
            value = std::move(now);
            changed = true;
        }
    } else if (value.is_structured()) {
        for (auto& child : value) {
            changed = hide_json(child, own) || changed;
        }
    }
    return changed;
}

std::string TopologyHider::hide_body(const std::string& body, std::string_view content_type) const {
    return with_json(
        body, content_type, [&](const std::string& text) -> std::optional<std::string> {
            auto value = json::parse(text, nullptr, false);
            return !value.is_discarded() && hide_json(value, "") ? std::optional{value.dump()}
                                                                 : std::nullopt;
        });
}

std::string TopologyHider::reveal_body(const std::string& body,
                                       std::string_view content_type) const {
    if (!body.contains(kHidden)) {
        return body;
    }
    return with_json(
        body, content_type, [&](const std::string& text) -> std::optional<std::string> {
            auto value = json::parse(text, nullptr, false);
            const bool changed =
                !value.is_discarded() &&
                each_string(value, [&](const std::string& s) { return reveal_uri(s); });
            return changed ? std::optional{value.dump()} : std::nullopt;
        });
}

bool has_enc_block_index(const std::string& body, std::string_view content_type) {
    bool found = false;
    with_json(body, content_type, [&](const std::string& text) -> std::optional<std::string> {
        const auto value = json::parse(text, nullptr, false); // "\u0065nc..." is the same key
        found = found || (!value.is_discarded() && has_key(value, "encBlockIndex"));
        return std::nullopt;
    });
    return found;
}

std::string api_name(std::string_view path) {
    const auto begin = path.find_first_not_of('/');
    if (begin == std::string_view::npos) {
        return "";
    }
    return std::string(path.substr(begin, path.find_first_of("/?", begin) - begin));
}

bool is_service_name(std::string_view api) {
    return api == "oauth2" ||
           (api.starts_with('n') && api.contains('-') && !api.ends_with("-callback"));
}

bool RateLimiter::allow(const std::string& partner, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    if (per_second_ <= 0) {
        return true;
    }
    const double most = std::max(per_second_, 1.0);
    auto& bucket = buckets_.try_emplace(partner, Bucket{most, now}).first->second;
    const std::chrono::duration<double> passed = now - bucket.at;
    bucket.tokens = std::min(most, bucket.tokens + std::max(passed.count(), 0.0) * per_second_);
    bucket.at = now;
    if (bucket.tokens < 1) {
        return false;
    }
    bucket.tokens -= 1;
    return true;
}

void RateLimiter::set(double per_second) {
    const std::lock_guard lock(mutex_);
    per_second_ = per_second;
    buckets_.clear();
}

} // namespace sepp
