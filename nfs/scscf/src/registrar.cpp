#include "registrar.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <resip/stack/Uri.hxx>
#include <rutil/BaseException.hxx>
#include <utility>

#include "aka_crypto/hex.hpp"
#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace scscf {
namespace {

using ims_sip::public_identity;
using std::chrono::seconds;

constexpr seconds kRegAwaitAuth{240}; // TS 24.229 table 7.8.1: 4 minutes
// 5.4.1.2.3A NOTE 3: a UE answers two consecutive invalid challenges, so the first one is followed
// by at most two more.
constexpr int kMaxChallenges = 3;
constexpr seconds kDefaultExpires{600'000}; // what a UE asks for (5.1.1.2.1), if it says nothing

const resip::ExtensionParameter kIntegrityProtected("integrity-protected");
const resip::ExtensionParameter kIk("ik");
const resip::ExtensionParameter kCk("ck");
const resip::ExtensionParameter kAuts("auts"); // RFC 3310 3.4

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

std::string text_param(const resip::Auth& auth, const resip::ExtensionParameter& name) {
    return auth.exists(name) ? text(auth.param(name)) : "";
}

// The same address: scheme, user, host and port (RFC 3261 19.1.4).
bool same_address(const resip::NameAddr& a, const resip::NameAddr& b) {
    return a.uri() == b.uri();
}

} // namespace

struct Registrar::Request {
    explicit Request(const resip::SipMessage& received) : message(received) {}

