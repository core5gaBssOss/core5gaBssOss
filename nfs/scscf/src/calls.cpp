#include "calls.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <ranges>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/ExtensionParameter.hxx>
#include <rutil/BaseException.hxx>
#include <tuple>
#include <utility>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace scscf {
namespace {

using Party = ims_sip::Dialog::Party;
using namespace std::chrono_literals;

const resip::ExtensionHeader kServedUser("P-Served-User");
const resip::ExtensionHeader kUserDatabase("P-User-Database");
const resip::ExtensionHeader kPreferredService("P-Preferred-Service");
const resip::ExtensionHeader kRelayedCharge("Relayed-Charge");
const resip::ExtensionParameter kReselection("scscf-reselection"); // of the I-CSCF

constexpr auto kAfterRelease = 64s; // requests on a released dialog get 481 that long

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool makes_dialog(const resip::SipMessage& m) {
    return m.method() == resip::INVITE || m.method() == resip::SUBSCRIBE ||
           m.method() == resip::REFER;
}

bool refreshes_target(const resip::SipMessage& m) {
    return makes_dialog(m) || m.method() == resip::UPDATE || m.method() == resip::NOTIFY;
}

bool has_tag(const resip::SipMessage& m) {
    return m.header(resip::h_To).exists(resip::p_tag);
}

// The charging vector's ICID stays; the operator identifiers are those of the next hop.
struct Vector {
    std::string icid;
    std::string orig_ioi;
};

Vector vector_of(const resip::SipMessage& m) {
    if (!m.exists(resip::h_PChargingVector)) {
        return {};
    }
    const auto& received = m.header(resip::h_PChargingVector);
    return {.icid = ims_sip::icid_value(received).value_or(""),
            .orig_ioi =
                received.exists(resip::p_origIoi) ? text(received.param(resip::p_origIoi)) : ""};
}

void set_vector(resip::SipMessage& m, const Vector& vector, const std::string& term_ioi = "") {
    auto out = ims_sip::make_charging_vector(vector.icid, "", vector.orig_ioi);
    if (!out) {
        m.remove(resip::h_PChargingVector);
        return;
    }
    if (!term_ioi.empty()) {
        out->param(resip::p_termIoi) = resip::Data(term_ioi);
    }
    m.header(resip::h_PChargingVector) = *out;
}

} // namespace

Calls::Calls(CallsConfig config,
             const Registrar& registrar,
             CallSip& sip,
             Answered answered,
             ims_sip::Relay::Now now)
    : config_(std::move(config)), registrar_(registrar), sip_(sip), answered_(std::move(answered)),
      now_(now), relay_({.max_transactions = config_.max_transactions}, std::move(now)) {
    for (const auto& uri : {config_.server_name, config_.route_uri}) {
        own_.emplace_back(resip::Data(uri));
    }
    for (const auto& uri : config_.icscfs) {
        icscfs_.emplace_back(resip::Data(uri));
    }
}

std::size_t Calls::dialogs() const {
    const std::scoped_lock lock(mutex_);
    return dialogs_.size();
}

void Calls::refuse(const resip::SipMessage& request, int code) {
    if (request.method() == resip::ACK) {
        return;
    }
    sip_.send(ims_sip::make_answer(request, code));
    if (answered_) {
        answered_(text(request.methodStr()), code);
    }
}

void Calls::request(Message message) {
    const std::scoped_lock lock(mutex_);
    auto& m = *message;
    Way way;
    int refusal = 0;
    try {
        if (m.method() == resip::CANCEL) {
            return refuse(m, relay_.cancel(m) ? 200 : 481);
        }
        refusal = ims_sip::check_hop(m);
        if (refusal == 0) {
            way.send = [this](Message out) { sip_.send(std::move(out)); };
            way.respond = [this](Message out) { sip_.send(std::move(out)); };
            way.cancel = [this](const resip::Data& branch, const resip::Tokens* reasons) {
                sip_.cancel(branch, reasons);
            };
            way.answered = [this, method = text(m.methodStr())](int code) {
                if (answered_) {
                    answered_(method, code);
                }
            };
            refusal = route(m, way);
        }
    } catch (const resip::BaseException& error) {
        // reSIProcate parses a header when it is first read and throws if it is malformed.
        spdlog::warn("scscf: SIP request not understood: {}", error.getMessage().c_str());
        refusal = 400;
    }
    if (refusal != 0) {
        return refuse(m, refusal);
    }
    if (m.method() == resip::ACK) {
        return ims_sip::Relay::forward_ack(std::move(message), way);
    }
    const resip::SipMessage received(m);
    if (!relay_.forward(std::move(message), std::move(way))) {
        refuse(received, 503);
    }
}

