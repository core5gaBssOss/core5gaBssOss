#include "content_source.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace mbstf {

bool may_fetch(const ContentRules& rules, const std::string& url) {
    constexpr const char* kScheme = "https://";
    if (!url.starts_with(kScheme) || std::ranges::any_of(url, [](unsigned char c) {
            return c <= ' ' || c == '\\' || c > '~';
        })) {
        return false;
    }
    auto host = url.substr(8, url.find_first_of("/?#", 8) - 8);
    if (host.empty() || host.find('@') != std::string::npos) {
        return false;
    }
    host = host.substr(0, host.starts_with('[') ? host.find(']') + 1 : host.find(':'));
    std::ranges::transform(
        host, host.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::ranges::any_of(rules.hosts, [&host](const std::string& allowed) {
        return allowed == "*" || allowed == host ||
               (allowed.starts_with("*.") && host.size() > allowed.size() - 1 &&
                host.ends_with(allowed.substr(1)));
    });
}

ContentSource::ContentSource(sbi_core::http2::Client& client, ContentRules rules)
    : client_(client), rules_(std::move(rules)) {}

void ContentSource::set(ContentRules rules) {
    const std::lock_guard lock(mutex_);
    rules_ = std::move(rules);
}

std::optional<Fetched> ContentSource::get(const std::string& url) {
    sbi_core::http2::ClientRequest request;
    {
        const std::lock_guard lock(mutex_);
        if (!may_fetch(rules_, url)) {
            spdlog::warn("mbstf: content_hosts does not allow {}", url);
            return std::nullopt;
        }
        request.most_octets = rules_.most_octets;
    }
    request.method = "GET";
    request.url = url;
    auto resp = client_.send(request);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("mbstf: {} was not fetched: {}",
                     url,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    const auto header = [&resp](const char* name) {
        const auto it = resp->headers.find(name);
        return it != resp->headers.end() ? it->second : std::string{};
    };
    return Fetched{.content = {resp->body.begin(), resp->body.end()},
                   .type = header("content-type"),
                   .etag = header("etag")};
}

} // namespace mbstf
