#include "sbi_core/indirect.hpp"

#include "sbi_core/api_catalog.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <strings.h>
#include <utility>

namespace sbi_core::http2::indirect {

namespace {

bool has_header(const ClientRequest& request, const char* name) {
    return std::ranges::any_of(
        request.headers, [name](const auto& h) { return strcasecmp(h.first.c_str(), name) == 0; });
}

} // namespace

namespace {
std::shared_ptr<const Settings> with_scp(std::string api_root) {
    while (api_root.ends_with('/')) {
        api_root.pop_back();
    }
    const char* nf_type = std::getenv("SBI_USER_AGENT");
    return std::make_shared<const Settings>(Settings{.scp_api_root = std::move(api_root),
                                                     .nf_type = nf_type == nullptr ? "" : nf_type});
}

std::atomic<std::shared_ptr<const Settings>>& current_settings() {
    static std::atomic<std::shared_ptr<const Settings>> settings{[] {
        const char* scp = std::getenv("SBI_SCP_API_ROOT");
        return with_scp(scp == nullptr ? "" : scp);
    }()};
    return settings;
}
} // namespace

std::shared_ptr<const Settings> settings() {
    return current_settings().load();
}

void use_scp(std::string api_root) {
    current_settings().store(with_scp(std::move(api_root)));
}

std::optional<ClientRequest> through_scp(const ClientRequest& request, const Settings& settings) {
    const auto scheme_end = request.url.find("://");
    if (settings.scp_api_root.empty() || scheme_end == std::string::npos ||
        !request.resolve.empty() || !request.tls_exports.empty() ||
        has_header(request, headers::kTargetApiRoot)) {
        return std::nullopt;
    }
    const auto authority_end = request.url.find('/', scheme_end + 3);
    if (authority_end == std::string::npos) {
        return std::nullopt;
    }
    // The apiRoot ends before the API's name; a callback URI has no such name, and what follows
    // its authority goes to the SCP as it is (6.10.2.4, example 2).
    std::size_t root_end = authority_end;
    const bool callback = has_header(request, headers::kCallback);
    std::string api;
    std::optional<api_catalog::ApiInfo> info;
    if (!callback) {
        // The apiRoot may have a prefix (TS 29.501 4.4.1): the first part that is an API's name.
        const auto path_end = std::min(request.url.find('?'), request.url.size());
        while (root_end < path_end) {
            const auto next = std::min(request.url.find('/', root_end + 1), path_end);
            api = request.url.substr(root_end + 1, next - root_end - 1);
            info = api_catalog::find(api);
            if (info) {
                break;
            }
            root_end = next;
        }
        if (!info || info->scope.empty() || info->nf_type.empty() || info->nf_type == "NRF") {
            return std::nullopt;
        }
    }
    const auto target = request.url.substr(0, root_end);
    ClientRequest out = request;
    if (target != settings.scp_api_root) {
        out.url = settings.scp_api_root + request.url.substr(root_end);
        out.headers.emplace(headers::kTargetApiRoot, target);
        return out;
    }
    if (callback || info->nf_type == "SCP") {
        return std::nullopt; // the SCP itself is the one to be told or asked
    }
    out.headers.emplace("3gpp-Sbi-Discovery-target-nf-type", std::string(info->nf_type));
    out.headers.emplace("3gpp-Sbi-Discovery-service-names", api);
    if (!settings.nf_type.empty()) {
        out.headers.emplace("3gpp-Sbi-Discovery-requester-nf-type", settings.nf_type);
    }
    out.headers.emplace(headers::kAccessScope, std::string(info->scope));
    return out;
}

} // namespace sbi_core::http2::indirect