    const resip::SipMessage& message;
    std::string impu;
    std::string impi;
    std::string call_id;
    std::string icid;
    std::string orig_ioi;
    std::string integrity;
    const resip::Auth* auth = nullptr;
    const resip::NameAddr* contact = nullptr; // null for "Contact: *"
    seconds expires{0};
};

Registrar::Registrar(RegistrarConfig config, Hss& hss, Now now)
    : config_(std::move(config)), hss_(hss), now_(std::move(now)) {}

std::mutex& Registrar::user_lock(const std::string& impi) {
    return user_locks_[std::hash<std::string>{}(impi) % user_locks_.size()];
}

std::unique_ptr<resip::SipMessage> Registrar::handle(const resip::SipMessage& message) {
    Request request(message);
    request.call_id = text(message.header(resip::h_CallId).value());
    if (message.exists(resip::h_PChargingVector)) {
        const auto& vector = message.header(resip::h_PChargingVector);
        request.icid = ims_sip::icid_value(vector).value_or("");
        if (vector.exists(resip::p_origIoi)) {
            request.orig_ioi = text(vector.param(resip::p_origIoi));
        }
    }

    request.impu = public_identity(message.header(resip::h_To).uri());
    if (request.impu.empty()) {
        return respond(request, 400, "Unsupported URI scheme in To");
    }
    if (!message.exists(resip::h_Authorizations) ||
        message.header(resip::h_Authorizations).empty()) {
        // 5.4.1.2.1E and 5.4.1.2.1D: only GPRS or NASS bundled authentication omits it.
        return respond(request, 403, "IMS AKA Required");
    }
    request.auth = &message.header(resip::h_Authorizations).front();
    if (!request.auth->exists(resip::p_username) ||
        request.auth->param(resip::p_username).empty()) {
        return respond(request, 400, "Missing Private User Identity");
    }
    request.impi = text(request.auth->param(resip::p_username));
    request.integrity = text_param(*request.auth, kIntegrityProtected);

    if (!message.exists(resip::h_Contacts) || message.header(resip::h_Contacts).empty()) {
        return respond(request, 400, "Missing Contact");
    }
    const auto& contacts = message.header(resip::h_Contacts);
    request.expires = message.exists(resip::h_Expires)
                          ? seconds(message.header(resip::h_Expires).value())
                          : kDefaultExpires;
    if (contacts.front().isAllContacts()) {
        if (contacts.size() != 1 || request.expires != seconds(0)) {
            return respond(request, 400, "Invalid Contact"); // RFC 3261 10.3 step 6
        }
    } else {
        // 5.4.1.2.3: of several addresses, the one with the highest "q" is stored.
        const auto q = [](const resip::NameAddr& c) {
            return c.exists(resip::p_q) ? c.param(resip::p_q).getValue() : 1000;
        };
        for (const auto& contact : contacts) {
            if (contact.isAllContacts()) {
                return respond(request, 400, "Invalid Contact");
            }
            if (request.contact == nullptr || q(contact) > q(*request.contact)) {
                request.contact = &contact;
            }
        }
        if (request.contact->exists(resip::p_expires)) {
            request.expires = seconds(request.contact->param(resip::p_expires));
        }
    }

    const std::scoped_lock user(user_lock(request.impi));
    const auto waiting = pending(request.impi);

    // 5.4.1.2.3A: the UE found the SQN out of range. It may send this without the protection of
    // the security associations it has just refused to set up.
    if (waiting && request.auth->exists(kAuts)) {
        if (waiting->call_id != request.call_id) {
            return respond(request, 403);
        }
        const auto auts = ims_sip::parse_auts(text_param(*request.auth, kAuts));
        if (!auts) {
            return respond(request, 400, "Malformed auts");
        }
        return challenge(request, Resynchronisation{.rand = waiting->vector.rand, .auts = *auts});
    }
    if (request.integrity.empty() || request.integrity == "no") {
        return challenge(request, std::nullopt);
    }
    if (request.integrity != "yes") {
        return respond(request, 403, "IMS AKA Required");
    }
    if (waiting) {
        return authenticate(request, *waiting);
    }
    if (!knows(request.impi)) {
        return respond(request, 500); // 5.4.1.2.3A, 5.4.1.4.2: no restoration procedures here
    }
    if (request.expires == seconds(0)) {
        return unbind(request);
    }
    const auto current = binding_of(request.impi, request.impu);
    if (!current) {
        // Another identity of a user whose signalling is protected: authenticated again first.
        return challenge(request, std::nullopt);
    }
    if (!same_address(current->contact, *request.contact)) {
        return respond(request, 403); // 5.4.1.2.2 step 2: only an initial registration adds one
    }
    return bind(request, false);
}

// 5.4.1.2.1 steps 3 to 7 and 5.4.1.2.1A.
std::unique_ptr<resip::SipMessage>
Registrar::challenge(const Request& request, const std::optional<Resynchronisation>& resync) {
    auto algorithm = ims_sip::AkaAlgorithm::kAkaV1Md5;
    if (request.auth->exists(resip::p_algorithm)) {
        const auto asked =
            ims_sip::parse_aka_algorithm(text(request.auth->param(resip::p_algorithm)));
        if (!asked) {
            return respond(request, 403, "Unsupported Digest Algorithm");
        }
        algorithm = *asked;
    }
    int sent = 0;
    if (const auto waiting = pending(request.impi);
        waiting && waiting->call_id == request.call_id) {
        sent = waiting->sent;
    }
    if (sent >= kMaxChallenges) {
        {
            const std::scoped_lock lock(mutex_);
            challenges_.erase(request.impi);
        }
        tell_hss(request.impi, request.impu, Assignment::kAuthenticationFailure);
        return respond(request, 403);
    }

    auto vector = hss_.auth_vector(request.impi, resync);
    if (!vector) {
        spdlog::warn("scscf: no authentication vector for a REGISTER: {}", vector.error().detail);
        return respond(request, vector.error().refused ? 403 : 500);
    }
    Challenge next{.impu = request.impu,
                   .call_id = request.call_id,
                   .vector = std::move(*vector),
                   .algorithm = algorithm,
                   .nonce = "",
                   .sent = sent + 1,
                   .expires_at = now_() + kRegAwaitAuth};
    next.nonce = ims_sip::make_aka_nonce(next.vector.rand, next.vector.autn);

    auto response = respond(request, 401);
    resip::Auth auth;
    auth.scheme() = "Digest";
    // 5.4.1.2.1A 1a: "a globally unique name of the S-CSCF".
    auth.param(resip::p_realm) = resip::Uri(resip::Data(config_.server_name)).host();
    auth.param(resip::p_nonce) = resip::Data(next.nonce);
    auth.param(resip::p_algorithm) = resip::Data(std::string(to_string(algorithm)));
    auth.param(resip::p_qopOptions) = "auth";
    auth.param(kIk) = resip::Data(aka_crypto::to_hex(next.vector.ik));
    auth.param(kCk) = resip::Data(aka_crypto::to_hex(next.vector.ck));
    response->header(resip::h_WWWAuthenticates).push_back(auth);

    const std::scoped_lock lock(mutex_);
    if (challenges_.size() >= config_.max_users && !challenges_.contains(request.impi)) {
        return respond(request, 503);
    }
    challenges_.insert_or_assign(request.impi, std::move(next));
    return response;
}

// 5.4.1.2.2, "in the case that a timer reg-await-auth is running".
std::unique_ptr<resip::SipMessage> Registrar::authenticate(const Request& request,
                                                           const Challenge& pending) {
    {
        const std::scoped_lock lock(mutex_);
        challenges_.erase(request.impi); // step 2; a failed attempt ends it as well (5.4.1.2.3A)
    }
    const resip::Auth& auth = *request.auth;
    const auto field = [&auth](const auto& name) {
        return auth.exists(name) ? text(auth.param(name)) : std::string();
    };
    const ims_sip::DigestFields fields{.username = request.impi,
                                       .realm = field(resip::p_realm),
                                       .uri = field(resip::p_uri),
                                       .nonce = field(resip::p_nonce),
                                       .method = "REGISTER",
                                       .qop = field(resip::p_qop),
                                       .nonce_count = field(resip::p_nc),
                                       .cnonce = field(resip::p_cnonce)};
    const bool valid =
        request.call_id == pending.call_id && fields.nonce == pending.nonce &&
        ims_sip::parse_aka_algorithm(field(resip::p_algorithm)) == pending.algorithm &&
        ims_sip::verify_aka_digest_response(pending.algorithm,
                                            pending.vector.xres,
                                            pending.vector.ik,
                                            pending.vector.ck,
                                            fields,
                                            field(resip::p_response));
    if (!valid) {
        tell_hss(request.impi, pending.impu, Assignment::kAuthenticationFailure);
        return respond(request, 403);
    }
    return request.expires == seconds(0) ? unbind(request) : bind(request, true);
}

std::unique_ptr<resip::SipMessage> Registrar::bind(const Request& request, bool authenticated) {
    Change change{.impi = request.impi, .ended = {}, .request = &request.message};
    auto response = bind(request, authenticated, change);
    // One report for the whole request: a new contact that replaces the old one is one event.
    if (response->header(resip::h_StatusLine).statusCode() == 200 || !change.ended.empty()) {
        report(change);
    }
    return response;
}

// 5.4.1.2.2 steps 4A to 11.
std::unique_ptr<resip::SipMessage>
Registrar::bind(const Request& request, bool authenticated, Change& change) {
    if (request.expires < config_.min_expires) {
        auto response = respond(request, 423);
        response->header(resip::h_MinExpires).value() =
            static_cast<std::uint32_t>(config_.min_expires.count());
        return response;
    }
    const auto expires = std::min(request.expires, config_.max_expires);

    // Step 4A: a new address ends what this user registered from the old one.
    std::vector<Binding> old;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = bindings_.find(request.impi); it != bindings_.end()) {
            std::ranges::copy_if(it->second, std::back_inserter(old), [&](const Binding& b) {
                return !same_address(b.contact, *request.contact);
            });
        } else if (bindings_.size() >= config_.max_users) {
            return respond(request, 503);
        }
    }
    const auto current = binding_of(request.impi, request.impu);
    for (const auto& binding : old) {
        const auto& name = binding.profile.identities.front().uri;
        // The set being registered stays assigned to this S-CSCF in the HSS.
        if (!current || current->profile.identities.front().uri != name) {
            tell_hss(request.impi, name, Assignment::kUserDeregistration);
        }
        remove(request.impi, name);
        change.ended.emplace_back(binding, End::kUnregistered);
    }

    Binding next;
    if (current) {
        next = *current;
    }
    if (!current || authenticated) {
        const auto assigned =
            hss_.assign(request.impi,
                        request.impu,
                        current ? Assignment::kReRegistration : Assignment::kInitial);
        if (!assigned) {
            spdlog::warn("scscf: the HSS refused a registration: {}", assigned.error().detail);
            return respond(request, assigned.error().refused ? 403 : 500);
        }
        auto profile = hss_.profile(request.impu);
        // Without one usable identity there is nothing to register.
        if (!profile || std::ranges::all_of(profile->identities, &PublicIdentity::barred)) {
            spdlog::warn("scscf: no usable profile after a registration: {}",
                         profile ? "every identity is barred" : profile.error().detail);
            tell_hss(request.impi, request.impu, Assignment::kUserDeregistration);
            if (current) {
                remove(request.impi, current->profile.identities.front().uri);
                change.ended.emplace_back(*current,
                                          profile || profile.error().refused ? End::kRejected
                                                                             : End::kDeactivated);
            }
            return respond(request, profile || profile.error().refused ? 403 : 500);
        }
        next.profile = std::move(*profile);
    }
    next.impi = request.impi;
    if (current && same_address(current->contact, *request.contact)) {
        next.refreshed = true;
        // Identities the new profile no longer has.
        change.ended.emplace_back(*current, End::kDeactivated);
    } else {
        next.refreshed = false;
        next.contact_id = sbi_core::generate_uuid_v4();
        next.registered = request.impu;
    }
    next.call_id = request.call_id;
    next.cseq = request.message.header(resip::h_CSeq).sequence();
    next.contact = *request.contact;
    next.contact.remove(resip::p_expires);
    next.path.clear();
    if (request.message.exists(resip::h_Paths)) {
        for (const auto& hop : request.message.header(resip::h_Paths)) {
            next.path.push_back(hop);
        }
    }
    next.icid = request.icid;
    next.orig_ioi = request.orig_ioi;
    next.expires_at = now_() + expires;
    if (next.service_route_user.empty()) {
        // 5.4.1.2.2F c: a different URI for each registration, marking the originating case.
        next.service_route_user = "orig-" + sbi_core::generate_uuid_v4();
    }
    // Also a set that ran out and that expire() has not seen yet, so that none is stored twice.
    remove(request.impi, next.profile.identities.front().uri);
    if (current) {
        remove(request.impi, current->profile.identities.front().uri);
    }
    auto response = success(request, next, expires);
    const std::scoped_lock lock(mutex_);
    for (const auto& id : next.profile.identities) {
        auto& impis = impis_of_[id.uri];
        if (std::ranges::find(impis, request.impi) == impis.end()) {
            impis.push_back(request.impi);
        }
    }
    change.bound = next;
    bindings_[request.impi].push_back(std::move(next));
    return response;
}