bool Calls::response(const resip::SipMessage& response) {
    const std::scoped_lock lock(mutex_);
    try {
        return relay_.response(response);
    } catch (const resip::BaseException& error) {
        spdlog::warn("scscf: SIP response not understood: {}", error.getMessage().c_str());
        return true;
    }
}

// 5.4.3.1. Returns the code to refuse with, or 0.
int Calls::route(resip::SipMessage& m, Way& way) {
    const auto user = take_own_route(m);
    if (has_tag(m)) {
        return in_dialog(m, user.value_or(""), way);
    }
    if (m.method() == resip::ACK || m.method() == resip::BYE) {
        return 481;
    }
    if (makes_dialog(m) && dialogs_.size() >= config_.max_dialogs) {
        return 503;
    }
    return user && user->starts_with("orig-") ? originating(m, *user, way) : terminating(m, way);
}

// Subsequent requests, 5.4.3.2 and 5.4.3.3: by the Route list, whoever sent them.
int Calls::in_dialog(resip::SipMessage& m, const std::string& token, Way& way) {
    const auto found = dialogs_.find(token);
    if (found == dialogs_.end()) {
        // A call from before a restart goes on if it has somewhere to go.
        return m.exists(resip::h_Routes) && !m.header(resip::h_Routes).empty() ? 0 : 481;
    }
    if (found->second.released) {
        return 481; // 5.4.5.1.3
    }
    found->second.dialog.requested(m);
    std::size_t routes = 0;
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(own_route(token));
        routes = m.header(resip::h_RecordRoutes).size();
    }
    way.edit = [this, token, routes](resip::SipMessage& response) {
        ims_sip::set_own_route(response, routes, own_route(token));
    };
    const bool bye = m.method() == resip::BYE;
    const bool last_notify =
        m.method() == resip::NOTIFY && m.exists(resip::h_SubscriptionState) &&
        isEqualNoCase(m.header(resip::h_SubscriptionState).value(), "terminated");
    if (bye || (last_notify && !found->second.call)) { // 5.4.5.2
        way.answered = [this, token, bye, count = way.answered](int code) {
            if (!bye || (code != 401 && code != 407)) {
                dialogs_.erase(token);
            }
            count(code);
        };
    }
    return 0;
}

// 5.4.3.2: a request from a served user, over the Service-Route of its registration.
int Calls::originating(resip::SipMessage& m, const std::string& route_user, Way& way) {
    std::string impu; // step 1
    std::optional<Binding> binding;
    if (m.exists(resip::h_PAssertedIdentities) && !m.header(resip::h_PAssertedIdentities).empty()) {
        impu = ims_sip::public_identity(m.header(resip::h_PAssertedIdentities).front().uri());
        for (const auto& impi : registrar_.impis_of(impu)) {
            for (auto& set : registrar_.sets_of(impi)) {
                if (set.service_route_user == route_user && set.expires_at > now_()) {
                    binding = std::move(set);
                }
            }
        }
    }
    if (!binding || std::ranges::none_of(binding->profile.identities, [&](const auto& id) {
            return id.uri == impu && !id.barred;
        })) {
        return 403;
    }

    // Steps 10 to 11: every user this network knows is found by the I-CSCF.
    auto& target = m.header(resip::h_RequestLine).uri();
    const auto scheme = text(target.scheme());
    if (scheme == "tel") {
        if (!text(target.user()).starts_with('+')) {
            return 404; // a local number, and nobody who could analyse it
        }
    } else if (scheme != "sip") {
        return 416;
    } else if (!isEqualNoCase(target.host(), resip::Data(config_.home_network))) {
        return 404;
    }

    const auto received = vector_of(m);
    set_vector(m, {.icid = received.icid, .orig_ioi = config_.home_network}); // type 2
    m.remove(kServedUser);
    m.remove(resip::h_PAccessNetworkInfos); // step 14
    m.remove(kPreferredService);
    m.remove(kRelayedCharge);
    m.remove(resip::h_Routes);
    add_sip_identity(m); // step 9
    const auto token = record(m, *binding, impu);
    const auto routes = token ? m.header(resip::h_RecordRoutes).size() : 0;

    const auto index = next_icscf_;
    way.send = [this, next = icscfs_[index % icscfs_.size()]](Message out) {
        sip_.send_to(std::move(out), next);
    };
    way.edit = [this, token, routes, received, index](resip::SipMessage& response) {
        if (!response.isFromWire() && next_icscf_ == index) {
            ++next_icscf_; // the next request goes to another I-CSCF
        }
        set_vector(response, received, config_.home_network); // type 1
        response.remove(kRelayedCharge);
        if (token) {
            ims_sip::set_own_route(response, routes, own_route(*token));
            if (const auto it = dialogs_.find(*token); it != dialogs_.end()) {
                it->second.dialog.answered(response);
            }
        }
    };
    if (token) {
        way.answered = [this, token = *token, count = way.answered](int code) {
            if (code >= 300) {
                dialogs_.erase(token);
            }
            count(code);
        };
    }
    return 0;
}

