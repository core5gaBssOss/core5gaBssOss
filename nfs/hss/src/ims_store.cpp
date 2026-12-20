#include "ims_store.hpp"

#include <algorithm>
#include <regex>
#include <utility>

namespace hss {

namespace {

using nlohmann::json;

tl::unexpected<ImsFailure> fail(ImsError error, std::string detail, std::string scscf = {}) {
    return tl::unexpected(ImsFailure{error, std::move(detail), std::move(scscf)});
}

tl::unexpected<ImsFailure> user_unknown(const std::string& identity) {
    return fail(ImsError::UserNotFound, "no IMS subscription for " + identity);
}

bool is_deregistration(const std::string& type) {
    return type == "TIMEOUT_DEREGISTRATION" || type == "USER_DEREGISTRATION" ||
           type == "ADMINISTRATIVE_DEREGISTRATION";
}

std::vector<std::string> impus_of(const ImsRegistrationSet& set) {
    std::vector<std::string> out;
    for (const auto& p : set.impus) {
        out.push_back(p.impu);
    }
    return out;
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
        std::set<std::string> all_impis;
        for (const auto& p : j.at("privateIdentities")) {
            s.impis.push_back({p.at("impi").get<std::string>(), p.at("imsi").get<std::string>()});
            all_impis.insert(s.impis.back().impi);
        }
        for (const auto& r : j.at("implicitRegistrationSets")) {
            ImsRegistrationSet set;
            for (const auto& id : r.at("publicIdentities")) {
                set.impus.push_back({id.at("impu").get<std::string>(), id.value("barred", false)});
                if (!std::regex_match(set.impus.back().impu, kImpu)) {
                    return tl::unexpected("impu '" + set.impus.back().impu +
                                          "' is not a SIP or tel URI");
                }
            }
            set.impis = r.value("privateIdentities", all_impis);
            if (!std::ranges::includes(all_impis, set.impis) || set.impis.empty() ||
                set.impus.empty()) {
                return tl::unexpected(std::string(
                    "an implicit registration set needs public identities, and private identities "
                    "of its own subscription"));
            }
            set.profile = r.at("profile");
            if (!set.profile.is_object()) {
                return tl::unexpected(std::string("profile must be an object"));
            }
            s.sets.push_back(std::move(set));
        }
        s.allowed_visited_networks = j.value("allowedVisitedNetworks", std::set<std::string>{});
        s.scscf_selection = j.at("scscfSelectionAssistanceInfo");
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("ims subscription: ") + e.what());
    }
    if (s.impis.empty() || s.sets.empty() || !s.scscf_selection.is_object()) {
        return tl::unexpected(std::string("privateIdentities, implicitRegistrationSets and "
                                          "scscfSelectionAssistanceInfo are required"));
    }
    return s;
}

ImsState ImsStore::SetState::state() const {
    if (!registrations.empty()) {
        return ImsState::Registered;
    }
    if (!unregistered.is_null()) {
        return ImsState::RegisteredUnregServices;
    }
    return authentication_pending.empty() ? ImsState::NotRegistered
                                          : ImsState::AuthenticationPending;
}

void ImsStore::Entry::clear_unused_name() {
    if (std::ranges::all_of(
            sets, [](const SetState& s) { return s.state() == ImsState::NotRegistered; })) {
        scscf_name.clear();
    }
}

tl::expected<ImsStore, std::string> ImsStore::create(std::vector<ImsSubscription> subscriptions) {
    ImsStore store;
    for (auto& s : subscriptions) {
        const auto n = store.subs_.size();
        for (const auto& p : s.impis) {
            if (!store.impi_index_.emplace(p.impi, n).second) {
                return tl::unexpected("private identity " + p.impi + " occurs twice");
            }
        }
        for (std::size_t i = 0; i < s.sets.size(); ++i) {
            for (const auto& p : s.sets[i].impus) {
                if (!store.impu_index_.emplace(p.impu, std::pair{n, i}).second) {
                    return tl::unexpected("public identity " + p.impu + " occurs twice");
                }
            }
        }
        Entry e;
        e.sets.resize(s.sets.size());
        e.sub = std::move(s);
        store.subs_.push_back(std::move(e));
    }
    return store;
}

