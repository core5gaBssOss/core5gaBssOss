#include "sms_subscription.hpp"

#include <algorithm>

namespace smsf {

using nlohmann::json;

namespace {

std::optional<bool> flag(const json& data, const char* key) {
    const auto it = data.find(key);
    if (it == data.end() || !it->is_boolean()) {
        return std::nullopt;
    }
    return it->get<bool>();
}

std::vector<std::string> minus(const std::vector<std::string>& a,
                               const std::vector<std::string>& b) {
    std::vector<std::string> out;
    std::copy_if(a.begin(), a.end(), std::back_inserter(out), [&](const std::string& v) {
        return std::find(b.begin(), b.end(), v) == b.end();
    });
    return out;
}

} // namespace

std::vector<std::string> access_types(const json& ue_sms_context) {
    std::vector<std::string> out;
    for (const char* key : {"accessType", "additionalAccessType"}) {
        const auto it = ue_sms_context.find(key);
        if (it == ue_sms_context.end() || !it->is_string()) {
            continue;
        }
        auto value = it->get<std::string>();
        if (std::find(out.begin(), out.end(), value) == out.end()) {
            out.push_back(std::move(value));
        }
    }
    return out;
}

AccessPlan plan_access(const std::optional<json>& current, const json& requested) {
    const auto before = current ? access_types(*current) : std::vector<std::string>{};
    const auto after = access_types(requested);
    return {.to_register = minus(after, before), .to_deregister = minus(before, after)};
}

SmsAuthorization authorize_sms(const json& data) {
    SmsAuthorization out;
    if (!data.is_object()) {
        return out;
    }
    out.mt_allowed = flag(data, "mtSmsSubscribed").value_or(true) &&
                     !flag(data, "mtSmsBarringAll").value_or(false);
    if (!flag(data, "moSmsSubscribed").value_or(true)) {
        out.mo_refusal_rp_cause = 50;
    } else if (flag(data, "moSmsBarringAll").value_or(false)) {
        out.mo_refusal_rp_cause = 8;
    }
    return out;
}

} // namespace smsf