// 5.4.3.3: a request for a served user.
int Calls::terminating(resip::SipMessage& m, Way& way) {
    auto& target = m.header(resip::h_RequestLine).uri();
    target.remove(kReselection);
    const auto impu = ims_sip::public_identity(target);
    if (impu.empty()) {
        return 416;
    }
    const auto binding = contact_of(impu);
    if (!binding) {
        return 480;
    }
    if (std::ranges::any_of(binding->profile.identities,
                            [&](const auto& id) { return id.uri == impu && id.barred; })) {
        return 404;
    }
    const auto received = vector_of(m);
    set_vector(m, {.icid = received.icid, .orig_ioi = config_.home_network}); // step 7: type 1
    m.remove(kServedUser);                                                    // step 13A
    m.remove(kUserDatabase);
    m.remove(kRelayedCharge);
    m.header(resip::h_PCalledPartyId) = resip::NameAddr(target); // step 10 c
    target = binding->contact.uri();
    m.remove(resip::h_Routes);
    for (const auto& hop : binding->path) {
        m.header(resip::h_Routes).push_back(hop);
    }
    const auto token = record(m, *binding, impu);
    const auto routes = token ? m.header(resip::h_RecordRoutes).size() : 0;
    way.edit = [this, token, routes, received](resip::SipMessage& response) {
        auto& status = response.header(resip::h_StatusLine);
        if (status.statusCode() == 404 || status.statusCode() == 408 ||
            status.statusCode() == 504) { // the P-CSCF cannot reach the UE
            status.statusCode() = 480;
            status.reason() = "Temporarily Unavailable";
        }
        set_vector(response, received, config_.home_network); // type 2
        response.remove(kRelayedCharge);
        add_sip_identity(response);
        if (token) {
            ims_sip::set_own_route(response, routes, own_route(*token));
            if (const auto it = dialogs_.find(*token); it != dialogs_.end()) {
                it->second.dialog.answered(response);
            }
        }
    };
    if (token) {
        way.answered = [this, token = *token, count = way.answered](int code) {
            if (code >= 300) {
                dialogs_.erase(token);
            }
            count(code);
        };
    }
    return 0;
}

// The contact of a registered user to use, among those of every private identity that has it.
std::optional<Binding> Calls::contact_of(const std::string& impu) const {
    std::optional<Binding> best;
    const auto rank = [](const Binding& b) {
        const auto q =
            b.contact.exists(resip::p_q) ? static_cast<int>(b.contact.param(resip::p_q)) : 1000;
        return std::tuple(q, b.expires_at);
    };
    for (const auto& impi : registrar_.impis_of(impu)) {
        for (auto& set : registrar_.sets_of(impi)) {
            const bool has = std::ranges::any_of(set.profile.identities,
                                                 [&](const auto& id) { return id.uri == impu; });
            if (has && set.expires_at > now_() && (!best || rank(set) > rank(*best))) {
                best = std::move(set);
            }
        }
    }
    return best;
}