// {imsUeId} of TS29562_Nhss_imsUECM.yaml: "impu-sip:...", "impu-tel:..." or "impi-..."; its last
// alternative (".+") admits a bare identity.
std::optional<ImsStore::Ref> ImsStore::find(const std::string& identity) const {
    const bool as_impi = identity.starts_with("impi-");
    const bool as_impu = identity.starts_with("impu-");
    const auto id = as_impi || as_impu ? identity.substr(5) : identity;
    if (!as_impi) {
        if (const auto it = impu_index_.find(id); it != impu_index_.end()) {
            return Ref{it->second.first, it->second.second, {}};
        }
    }
    if (!as_impu) {
        if (const auto it = impi_index_.find(id); it != impi_index_.end()) {
            return Ref{it->second, std::nullopt, id};
        }
    }
    return std::nullopt;
}

tl::expected<ImsStore::Ref, ImsFailure> ImsStore::find_set(const std::string& identity) const {
    auto ref = find(identity);
    if (!ref || !ref->set) { // restoration information is kept per public identity (5.2.2.6.2)
        return user_unknown(identity);
    }
    return *ref;
}

tl::expected<ImsAuthorization, ImsFailure>
ImsStore::authorize(const std::string& impu,
                    const std::optional<std::string>& impi,
                    bool deregistration,
                    const std::optional<std::string>& visited_network,
                    bool emergency) const {
    const std::scoped_lock lock(mutex_);
    const auto it = impu_index_.find(impu); // step 1
    if (it == impu_index_.end()) {
        return user_unknown(impu);
    }
    const auto& e = subs_[it->second.first];
    const auto& set = e.sub.sets[it->second.second];
    const auto& state = e.sets[it->second.second];
    if (impi) {
        if (!impi_index_.contains(*impi)) {
            return user_unknown(*impi);
        }
        if (!set.impis.contains(*impi)) { // step 3
            return fail(ImsError::IdentitiesDoNotMatch, impu + " does not belong to " + *impi);
        }
    }
    // Step 4: a barred identity may register when another one of its set is not barred.
    if (!emergency && std::ranges::all_of(set.impus, &ImsPublicIdentity::barred)) {
        return fail(ImsError::NotAuthorized, "every public identity of the set is barred");
    }
    if (deregistration) { // step 6
        if (state.state() == ImsState::NotRegistered) {
            return fail(ImsError::NotAuthorized, impu + " is not registered");
        }
        return ImsAuthorization{true, e.scscf_name, nullptr};
    }
    // Step 5: an emergency registration is not checked for roaming.
    if (!emergency && visited_network &&
        !e.sub.allowed_visited_networks.contains(*visited_network)) {
        return fail(ImsError::NotAuthorized, "roaming in " + *visited_network + " is not allowed");
    }
    // Step 6: the name counts whichever identity of the subscription it was assigned for.
    if (!e.scscf_name.empty()) {
        return ImsAuthorization{true, e.scscf_name, nullptr};
    }
    return ImsAuthorization{false, {}, e.sub.scscf_selection};
}