// 5.4.1.4.1.
std::unique_ptr<resip::SipMessage> Registrar::unbind(const Request& request) {
    const auto current = binding_of(request.impi, request.impu);
    if (!current ||
        (request.contact != nullptr && !same_address(current->contact, *request.contact))) {
        return respond(request, 481);
    }
    // The UE leaves whatever the HSS says; the HSS then still names this S-CSCF.
    tell_hss(request.impi, request.impu, Assignment::kUserDeregistration);
    remove(request.impi, current->profile.identities.front().uri);
    report({.impi = request.impi,
            .ended = {{*current, End::kUnregistered}},
            .request = &request.message});
    return success(request, *current, seconds(0));
}

std::size_t Registrar::deregistered_by_hss(const std::vector<std::string>& impis, End reason) {
    std::size_t removed = 0;
    for (const auto& impi : impis) {
        removed += end_all(impi, reason, true);
    }
    return removed;
}

std::size_t Registrar::deregister(const std::string& impi) {
    return end_all(impi, End::kDeactivated, false);
}

std::size_t Registrar::end_all(const std::string& impi, End reason, bool hss_knows) {
    const std::scoped_lock user(user_lock(impi));
    std::vector<Binding> sets;
    {
        const std::scoped_lock lock(mutex_);
        challenges_.erase(impi);
        if (const auto it = bindings_.find(impi); it != bindings_.end()) {
            sets = it->second;
        }
    }
    Change change{.impi = impi, .ended = {}};
    for (const auto& set : sets) {
        const auto& name = set.profile.identities.front().uri;
        if (!hss_knows) {
            tell_hss(impi, name, Assignment::kAdministrativeDeregistration);
        }
        remove(impi, name);
        change.ended.emplace_back(set, reason);
    }
    if (!sets.empty()) {
        report(change);
    }
    return sets.size();
}