// Steps 13 and 16 (5.4.3.2), 11 and 13 (5.4.3.3). nullopt if the request makes no dialog.
std::optional<std::string>
Calls::record(resip::SipMessage& m, const Binding& binding, const std::string& impu) {
    if (!makes_dialog(m)) {
        return std::nullopt;
    }
    auto token = sbi_core::generate_uuid_v4();
    m.header(resip::h_RecordRoutes).push_front(own_route(token));
    dialogs_.emplace(token,
                     Entry{.dialog = ims_sip::Dialog(m),
                           .impi = binding.impi,
                           .contact_id = binding.contact_id,
                           .impu = impu,
                           .call = m.method() == resip::INVITE,
                           .released = std::nullopt});
    return token;
}

// 5.4.3.2 step 9 b: beside a telephone number also a SIP URI.
void Calls::add_sip_identity(resip::SipMessage& m) const {
    if (!m.exists(resip::h_PAssertedIdentities) ||
        m.header(resip::h_PAssertedIdentities).size() != 1) {
        return;
    }
    const auto only = m.header(resip::h_PAssertedIdentities).front();
    if (only.uri().scheme() != "tel" || !text(only.uri().user()).starts_with('+')) {
        return;
    }
    resip::NameAddr added(
        resip::Uri("sip:" + only.uri().user() + "@" + resip::Data(config_.home_network)));
    added.uri().param(resip::p_user) = "phone";
    added.displayName() = only.displayName();
    m.header(resip::h_PAssertedIdentities).push_back(added);
}

std::optional<std::string> Calls::take_own_route(resip::SipMessage& m) const {
    if (!m.exists(resip::h_Routes) || m.header(resip::h_Routes).empty()) {
        return std::nullopt;
    }
    const auto port = [](const resip::Uri& uri) { return uri.port() == 0 ? 5060 : uri.port(); };
    const auto& top = m.header(resip::h_Routes).front().uri();
    if (std::ranges::none_of(own_, [&](const resip::Uri& own) {
            return isEqualNoCase(own.host(), top.host()) && port(own) == port(top);
        })) {
        return std::nullopt;
    }
    auto user = text(top.user());
    m.header(resip::h_Routes).pop_front();
    return user;
}

resip::NameAddr Calls::own_route(const std::string& token) const {
    resip::NameAddr route{resip::Uri(resip::Data(config_.route_uri))};
    route.uri().user() = resip::Data(token);
    route.uri().param(resip::p_lr);
    return route;
}

// ---- Release ------------------------------------------------------------------------------------

std::size_t Calls::changed(const Change& change) {
    const std::scoped_lock lock(mutex_);
    const auto left = registrar_.sets_of(change.impi);
    const auto has = [](const Binding& set, const Entry& entry) {
        return set.contact_id == entry.contact_id &&
               std::ranges::any_of(set.profile.identities,
                                   [&](const PublicIdentity& id) { return id.uri == entry.impu; });
    };
    std::vector<std::string> over; // ending a call that is being set up changes dialogs_
    for (const auto& [token, entry] : dialogs_) {
        if (entry.impi == change.impi && !entry.released &&
            std::ranges::any_of(change.ended,
                                [&](const auto& ended) { return has(ended.first, entry); }) &&
            std::ranges::none_of(left, [&](const Binding& set) { return has(set, entry); })) {
            over.push_back(token);
        }
    }
    const auto reason = ims_sip::sip_reason(480, "Registration ended");
    std::size_t count = 0;
    for (const auto& token : over) {
        auto& entry = dialogs_.at(token);
        entry.released = now_();
        if (!entry.call) {
            continue;
        }
        ++count;
        if (entry.dialog.confirmed()) { // 5.4.5.1.2
            for (const auto party : {Party::kCallee, Party::kCaller}) {
                sip_.send(entry.dialog.make_bye(party, reason));
            }
        } else { // 5.4.5.1.1
            resip::Tokens reasons;
            reasons.push_back(reason);
            relay_.abort(resip::Data(entry.dialog.invite_id()), 480, reasons);
        }
    }
    return count;
}

void Calls::tick() {
    const std::scoped_lock lock(mutex_);
    const auto now = now_();
    if (now < next_sweep_) {
        return;
    }
    next_sweep_ = now + 1s;
    relay_.tick();
    std::erase_if(dialogs_, [&](const auto& item) {
        return item.second.released && *item.second.released + kAfterRelease <= now;
    });
}

} // namespace scscf