tl::expected<ImsRegistrationOutcome, ImsFailure>
ImsStore::put_registration(const std::string& identity, const json& registration) {
    const auto type = registration.at("imsRegistrationType").get<std::string>();
    const auto server = registration.at("cscfServerName").get<std::string>();
    const std::scoped_lock lock(mutex_);
    const auto ref = find(identity);
    if (!ref) {
        return user_unknown(identity);
    }
    auto& e = subs_[ref->entry];
    const bool ends_registration = is_deregistration(type);
    const bool ends_attempt = type == "AUTHENTICATION_FAILURE" || type == "AUTHENTICATION_TIMEOUT";
    const bool unregistered = type == "UNREGISTERED_USER";
    const bool registers = type == "INITIAL_REGISTRATION" || type == "RE_REGISTRATION";
    if (!ends_registration && !ends_attempt && !unregistered && !registers) {
        return fail(ImsError::ErrorInRegistrationType, "unknown imsRegistrationType " + type);
    }
    // Table 6.1.3.2.2-1: the private identity in the URI is for deregistration only.
    if (!ref->set && !ends_registration) {
        return fail(ImsError::ErrorInRegistrationType, type + " needs a public identity");
    }

    // The private identity: the URI's, the body's, or the only one the set has.
    std::string impi = ref->impi;
    if (const auto given = registration.value("impi", std::string{}); !given.empty()) {
        if (!impi_index_.contains(given)) {
            return user_unknown(given);
        }
        if ((!impi.empty() && impi != given) ||
            (ref->set && !e.sub.sets[*ref->set].impis.contains(given))) {
            return fail(ImsError::IdentitiesDoNotMatch, identity + " does not belong to " + given);
        }
        impi = given;
    } else if (impi.empty() && e.sub.sets[*ref->set].impis.size() == 1) {
        impi = *e.sub.sets[*ref->set].impis.begin();
    }
    if (impi.empty() && (registers || ends_attempt ||
                         (ends_registration && e.sets[*ref->set].registrations.size() > 1))) {
        return fail(ImsError::ImpiMissing, identity + " has several private identities");
    }

    ImsRegistrationOutcome out;
    if (!e.scscf_name.empty() && e.scscf_name != server) {
        // TS 29.562 5.2.2.2.2 steps 2a, 2c: only a reselected S-CSCF may take over.
        if (ends_registration || ends_attempt ||
            !registration.value("scscfReselectionIndicator", false)) {
            return fail(ImsError::IdentityAlreadyRegistered,
                        identity + " is served by another S-CSCF",
                        e.scscf_name);
        }
    }

    std::vector<ImsState> before;
    for (const auto& s : e.sets) {
        before.push_back(s.state());
    }
    const auto note_changes = [&] {
        for (std::size_t i = 0; i < e.sets.size(); ++i) {
            if (e.sets[i].state() != before[i]) {
                std::ranges::move(impus_of(e.sub.sets[i]), std::back_inserter(out.changed));
            }
        }
    };

    if (ends_attempt) {
        // "the HSS shall keep the registration state"; only the pending flag goes.
        e.sets[*ref->set].authentication_pending.erase(impi);
        note_changes();
        e.clear_unused_name();
        const auto& regs = e.sets[*ref->set].registrations;
        if (const auto it = regs.find(impi); it != regs.end()) {
            out.registration = it->second;
        }
        return out;
    }
    if (ends_registration) {
        for (std::size_t i = 0; i < e.sets.size(); ++i) {
            // An IMPU deregisters its set; an IMPI every set it can register (6.5.1.2).
            if (ref->set ? i != *ref->set : !e.sub.sets[i].impis.contains(impi)) {
                continue;
            }
            auto& s = e.sets[i];
            const auto gone =
                impi.empty() && !s.registrations.empty() ? s.registrations.begin()->first : impi;
            s.registrations.erase(gone);
            s.restorations.erase(gone);
            s.authentication_pending.erase(gone);
            s.unregistered = nullptr;
        }
        note_changes();
        e.clear_unused_name();
        return out;
    }

    auto& set = e.sets[*ref->set];
    if (unregistered && set.state() == ImsState::Registered && e.scscf_name == server) {
        // With restoration supported, the S-CSCF is to fetch the restoration information instead.
        return fail(ImsError::ErrorInRegistrationType, identity + " is registered");
    }
    // Every S-CSCF that still holds a registration of this subscription is told of the new one.
    for (std::size_t i = 0; i < e.sets.size(); ++i) {
        const auto leave = [&](const std::string& who, const json& old) {
            if (old.at("cscfServerName") == server) {
                return false;
            }
            if (const auto uri = old.value("deregCallbackUri", std::string{}); !uri.empty()) {
                out.notices.push_back(
                    {uri, who, "NEW_SERVER_ASSIGNED", "another S-CSCF has been assigned"});
            }
            return true;
        };
        auto& s = e.sets[i];
        std::erase_if(s.registrations, [&](const auto& kv) { return leave(kv.first, kv.second); });
        if (!s.unregistered.is_null() && leave(*e.sub.sets[i].impis.begin(), s.unregistered)) {
            s.unregistered = nullptr;
        }
    }
    if (unregistered) {
        out.created = set.unregistered.is_null();
        set.unregistered = registration;
    } else {
        out.created = !set.registrations.contains(impi);
        set.registrations[impi] = registration;
        set.authentication_pending.erase(impi);
        set.unregistered = nullptr;
    }
    e.scscf_name = server;
    out.registration = registration;
    note_changes();
    return out;
}

