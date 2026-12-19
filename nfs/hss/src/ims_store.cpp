#include "ims_store.hpp"

#include <algorithm>
#include <regex>
#include <utility>

namespace hss {

namespace {

using nlohmann::json;

ImsFailure user_unknown(const std::string& identity) {
    return {ImsError::UserNotFound, "no IMS subscription for " + identity, {}};
}

// {imsUeId} of TS29562_Nhss_imsUECM.yaml: "impu-sip:...", "impu-tel:..." or "impi-...".
std::string strip_prefix(const std::string& identity) {
    return identity.starts_with("impu-") || identity.starts_with("impi-") ? identity.substr(5)
                                                                          : identity;
}

bool is_deregistration(const std::string& type) {
    return type == "TIMEOUT_DEREGISTRATION" || type == "USER_DEREGISTRATION" ||
           type == "ADMINISTRATIVE_DEREGISTRATION";
}

} // namespace

const char* to_string(ImsState s) {
    switch (s) {
        case ImsState::AuthenticationPending:
            return "AUTHENTICATION_PENDING";
        case ImsState::Registered:
            return "REGISTERED";
        case ImsState::RegisteredUnregServices:
            return "REGISTERED_UNREG_SERVICES";
        case ImsState::NotRegistered:
            break;
    }
    return "NOT_REGISTERED";
}

tl::expected<ImsSubscription, std::string> parse_ims_subscription(const json& j) {
    // Impu of TS29562_Nhss_imsUECM.yaml.
    static const std::regex kImpu(
        R"(^(sip:([a-zA-Z0-9_\-.!~*()&=+$,;?/]+)@([A-Za-z0-9]+([-A-Za-z0-9]+)\.)+[a-z]{2,}|tel:\+[0-9]{5,15})$)");
    ImsSubscription s;
    try {
        s.impi = j.at("impi").get<std::string>();
        s.imsi = j.at("imsi").get<std::string>();
        for (const auto& id : j.at("publicIdentities")) {
            ImsPublicIdentity p{id.at("impu").get<std::string>(), id.value("barred", false)};
            if (!std::regex_match(p.impu, kImpu)) {
                return tl::unexpected("impu '" + p.impu + "' is not a SIP or tel URI");
            }
            s.impus.push_back(std::move(p));
        }
        s.allowed_visited_networks = j.value("allowedVisitedNetworks", std::vector<std::string>{});
        s.scscf_selection = j.at("scscfSelectionAssistanceInfo");
        s.profile = j.at("profile");
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("ims subscription: ") + e.what());
    }
    if (s.impi.empty() || s.impus.empty()) {
        return tl::unexpected(std::string("impi and at least one public identity are required"));
    }
    if (!s.scscf_selection.is_object() || !s.profile.is_object()) {
        return tl::unexpected(
            std::string("scscfSelectionAssistanceInfo and profile must be objects"));
    }
    return s;
}

ImsStore::ImsStore(std::vector<ImsSubscription> subscriptions) {
    for (auto& s : subscriptions) {
        for (const auto& p : s.impus) {
            impi_of_impu_.emplace(p.impu, s.impi);
        }
        auto impi = s.impi;
        Entry entry;
        entry.sub = std::move(s);
        by_impi_.emplace(std::move(impi), std::move(entry));
    }
}

const ImsStore::Entry* ImsStore::find(const std::string& identity) const {
    const auto id = strip_prefix(identity);
    if (!identity.starts_with("impi-")) {
        if (const auto it = impi_of_impu_.find(id); it != impi_of_impu_.end()) {
            return &by_impi_.at(it->second);
        }
        if (identity.starts_with("impu-")) {
            return nullptr;
        }
    }
    const auto it = by_impi_.find(id);
    return it == by_impi_.end() ? nullptr : &it->second;
}

ImsStore::Entry* ImsStore::find(const std::string& identity) {
    return const_cast<Entry*>(std::as_const(*this).find(identity));
}