std::size_t Registrar::expire() {
    const auto now = now_();
    std::vector<std::string> impis;
    std::vector<std::string> lapsed;
    {
        const std::scoped_lock lock(mutex_);
        for (const auto& [impi, challenge] : challenges_) {
            if (challenge.expires_at <= now) {
                lapsed.push_back(impi);
            }
        }
        for (const auto& [impi, sets] : bindings_) {
            if (std::ranges::any_of(sets,
                                    [now](const Binding& b) { return b.expires_at <= now; })) {
                impis.push_back(impi);
            }
        }
    }
    for (const auto& impi : lapsed) {
        const std::scoped_lock user(user_lock(impi));
        std::string impu;
        {
            const std::scoped_lock lock(mutex_);
            const auto it = challenges_.find(impi);
            if (it == challenges_.end() || it->second.expires_at > now) {
                continue; // answered or challenged again meanwhile
            }
            impu = it->second.impu;
            challenges_.erase(it);
        }
        tell_hss(impi, impu, Assignment::kAuthenticationTimeout);
    }
    std::size_t ended = 0;
    for (const auto& impi : impis) {
        const std::scoped_lock user(user_lock(impi));
        std::vector<Binding> over; // looked up again: the user may have re-registered
        {
            const std::scoped_lock lock(mutex_);
            if (const auto it = bindings_.find(impi); it != bindings_.end()) {
                for (const auto& set : it->second) {
                    if (set.expires_at <= now) {
                        over.push_back(set);
                    }
                }
            }
        }
        Change change{.impi = impi, .ended = {}};
        for (const auto& set : over) {
            const auto& name = set.profile.identities.front().uri;
            tell_hss(impi, name, Assignment::kTimeoutDeregistration);
            remove(impi, name);
            change.ended.emplace_back(set, End::kExpired);
            ++ended;
        }
        if (!over.empty()) {
            report(change);
        }
    }
    return ended;
}

