#include "uav_auth.hpp"

#include <algorithm>
#include <cctype>

namespace nef::uav {

using nlohmann::json;

tl::expected<Message, std::string> decode(const std::string& content_type,
                                          const std::string& body) {
    Message m;
    if (sbi_core::multipart::is_multipart_related(content_type)) {
        auto parts = sbi_core::multipart::parse(content_type, body);
        if (!parts.has_value() || parts->empty()) {
            return tl::unexpected(std::string("malformed multipart/related body"));
        }
        m.root = json::parse((*parts)[0].body, nullptr, false);
        for (std::size_t i = 1; i < parts->size(); ++i) {
            if (!(*parts)[i].content_id.has_value()) {
                return tl::unexpected(std::string("a binary part has no Content-Id"));
            }
            m.binary_parts.push_back((*parts)[i]);
        }
    } else {
        m.root = json::parse(body, nullptr, false);
    }
    if (!m.root.is_object()) {
        return tl::unexpected(std::string("the JSON body is not an object"));
    }
    // Every referenced payload must be present (RefToBinaryData.contentId).
    for (const auto& id : referenced_content_ids(m.root)) {
        const bool present =
            std::any_of(m.binary_parts.begin(), m.binary_parts.end(), [&id](const auto& p) {
                return p.content_id.has_value() && *p.content_id == id;
            });
        if (!present) {
            return tl::unexpected("authMsgPayload references a missing part: " + id);
        }
    }
    return m;
}

Encoded encode(const Message& message) {
    if (message.binary_parts.empty()) {
        return Encoded{"application/json", message.root.dump()};
    }
    std::vector<sbi_core::multipart::Part> parts;
    sbi_core::multipart::Part root;
    root.content_type = "application/json";
    root.body = message.root.dump();
    parts.push_back(std::move(root));
    parts.insert(parts.end(), message.binary_parts.begin(), message.binary_parts.end());
    auto e = sbi_core::multipart::encode(parts);
    return Encoded{std::move(e.content_type_header), std::move(e.body)};
}

std::optional<std::string> resolve_uss(const UssRouting& routing,
                                       const std::optional<std::string>& auth_server_address,
                                       const std::optional<std::string>& ongoing_uss) {
    if (auth_server_address.has_value() && !auth_server_address->empty()) {
        if (auto it = routing.base_url_by_fqdn.find(*auth_server_address);
            it != routing.base_url_by_fqdn.end()) {
            return it->second;
        }
        return std::nullopt; // a USS was named and is not known: never silently another one
    }
    if (ongoing_uss.has_value()) {
        return ongoing_uss;
    }
    if (!routing.default_base_url.empty()) {
        return routing.default_base_url;
    }
    return std::nullopt;
}

bool is_uss(const UssRouting& routing,
            const std::string& uss_base_url,
            const std::vector<std::string>& certificate_names) {
    std::string name;
    if (const auto it = routing.certificate_name_by_base_url.find(uss_base_url);
        it != routing.certificate_name_by_base_url.end()) {
        name = it->second;
    } else {
        const auto scheme = uss_base_url.find("://");
        const auto begin = scheme == std::string::npos ? 0 : scheme + 3;
        name = uss_base_url.substr(begin, uss_base_url.find_first_of(":/", begin) - begin);
    }
    const auto lower = [](std::string text) {
        std::ranges::transform(
            text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    name = lower(name);
    if (name.empty() || name == "localhost") {
        return false;
    }
    return std::ranges::any_of(certificate_names,
                               [&](const auto& one) { return lower(one) == name; });
}

namespace {
std::string key_of(const std::string& gpsi,
                   const std::string& service_level_id,
                   const std::optional<std::string>& consumer_notify_uri) {
    return gpsi + '\n' + service_level_id + '\n' + consumer_notify_uri.value_or("");
}
std::string key_of(const Context& ctx) {
    return key_of(ctx.gpsi, ctx.service_level_id, ctx.consumer_notify_uri);
}
} // namespace

std::optional<Context>
ContextStore::find(const std::string& gpsi,
                   const std::string& service_level_id,
                   const std::optional<std::string>& consumer_notify_uri) const {
    const std::lock_guard lock(mutex_);
    if (auto it = by_key_.find(key_of(gpsi, service_level_id, consumer_notify_uri));
        it != by_key_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<Context> ContextStore::find_any(const std::string& gpsi,
                                              const std::string& service_level_id) const {
    const std::lock_guard lock(mutex_);
    const auto prefix = key_of(gpsi, service_level_id, std::nullopt);
    std::optional<Context> found;
    for (auto it = by_key_.lower_bound(prefix);
         it != by_key_.end() && it->first.starts_with(prefix);
         ++it) {
        if (it->second.authorized) {
            return it->second;
        }
        found = it->second;
    }
    return found;
}

std::optional<Context> ContextStore::find_by_corr(const std::string& notify_corr_id) const {
    const std::lock_guard lock(mutex_);
    for (const auto& [key, ctx] : by_key_) {
        if (ctx.notify_corr_id == notify_corr_id) {
            return ctx;
        }
    }
    return std::nullopt;
}

bool ContextStore::put(const Context& ctx) {
    const std::lock_guard lock(mutex_);
    const auto key = key_of(ctx);
    if (!by_key_.contains(key) && by_key_.size() >= max_entries_) {
        return false;
    }
    by_key_[key] = ctx;
    return true;
}

void ContextStore::erase(const Context& ctx) {
    const std::lock_guard lock(mutex_);
    by_key_.erase(key_of(ctx));
}

std::size_t ContextStore::size() const {
    const std::lock_guard lock(mutex_);
    return by_key_.size();
}

namespace {

// TS 29.256 table 5.2.6.2.4 has the octet of TS 24.501 9.11.2.15 (as Bytes), TS 29.255 a name.
constexpr const char* kUuaaOctet = "AQ==";   // 1
constexpr const char* kC2AuthOctet = "Ag=="; // 2

std::vector<sbi_gen::AuthContainer_Naf_Authentication>
to_naf(const std::vector<sbi_gen::AuthContainer_Nnef_Authentication>& in) {
    std::vector<sbi_gen::AuthContainer_Naf_Authentication> out;
    for (const auto& c : in) {
        sbi_gen::AuthContainer_Naf_Authentication o;
        if (c.authMsgType == kUuaaOctet) {
            o.authMsgType = sbi_gen::AuthMsgType{sbi_gen::AuthMsgType::UUAA};
        } else if (c.authMsgType == kC2AuthOctet) {
            o.authMsgType = sbi_gen::AuthMsgType{sbi_gen::AuthMsgType::C2AUTH};
        }
        o.authMsgPayload = c.authMsgPayload;
        if (c.authResult.has_value()) {
            o.authResult = sbi_gen::AuthResult_Naf_Authentication{c.authResult->value};
        }
        out.push_back(std::move(o));
    }
    return out;
}

std::vector<sbi_gen::AuthContainer_Nnef_Authentication>
to_nnef(const std::vector<sbi_gen::AuthContainer_Naf_Authentication>& in) {
    std::vector<sbi_gen::AuthContainer_Nnef_Authentication> out;
    for (const auto& c : in) {
        sbi_gen::AuthContainer_Nnef_Authentication o;
        if (c.authMsgType.has_value()) {
            if (c.authMsgType->value == sbi_gen::AuthMsgType::UUAA) {
                o.authMsgType = kUuaaOctet;
            } else if (c.authMsgType->value == sbi_gen::AuthMsgType::C2AUTH) {
                o.authMsgType = kC2AuthOctet;
            }
        }
        o.authMsgPayload = c.authMsgPayload;
        if (c.authResult.has_value()) {
            o.authResult = sbi_gen::AuthResult_Nnef_Authentication{c.authResult->value};
        }
        out.push_back(std::move(o));
    }
    return out;
}

} // namespace

sbi_gen::UAVAuthInfo_Naf_Authentication
to_uss_request(const sbi_gen::UAVAuthInfo_Nnef_Authentication& in,
               const std::string& notify_uri,
               const std::string& notify_corr_id) {
    sbi_gen::UAVAuthInfo_Naf_Authentication out;
    out.gpsi = in.gpsi;
    out.serviceLevelId = in.serviceLevelId;
    out.notifyUri = notify_uri;
    out.notifyCorrId = notify_corr_id;
    out.ipAddr = in.ipAddr;
    out.pei = in.pei;
    if (in.authContainer.has_value()) {
        out.authContainer = to_naf(*in.authContainer);
    }
    return out;
}

std::optional<std::string> final_auth_result(const sbi_gen::UAVAuthResponse_Naf_Authentication& r) {
    std::optional<std::string> result;
    if (r.authContainer.has_value()) {
        for (const auto& c : *r.authContainer) {
            const bool for_c2 =
                c.authMsgType.has_value() && c.authMsgType->value == sbi_gen::AuthMsgType::C2AUTH;
            if (c.authResult.has_value() && (!for_c2 || !result.has_value())) {
                result = c.authResult->value;
            }
        }
    }
    if (!result.has_value() && r.authResult.has_value() && r.authResult->is_string()) {
        result = r.authResult->get<std::string>();
    }
    return result;
}

bool only_c2(const sbi_gen::UAVAuthInfo_Nnef_Authentication& in) {
    return in.authContainer.has_value() && !in.authContainer->empty() &&
           std::ranges::all_of(*in.authContainer,
                               [](const auto& c) { return c.authMsgType == kC2AuthOctet; });
}

sbi_gen::UAVAuthResponse_Nnef_Authentication
to_consumer_response(const sbi_gen::UAVAuthResponse_Naf_Authentication& in,
                     const std::string& gpsi,
                     const std::string& service_level_id,
                     const std::optional<std::string>& notify_corr_id) {
    sbi_gen::UAVAuthResponse_Nnef_Authentication out;
    out.gpsi = in.gpsi.value_or(gpsi);
    out.serviceLevelId = in.serviceLevelId.value_or(service_level_id);
    if (in.authContainer.has_value()) {
        out.authContainer = to_nnef(*in.authContainer);
    }
    out.authResult = in.authResult;
    out.authProfIndex = in.authProfIndex;
    out.notifyCorrId = notify_corr_id;
    return out;
}

std::optional<std::string> to_notif_type(const std::string& notify_type) {
    if (notify_type == sbi_gen::NotifyType::REAUTHENTICATE) {
        return sbi_gen::NotifType::REAUTH;
    }
    if (notify_type == sbi_gen::NotifyType::REAUTHORIZE) {
        return sbi_gen::NotifType::UPDATEAUTH;
    }
    if (notify_type == sbi_gen::NotifyType::REVOKE) {
        return sbi_gen::NotifType::REVOKE;
    }
    return std::nullopt;
}

std::optional<sbi_gen::AuthNotification> to_auth_notification(const sbi_gen::ReauthRevokeNotify& in,
                                                              const std::string& notify_corr_id) {
    auto type = to_notif_type(in.notifyType.value);
    if (!type.has_value()) {
        return std::nullopt;
    }
    sbi_gen::AuthNotification out;
    out.gpsi = in.gpsi;
    out.serviceLevelId = in.serviceLevelId;
    out.notifyCorrId = notify_corr_id;
    out.notifType = sbi_gen::NotifType{*type};
    if (in.authContainer.has_value()) {
        out.authContainer = to_nnef(*in.authContainer);
    }
    return out;
}

std::vector<std::string> referenced_content_ids(const json& root) {
    std::vector<std::string> ids;
    if (!root.is_object() || !root.contains("authContainer") ||
        !root.at("authContainer").is_array()) {
        return ids;
    }
    for (const auto& c : root.at("authContainer")) {
        if (c.is_object() && c.contains("authMsgPayload") && c.at("authMsgPayload").is_object() &&
            c.at("authMsgPayload").contains("contentId") &&
            c.at("authMsgPayload").at("contentId").is_string()) {
            ids.push_back(c.at("authMsgPayload").at("contentId").get<std::string>());
        }
    }
    return ids;
}

} // namespace nef::uav
