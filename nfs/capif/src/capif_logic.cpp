#include "capif_logic.hpp"

#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>

namespace capif {

namespace {

// The value of one hex character, or -1.
int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    const char l = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (l >= 'a' && l <= 'f') {
        return l - 'a' + 10;
    }
    return -1;
}

} // namespace

bool has_feature(const std::string& supported_features, unsigned n) {
    if (n == 0) {
        return false;
    }
    // TS 29.571 SupportedFeatures: the last character holds features 1-4, the one before 5-8, ...
    const std::size_t from_end = (n - 1) / 4;
    if (from_end >= supported_features.size()) {
        return false;
    }
    const int v = hex_value(supported_features[supported_features.size() - 1 - from_end]);
    return v >= 0 && ((v >> ((n - 1) % 4)) & 1) == 1;
}

std::string negotiate_features(const std::optional<std::string>& requested,
                               unsigned long supported) {
    unsigned long common = 0;
    if (requested.has_value()) {
        for (char c : *requested) {
            if (hex_value(c) < 0) {
                return "0";
            }
        }
        for (unsigned n = 1; n <= 8 * sizeof(unsigned long); ++n) {
            if (((supported >> (n - 1)) & 1UL) == 1UL && has_feature(*requested, n)) {
                common |= 1UL << (n - 1);
            }
        }
    }
    static constexpr std::array<char, 16> kDigits{
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    if (common == 0) {
        return "0";
    }
    std::string out;
    while (common != 0) {
        out.insert(out.begin(), kDigits[common & 0xFUL]);
        common >>= 4;
    }
    return out;
}

std::vector<sbi_gen::OnboardingCriteria>
unmet_criteria(const std::vector<sbi_gen::OnboardingCriteria>& criteria,
               const std::set<std::string>& supported) {
    std::vector<sbi_gen::OnboardingCriteria> unmet;
    for (const auto& c : criteria) {
        for (const auto& m : c.secMethods) {
            if (!supported.contains(m.value)) {
                unmet.push_back(c);
                break;
            }
        }
    }
    return unmet;
}

bool constant_time_equal(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

bool supports_all(const std::string& offered, const std::string& required) {
    for (unsigned n = 1; n <= 4 * required.size(); ++n) {
        if (has_feature(required, n) && !has_feature(offered, n)) {
            return false;
        }
    }
    return true;
}

namespace {

template <typename Pred> bool any_profile(const sbi_gen::ServiceAPIDescription& api, Pred&& pred) {
    if (!api.aefProfiles) {
        return false;
    }
    return std::ranges::any_of(*api.aefProfiles, pred);
}

bool has_comm_type(const sbi_gen::AefProfile& p, const std::string& comm) {
    const auto ops_match =
        [&comm](const std::optional<std::vector<sbi_gen::CustomOperation>>& ops) {
            return ops && std::ranges::any_of(*ops, [&comm](const sbi_gen::CustomOperation& o) {
                       return o.commType.value == comm;
                   });
        };
    return std::ranges::any_of(p.versions, [&](const sbi_gen::Version& v) {
        if (ops_match(v.custOperations)) {
            return true;
        }
        return v.resources && std::ranges::any_of(*v.resources, [&](const sbi_gen::Resource& r) {
                   return r.commType.value == comm || ops_match(r.custOperations);
               });
    });
}

} // namespace

bool matches(const sbi_gen::ServiceAPIDescription& api, const DiscoverQuery& q) {
    if (!q.api_ids.empty() &&
        (!api.apiId || std::ranges::find(q.api_ids, *api.apiId) == q.api_ids.end())) {
        return false;
    }
    if (q.api_name && api.apiName != *q.api_name) {
        return false;
    }
    if (q.api_cat && api.serviceAPICategory != q.api_cat) {
        return false;
    }
    if (q.api_supported_features &&
        !supports_all(api.apiSuppFeats.value_or(""), *q.api_supported_features)) {
        return false;
    }
    if (q.aef_id &&
        !any_profile(api, [&](const sbi_gen::AefProfile& p) { return p.aefId == *q.aef_id; })) {
        return false;
    }
    if (q.api_version && !any_profile(api, [&](const sbi_gen::AefProfile& p) {
            return std::ranges::any_of(p.versions, [&](const sbi_gen::Version& v) {
                return v.apiVersion == *q.api_version;
            });
        })) {
        return false;
    }
    if (q.protocol && !any_profile(api, [&](const sbi_gen::AefProfile& p) {
            return p.protocol && p.protocol->value == *q.protocol;
        })) {
        return false;
    }
    if (q.data_format && !any_profile(api, [&](const sbi_gen::AefProfile& p) {
            return p.dataFormat && p.dataFormat->value == *q.data_format;
        })) {
        return false;
    }
    if (q.comm_type && !any_profile(api, [&](const sbi_gen::AefProfile& p) {
            return has_comm_type(p, *q.comm_type);
        })) {
        return false;
    }
    return true;
}

sbi_gen::ServiceAPIDescription for_invoker(sbi_gen::ServiceAPIDescription api) {
    api.shareableInfo = std::nullopt;
    return api;
}

AllowedApis allowed_apis(const std::vector<sbi_gen::ServiceAPIDescription>& requested,
                         const std::vector<sbi_gen::ServiceAPIDescription>& published) {
    AllowedApis out;
    std::set<std::string> added;
    for (const auto& r : requested) {
        bool found = false;
        for (const auto& p : published) {
            const bool hit = r.apiId ? p.apiId == r.apiId : p.apiName == r.apiName;
            if (hit) {
                found = true;
                if (p.apiId && added.insert(*p.apiId).second) {
                    out.allowed.push_back(for_invoker(p));
                }
            }
        }
        if (!found) {
            out.unmatched.push_back(r.apiName);
        }
    }
    return out;
}

} // namespace capif