std::unique_ptr<resip::SipMessage>
Registrar::respond(const Request& request, int code, const std::string& reason) const {
    std::unique_ptr<resip::SipMessage> response(
        resip::Helper::makeResponse(request.message, code, resip::Data(reason)));
    response->remove(resip::h_Contacts);
    // 5.4.1.2.2F e and 5.4.1.2.3: the received ICID and orig-ioi, and our term-ioi.
    if (auto vector = ims_sip::make_charging_vector(request.icid, "", request.orig_ioi)) {
        vector->param(resip::p_termIoi) = resip::Data(config_.home_network);
        response->header(resip::h_PChargingVector) = *vector;
    }
    return response;
}

// 5.4.1.2.2F, and 5.4.1.4.1 step 10 when `expires` is zero.
std::unique_ptr<resip::SipMessage>
Registrar::success(const Request& request, const Binding& binding, seconds expires) const {
    auto response = respond(request, 200);
    auto contact = binding.contact;
    contact.param(resip::p_expires) = static_cast<std::uint32_t>(expires.count());
    response->header(resip::h_Contacts).push_back(contact);
    if (expires == seconds(0)) {
        return response;
    }
    if (request.message.exists(resip::h_Paths)) {
        response->header(resip::h_Paths) = request.message.header(resip::h_Paths);
    }
    for (const auto& id : binding.profile.identities) {
        if (id.barred) {
            continue;
        }
        resip::NameAddr associated{resip::Uri(resip::Data(id.uri))};
        if (!id.display_name.empty()) {
            associated.displayName() = resip::Data(id.display_name);
        }
        response->header(resip::h_PAssociatedUris).push_back(associated);
    }
    resip::NameAddr route{resip::Uri(resip::Data(config_.route_uri))};
    route.uri().user() = resip::Data(binding.service_route_user);
    route.uri().param(resip::p_lr);
    response->header(resip::h_ServiceRoutes).push_back(route);

    // 5.4.1.2.2F d: only for a P-CSCF in this network.
    const auto& profile = binding.profile;
    if ((!profile.ecf.empty() || !profile.ccf.empty()) &&
        request.message.exists(resip::h_PVisitedNetworkIDs) &&
        !request.message.header(resip::h_PVisitedNetworkIDs).empty() &&
        text(request.message.header(resip::h_PVisitedNetworkIDs).front().value()) ==
            config_.home_network) {
        std::string functions;
        for (const auto& [name, value] :
             {std::pair{"ccf", &profile.ccf}, std::pair{"ecf", &profile.ecf}}) {
            if (!value->empty()) {
                functions += (functions.empty() ? "" : ";") + std::string(name) + "=" + *value;
            }
        }
        response->header(resip::h_PChargingFunctionAddresses).value() = resip::Data(functions);
    }
    return response;
}