tl::expected<ImsAuthorization, ImsFailure>
ImsStore::authorize(const std::string& impu,
                    const std::optional<std::string>& impi,
                    const std::string& authorization_type,
                    const std::optional<std::string>& visited_network,
                    bool emergency) const {
    const std::scoped_lock lock(mutex_);
    const auto owner = impi_of_impu_.find(impu);
    if (owner == impi_of_impu_.end()) {
        return tl::unexpected(user_unknown(impu));
    }
    const auto& e = by_impi_.at(owner->second);
    if (impi && *impi != e.sub.impi) {
        return tl::unexpected(
            ImsFailure{ImsError::IdentitiesDoNotMatch, impu + " does not belong to " + *impi, {}});
    }
    const bool has_server = !e.scscf_name.empty();
    if (authorization_type == "DEREGISTRATION") {
        if (!has_server) {
            return tl::unexpected(
                ImsFailure{ImsError::NotAuthorized, impu + " has no S-CSCF to leave", {}});
        }
        return ImsAuthorization{true, e.scscf_name, nullptr};
    }
    // An emergency registration is served whatever the subscription says about roaming and barring.
    if (!emergency) {
        const auto p = std::ranges::find(e.sub.impus, impu, &ImsPublicIdentity::impu);
        if (p->barred) {
            return tl::unexpected(ImsFailure{ImsError::NotAuthorized, impu + " is barred", {}});
        }
        if (visited_network &&
            std::ranges::find(e.sub.allowed_visited_networks, *visited_network) ==
                e.sub.allowed_visited_networks.end()) {
            return tl::unexpected(
                ImsFailure{ImsError::NotAuthorized,
                           "registration from " + *visited_network + " is not allowed for " + impu,
                           {}});
        }
    }
    if (has_server) {
        return ImsAuthorization{true, e.scscf_name, nullptr};
    }
    return ImsAuthorization{false, {}, e.sub.scscf_selection};
}

tl::expected<ImsRegistrationOutcome, ImsFailure>
ImsStore::put_registration(const std::string& identity, const json& registration) {
    const auto type = registration.at("imsRegistrationType").get<std::string>();
    const auto server = registration.at("cscfServerName").get<std::string>();
    const std::scoped_lock lock(mutex_);
    auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    if (registration.contains("impi") && registration.at("impi") != e->sub.impi) {
        return tl::unexpected(ImsFailure{
            ImsError::IdentitiesDoNotMatch, identity + " does not belong to the impi given", {}});
    }
    const bool other_server = !e->scscf_name.empty() && e->scscf_name != server;
    const auto taken = [&] {
        return tl::unexpected(ImsFailure{ImsError::IdentityAlreadyRegistered,
                                         identity + " is served by another S-CSCF",
                                         e->scscf_name});
    };

    if (is_deregistration(type) || type == "AUTHENTICATION_FAILURE" ||
        type == "AUTHENTICATION_TIMEOUT") {
        if (other_server) {
            return taken();
        }
        // A failed authentication ends only the attempt: an existing registration stays.
        if (!is_deregistration(type) && !e->registration.is_null()) {
            e->state = e->registration.at("imsRegistrationType") == "UNREGISTERED_USER"
                           ? ImsState::RegisteredUnregServices
                           : ImsState::Registered;
            return ImsRegistrationOutcome{false, e->registration, std::nullopt};
        }
        e->state = ImsState::NotRegistered;
        e->scscf_name.clear();
        e->registration = nullptr;
        return ImsRegistrationOutcome{false, nullptr, std::nullopt};
    }

    const bool initial = type == "INITIAL_REGISTRATION";
    const bool unregistered = type == "UNREGISTERED_USER";
    // Table 6.1.3.2.2-1: the private identity is for deregistration only.
    if ((!initial && !unregistered && type != "RE_REGISTRATION") || identity.starts_with("impi-")) {
        return tl::unexpected(
            ImsFailure{ImsError::ErrorInRegistrationType, type + " for " + identity, {}});
    }
    if (type == "RE_REGISTRATION" && e->registration.is_null()) {
        return tl::unexpected(
            ImsFailure{ImsError::ErrorInRegistrationType, identity + " is not registered", {}});
    }
    ImsRegistrationOutcome out;
    if (other_server) {
        if (!registration.value("scscfReselectionIndicator", false)) {
            return taken();
        }
        // 5.2.2.2.2 step 2a: the old S-CSCF is told NEW_SERVER_ASSIGNED.
        if (e->registration.is_object() && e->registration.contains("deregCallbackUri")) {
            out.notice =
                ImsDeregistrationNotice{e->registration.at("deregCallbackUri").get<std::string>(),
                                        e->sub.impi,
                                        "NEW_SERVER_ASSIGNED",
                                        "another S-CSCF has been assigned"};
        }
    }
    out.created = e->registration.is_null();
    e->registration = registration;
    e->scscf_name = server;
    e->state = unregistered ? ImsState::RegisteredUnregServices : ImsState::Registered;
    out.registration = e->registration;
    return out;
}