tl::expected<std::string, ImsFailure> ImsStore::begin_authentication(const std::string& impi,
                                                                     const std::string& scscf_name,
                                                                     bool resync) {
    const std::scoped_lock lock(mutex_);
    const auto it = impi_index_.find(impi);
    if (it == impi_index_.end()) {
        return user_unknown(impi);
    }
    auto& e = subs_[it->second];
    if (resync && e.scscf_name != scscf_name) {
        return fail(ImsError::NotAuthorized,
                    "resynchronisation from an S-CSCF that is not serving");
    }
    e.scscf_name = scscf_name;
    for (std::size_t i = 0; i < e.sets.size(); ++i) {
        if (e.sub.sets[i].impis.contains(impi)) {
            e.sets[i].authentication_pending.insert(impi);
        }
    }
    return std::ranges::find(e.sub.impis, impi, &ImsPrivateIdentity::impi)->imsi;
}

tl::expected<bool, ImsFailure> ImsStore::put_restoration(const std::string& identity, json info) {
    const std::scoped_lock lock(mutex_);
    const auto ref = find_set(identity);
    if (!ref) {
        return tl::unexpected(ref.error());
    }
    const auto& impis = subs_[ref->entry].sub.sets[*ref->set].impis;
    auto& set = subs_[ref->entry].sets[*ref->set];
    auto impi = info.value("userName", std::string{});
    if (impi.empty() && impis.size() == 1) {
        impi = *impis.begin();
    }
    if (impi.empty()) {
        return fail(ImsError::ImpiMissing, identity + " has several private identities");
    }
    if (!set.registrations.contains(impi)) {
        return fail(ImsError::NotAuthorized, impi + " has not registered " + identity);
    }
    return set.restorations.insert_or_assign(impi, std::move(info)).second;
}

tl::expected<json, ImsFailure> ImsStore::restoration(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto ref = find_set(identity);
    if (!ref) {
        return tl::unexpected(ref.error());
    }
    const auto& set = subs_[ref->entry].sets[*ref->set];
    if (set.restorations.empty()) {
        return fail(ImsError::DataNotFound, "no restoration information for " + identity);
    }
    json all = json::array();
    for (const auto& [impi, info] : set.restorations) {
        all.push_back(info);
    }
    return all;
}

tl::expected<void, ImsFailure> ImsStore::delete_restoration(const std::string& identity) {
    const std::scoped_lock lock(mutex_);
    const auto ref = find_set(identity);
    if (!ref) {
        return tl::unexpected(ref.error());
    }
    auto& set = subs_[ref->entry].sets[*ref->set];
    if (set.restorations.empty()) {
        return fail(ImsError::DataNotFound, "no restoration information for " + identity);
    }
    set.restorations.clear();
    return {};
}

tl::expected<ImsView, ImsFailure> ImsStore::view(const std::string& identity) const {
    const std::scoped_lock lock(mutex_);
    const auto ref = find(identity);
    if (!ref) {
        return user_unknown(identity);
    }
    const auto& e = subs_[ref->entry];
    std::size_t set = ref->set.value_or(0);
    if (!ref->set) {
        while (set + 1 < e.sub.sets.size() && !e.sub.sets[set].impis.contains(ref->impi)) {
            ++set;
        }
    }
    return ImsView{e.sets[set].state(), e.scscf_name, e.sub, set};
}

} // namespace hss