std::optional<Registrar::Challenge> Registrar::pending(const std::string& impi) const {
    const std::scoped_lock lock(mutex_);
    const auto it = challenges_.find(impi);
    if (it == challenges_.end() || it->second.expires_at <= now_()) {
        return std::nullopt;
    }
    return it->second;
}

bool Registrar::knows(const std::string& impi) const {
    const std::scoped_lock lock(mutex_);
    return bindings_.contains(impi);
}

std::optional<Binding> Registrar::binding_of(const std::string& impi,
                                             const std::string& impu) const {
    const std::scoped_lock lock(mutex_);
    const auto it = bindings_.find(impi);
    if (it == bindings_.end()) {
        return std::nullopt;
    }
    for (const auto& set : it->second) {
        if (set.expires_at > now_() &&
            std::ranges::find(set.profile.identities, impu, &PublicIdentity::uri) !=
                set.profile.identities.end()) {
            return set;
        }
    }
    return std::nullopt;
}

std::optional<Binding> Registrar::find(const std::string& impu) const {
    std::vector<std::string> impis;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = impis_of_.find(impu); it != impis_of_.end()) {
            impis = it->second;
        }
    }
    for (const auto& impi : impis) {
        auto set = binding_of(impi, impu);
        if (set &&
            !std::ranges::find(set->profile.identities, impu, &PublicIdentity::uri)->barred) {
            return set;
        }
    }
    return std::nullopt;
}

std::vector<Binding> Registrar::sets_of(const std::string& impi) const {
    const std::scoped_lock lock(mutex_);
    const auto it = bindings_.find(impi);
    return it == bindings_.end() ? std::vector<Binding>{} : it->second;
}

std::vector<std::string> Registrar::impis_of(const std::string& impu) const {
    const std::scoped_lock lock(mutex_);
    const auto it = impis_of_.find(impu);
    return it == impis_of_.end() ? std::vector<std::string>{} : it->second;
}

void Registrar::report(const Change& change) const {
    if (observer_) {
        observer_(change);
    }
}

std::size_t Registrar::registered_sets() const {
    const std::scoped_lock lock(mutex_);
    std::size_t count = 0;
    for (const auto& [impi, sets] : bindings_) {
        count += sets.size();
    }
    return count;
}

// For the cases where our own state changes whatever the HSS answers.
void Registrar::tell_hss(const std::string& impi, const std::string& impu, Assignment assignment) {
    if (const auto done = hss_.assign(impi, impu, assignment); !done) {
        spdlog::warn("scscf: the HSS did not take the end of a registration or authentication: {}",
                     done.error().detail);
    }
}

void Registrar::remove(const std::string& impi, const std::string& default_impu) {
    const std::scoped_lock lock(mutex_);
    const auto it = bindings_.find(impi);
    if (it == bindings_.end()) {
        return;
    }
    auto& sets = it->second;
    const auto set = std::ranges::find_if(
        sets, [&](const Binding& b) { return b.profile.identities.front().uri == default_impu; });
    if (set == sets.end()) {
        return;
    }
    for (const auto& id : set->profile.identities) {
        if (const auto entry = impis_of_.find(id.uri); entry != impis_of_.end()) {
            std::erase(entry->second, impi);
            if (entry->second.empty()) {
                impis_of_.erase(entry);
            }
        }
    }
    sets.erase(set);
    if (sets.empty()) {
        bindings_.erase(it);
    }
}

} // namespace scscf