std::optional<ImsDeregistrationNotice> ImsStore::deregister(const std::string& impi,
                                                            const std::string& reason_code,
                                                            const std::string& reason_text) {
    const std::scoped_lock lock(mutex_);
    const auto it = by_impi_.find(impi);
    if (it == by_impi_.end() || !it->second.registration.is_object()) {
        return std::nullopt;
    }
    auto& e = it->second;
    const auto callback = e.registration.value("deregCallbackUri", std::string{});
    e.state = ImsState::NotRegistered;
    e.scscf_name.clear();
    e.registration = nullptr;
    e.restoration = nullptr;
    if (callback.empty()) {
        return std::nullopt;
    }
    return ImsDeregistrationNotice{callback, impi, reason_code, reason_text};
}

tl::expected<std::string, ImsFailure>
ImsStore::begin_authentication(const std::string& impi, const std::string& scscf_name) {
    const std::scoped_lock lock(mutex_);
    const auto it = by_impi_.find(impi);
    if (it == by_impi_.end()) {
        return tl::unexpected(user_unknown(impi));
    }
    auto& e = it->second;
    // A registered user being authenticated again keeps its state and its S-CSCF.
    if (e.registration.is_null()) {
        e.scscf_name = scscf_name;
        e.state = ImsState::AuthenticationPending;
    }
    return e.sub.imsi;
}

tl::expected<bool, ImsFailure> ImsStore::put_restoration(const std::string& identity, json info) {
    const std::scoped_lock lock(mutex_);
    auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    if (e->registration.is_null()) {
        return tl::unexpected(
            ImsFailure{ImsError::NotAuthorized, identity + " has no registered S-CSCF", {}});
    }
    const bool created = e->restoration.is_null();
    e->restoration = std::move(info);
    return created;
}

tl::expected<json, ImsFailure> ImsStore::restoration(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    if (e->restoration.is_null()) {
        return tl::unexpected(
            ImsFailure{ImsError::DataNotFound, "no restoration information for " + identity, {}});
    }
    return e->restoration;
}

tl::expected<void, ImsFailure> ImsStore::delete_restoration(const std::string& identity) {
    const std::scoped_lock lock(mutex_);
    auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    if (e->restoration.is_null()) {
        return tl::unexpected(
            ImsFailure{ImsError::DataNotFound, "no restoration information for " + identity, {}});
    }
    e->restoration = nullptr;
    return {};
}

tl::expected<ImsState, ImsFailure> ImsStore::state(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    return e->state;
}

tl::expected<std::string, ImsFailure> ImsStore::scscf_name(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    if (e->registration.is_null()) {
        return tl::unexpected(
            ImsFailure{ImsError::DataNotFound, "no S-CSCF serves " + identity, {}});
    }
    return e->scscf_name;
}

tl::expected<ImsSubscription, ImsFailure>
ImsStore::subscription(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto* e = find(identity);
    if (e == nullptr) {
        return tl::unexpected(user_unknown(identity));
    }
    return e->sub;
}

} // namespace hss
