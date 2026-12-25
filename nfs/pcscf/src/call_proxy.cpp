#include "call_proxy.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/ExtensionParameter.hxx>
#include <rutil/BaseException.hxx>
#include <utility>
#include <vector>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace pcscf {
namespace {

using Party = ims_sip::Dialog::Party;

const resip::Data kSecAgree("sec-agree");
const resip::ExtensionParameter kNetworkProvided("network-provided");

// Headers a UE may not set and does not see (TS 24.229 4.4).
const std::array<resip::ExtensionHeader, 8> kInternal{
    resip::ExtensionHeader("P-Profile-Key"),
    resip::ExtensionHeader("P-Served-User"),
    resip::ExtensionHeader("P-User-Database"),
    resip::ExtensionHeader("P-Asserted-Service"),
    resip::ExtensionHeader("Relayed-Charge"),
    resip::ExtensionHeader("Restoration-Info"),
    resip::ExtensionHeader("Attestation-Info"),
    resip::ExtensionHeader("Origination-Id"),
};

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

void drop(resip::Tokens& header, const resip::Data& option) {
    for (auto it = header.begin(); it != header.end();) {
        it = isEqualNoCase(it->value(), option) ? header.erase(it) : std::next(it);
    }
}

void remove_internal(resip::SipMessage& m) {
    for (const auto& header : kInternal) {
        m.remove(header);
    }
    m.remove(resip::h_PChargingVector);
    m.remove(resip::h_PChargingFunctionAddresses);
}

void scrub_from_ue(resip::SipMessage& m) {
    remove_internal(m);
    m.remove(resip::ExtensionHeader("Feature-Caps"));
    m.remove(resip::h_PAssertedIdentities);
    if (m.isRequest()) {
        m.remove(resip::h_PCalledPartyId);
    }
    if (m.exists(resip::h_PAccessNetworkInfos)) {
        auto& values = m.header(resip::h_PAccessNetworkInfos);
        for (auto it = values.begin(); it != values.end();) {
            it = it->exists(kNetworkProvided) ? values.erase(it) : std::next(it);
        }
    }
}

// The UE is outside the trust domain (RFC 3325 7).
// The Request-URI of a request to a phone is the contact it gave.
bool tcp_target(const resip::SipMessage& m) {
    const auto& uri = m.header(resip::h_RequestLine).uri();
    return uri.exists(resip::p_transport) && isEqualNoCase(uri.param(resip::p_transport), "tcp");
}

bool came_over_tcp(const resip::SipMessage& m) {
    return m.exists(resip::h_Vias) && !m.header(resip::h_Vias).empty() &&
           isEqualNoCase(m.header(resip::h_Vias).front().transport(), "tcp");
}

void scrub_to_ue(resip::SipMessage& m) {
    remove_internal(m);
    if (!m.exists(resip::h_Privacies)) {
        return;
    }
    for (const auto& privacy : m.header(resip::h_Privacies)) {
        if (std::ranges::any_of(privacy.value(),
                                [](const resip::Data& v) { return isEqualNoCase(v, "id"); })) {
            m.remove(resip::h_PAssertedIdentities);
            return;
        }
    }
}

bool makes_dialog(const resip::SipMessage& request) {
    return request.method() == resip::INVITE || request.method() == resip::SUBSCRIBE ||
           request.method() == resip::REFER;
}

bool refreshes_target(const resip::SipMessage& request) {
    return makes_dialog(request) || request.method() == resip::UPDATE ||
           request.method() == resip::NOTIFY;
}

bool in_dialog(const resip::SipMessage& request) {
    return request.header(resip::h_To).exists(resip::p_tag);
}

bool outbound(const resip::SipMessage& request) { // RFC 5626
    return request.exists(resip::h_Contacts) && !request.header(resip::h_Contacts).empty() &&
           !request.header(resip::h_Contacts).front().isAllContacts() &&
           request.header(resip::h_Contacts).front().uri().exists(resip::p_ob);
}

// 5.2.6.3.1: a UE may name a tel identity as "sip:+...;user=phone".
std::string registered_form(const resip::Uri& uri) {
    const auto user = text(uri.user());
    if (user.starts_with('+') && uri.exists(resip::p_user) &&
        isEqualNoCase(uri.param(resip::p_user), "phone")) {
        return "tel:" + user;
    }
    return ims_sip::public_identity(uri);
}

void set_charging_vector(resip::SipMessage& m,
                         const std::string& icid,
                         const std::string& orig_ioi,
                         const std::string& term_ioi) {
    auto vector = ims_sip::make_charging_vector(icid, "", orig_ioi);
    if (!vector) {
        m.remove(resip::h_PChargingVector);
        return;
    }
    if (!term_ioi.empty()) {
        vector->param(resip::p_termIoi) = resip::Data(term_ioi);
    }
    m.header(resip::h_PChargingVector) = *vector;
}

} // namespace

CallProxy::CallProxy(CallConfig config,
                     RegisterProxy& registers,
                     Sip& sip,
                     Answered answered,
                     ims_sip::Relay::Now now)
    : config_(std::move(config)), registers_(registers), sip_(sip), answered_(std::move(answered)),
      now_(now), core_(resip::Data(config_.core_uri)),
      relay_({.max_transactions = config_.max_transactions}, std::move(now)) {
    gm_.scheme() = "sip";
    gm_.host() = resip::Data(config_.protected_address);
    gm_.port() = config_.protected_port;
}

std::size_t CallProxy::dialogs() const {
    const std::scoped_lock lock(mutex_);
    return dialogs_.size();
}

void CallProxy::count(const resip::SipMessage& request, int code) const {
    if (answered_) {
        answered_(text(request.methodStr()), code);
    }
}

void CallProxy::refuse(const resip::SipMessage& request, int code, bool to_ue) {
    if (request.method() == resip::ACK) {
        return;
    }
    auto response = ims_sip::make_answer(request, code);
    if (to_ue) {
        sip_.to_ue(std::move(response));
    } else {
        sip_.to_core(std::move(response));
    }
    count(request, code);
}

// ---- From the UE --------------------------------------------------------------------------------

void CallProxy::from_ue(Message message) {
    const std::scoped_lock lock(mutex_);
    try {
        if (message->isResponse()) {
            relay_.response(*message);
            return;
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP response not understood: {}", error.getMessage().c_str());
        return;
    }
    auto& m = *message;
    const auto source = ims_sip::source_of(m);
    int refusal = 0;
    Way way;
    try {
        const auto sender = source.local_port == config_.protected_port
                                ? registers_.sender(source.ip, source.port)
                                : std::nullopt;
        if (!sender) {
            return refuse(m, 403, true); // 33.203 7.1: only a REGISTER may come unprotected
        }
        if (m.method() == resip::CANCEL) {
            return refuse(m, relay_.cancel(m) ? 200 : 481, true);
        }
        // Security-Verify comes with every request (TS 24.229 5.1.1.5.1), for us alone.
        if (m.exists(resip::h_SecurityVerifies)) {
            if (parse_mechanisms(m.header(resip::h_SecurityVerifies)) != sender->server_list) {
                return refuse(m, 494, true);
            }
            m.remove(resip::h_SecurityVerifies);
        }
        m.remove(resip::h_SecurityClients);
        if (m.exists(resip::h_Requires)) {
            drop(m.header(resip::h_Requires), kSecAgree);
            if (m.header(resip::h_Requires).empty()) {
                m.remove(resip::h_Requires);
            }
        }
        if (m.exists(resip::h_ProxyRequires)) {
            drop(m.header(resip::h_ProxyRequires), kSecAgree);
            if (m.header(resip::h_ProxyRequires).empty()) {
                m.remove(resip::h_ProxyRequires);
            }
        }
        refusal = ims_sip::check_hop(m);
        if (refusal == 0) {
            scrub_from_ue(m);
            way.send = [this](Message out) { sip_.route_to_core(std::move(out)); };
            way.respond = [this](Message out) { sip_.to_ue(std::move(out)); };
            way.cancel = [this](const resip::Data& branch, const resip::Tokens* reasons) {
                sip_.cancel_to_core(branch, reasons);
            };
            refusal = in_dialog(m) ? originating_in_dialog(m, sender->ue, way)
                                   : originating(m, sender->ue, way);
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP request not understood: {}", error.getMessage().c_str());
        refusal = 400;
    }
    if (refusal != 0) {
        return refuse(m, refusal, true);
    }
    if (m.method() == resip::ACK) {
        return ims_sip::Relay::forward_ack(std::move(message), way);
    }
    const resip::SipMessage received(m);
    if (!relay_.forward(std::move(message), std::move(way))) {
        refuse(received, 503, true);
    }
}

// 5.2.6.3.3, 5.2.6.3.7 and 5.2.6.3.11. Returns the code to refuse with, or 0.
int CallProxy::originating(resip::SipMessage& m, const UeRef& ue, Way& way) {
    if (m.method() == resip::ACK || m.method() == resip::BYE || m.method() == resip::PRACK ||
        m.method() == resip::UPDATE) {
        return 403; // in no dialog of this UE
    }
    const auto registration = registers_.registration(ue.impi, ue.ip);
    if (!registration || registration->identities.empty()) {
        return 403;
    }
    if (registration->service_route.empty()) {
        return 500;
    }
    if (makes_dialog(m) && dialogs_.size() >= config_.max_dialogs) {
        return 503;
    }

    // 5.2.6.3.1: the identities the UE asks for, if they are its own, or else its default one.
    resip::NameAddrs asserted;
    const auto find = [&](const std::string& identity) -> const resip::NameAddr* {
        for (const auto& [impu, known] : registration->identities) {
            for (const auto& candidate : known.associated) {
                if (ims_sip::public_identity(candidate.uri()) == identity) {
                    return &candidate;
                }
            }
        }
        return nullptr;
    };
    if (m.exists(resip::h_PPreferredIdentities)) {
        for (const auto& preferred : m.header(resip::h_PPreferredIdentities)) {
            const auto* known = find(registered_form(preferred.uri()));
            if (known != nullptr && asserted.size() < 2) {
                asserted.push_back(*known);
            }
        }
        m.remove(resip::h_PPreferredIdentities);
    }
    if (asserted.empty()) {
        for (const auto& [impu, known] : registration->identities) {
            if (!known.associated.empty()) {
                asserted.push_back(known.associated.front());
                break;
            }
        }
    }
    if (asserted.empty()) {
        return 403;
    }
    m.header(resip::h_PAssertedIdentities) = asserted;

    // Step 2 ii b: whatever the UE put there.
    m.header(resip::h_Routes) = registration->service_route;
    const auto icid = sbi_core::generate_uuid_v4();
    set_charging_vector(m, icid, config_.network, "");

    std::size_t routes = 0;
    std::string token;
    std::optional<std::string> offer;
    if (makes_dialog(m)) {
        token = sbi_core::generate_uuid_v4();
        m.header(resip::h_RecordRoutes).push_front(own_route(core_, token, outbound(m)));
        routes = m.header(resip::h_RecordRoutes).size();
        Entry entry(m, ue, Party::kCaller);
        entry.icid = icid;
        dialogs_.emplace(token, std::move(entry));
        offer = offered(token, m);
        track(token, m, way);
    }
    way.edit = [this, routes, token, offer, ob = outbound(m), tcp = came_over_tcp(m)](
                   resip::SipMessage& response) {
        if (const auto it = dialogs_.find(token); it != dialogs_.end()) {
            it->second.dialog.answered(response);
        }
        answered(token, response, Party::kCallee, offer);
        ims_sip::set_own_route(response, routes, gm_route(token, ob, tcp));
        scrub_to_ue(response);
    };
    return 0;
}

// 5.2.6.3.5 and 5.2.6.3.9.
int CallProxy::originating_in_dialog(resip::SipMessage& m, const UeRef& ue, Way& way) {
    const auto token = take_own_route(m, gm_);
    const auto found = token ? dialogs_.find(*token) : dialogs_.end();
    if (found == dialogs_.end() || found->second.ue != ue ||
        found->second.dialog.sender_of(m) != found->second.ue_party) {
        return 403;
    }
    auto& entry = found->second;
    const auto peer = other(entry);
    entry.dialog.requested(m);
    const auto offer = offered(*token, m);
    m.remove(resip::h_PPreferredIdentities);
    m.remove(resip::h_Routes); // step 2 b
    if (!entry.dialog.route_to(peer).empty()) {
        m.header(resip::h_Routes) = entry.dialog.route_to(peer);
    }
    set_charging_vector(m, entry.icid, config_.network, "");
    std::size_t routes = 0;
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(own_route(core_, *token, outbound(m)));
        routes = m.header(resip::h_RecordRoutes).size();
    }
    track(*token, m, way);
    way.edit =
        [this, routes, token = *token, offer, peer, ob = outbound(m), tcp = came_over_tcp(m)](
            resip::SipMessage& response) {
            answered(token, response, peer, offer);
            ims_sip::set_own_route(response, routes, gm_route(token, ob, tcp));
            scrub_to_ue(response);
        };
    return 0;
}

// ---- Towards the UE -----------------------------------------------------------------------------

bool CallProxy::response_from_core(const resip::SipMessage& response) {
    const std::scoped_lock lock(mutex_);
    try {
        return relay_.response(response);
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP response not understood: {}", error.getMessage().c_str());
        return true;
    }
}

void CallProxy::from_core(Message message, bool trusted) {
    const std::scoped_lock lock(mutex_);
    auto& m = *message;
    if (!trusted) {
        return refuse(m, 403, false);
    }
    int refusal = 0;
    Way way;
    try {
        if (m.method() == resip::CANCEL) {
            return refuse(m, relay_.cancel(m) ? 200 : 481, false);
        }
        refusal = ims_sip::check_hop(m);
        if (refusal == 0) {
            way.respond = [this](Message out) { sip_.to_core(std::move(out)); };
            refusal = terminating(m, way);
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP request not understood: {}", error.getMessage().c_str());
        refusal = 400;
    }
    if (refusal != 0) {
        return refuse(m, refusal, false);
    }
    if (m.method() == resip::ACK) {
        return ims_sip::Relay::forward_ack(std::move(message), way);
    }
    const resip::SipMessage received(m);
    if (!relay_.forward(std::move(message), std::move(way))) {
        refuse(received, 503, false);
    }
}

// 5.2.6.4.3 and 5.2.6.4.7.
int CallProxy::terminating(resip::SipMessage& m, Way& way) {
    const auto token = take_own_route(m, core_);
    if (in_dialog(m)) {
        return token ? terminating_in_dialog(m, *token, way) : 481;
    }
    const auto ue = token ? registers_.by_flow_token(*token) : std::nullopt;
    if (!ue || m.method() == resip::ACK) {
        return 404; // also what HSS-based P-CSCF restoration wants (5.2.6.4.1)
    }
    if (makes_dialog(m) && dialogs_.size() >= config_.max_dialogs) {
        return 503;
    }
    std::string icid;
    std::string orig_ioi;
    if (m.exists(resip::h_PChargingVector)) {
        const auto& vector = m.header(resip::h_PChargingVector);
        icid = ims_sip::icid_value(vector).value_or("");
        orig_ioi = vector.exists(resip::p_origIoi) ? text(vector.param(resip::p_origIoi)) : "";
    }
    std::optional<resip::NameAddr> called;
    if (m.exists(resip::h_PCalledPartyId)) {
        called = m.header(resip::h_PCalledPartyId);
        called->remove(resip::p_tag);
    }
    resip::NameAddrs record;
    std::string own_token;
    if (makes_dialog(m)) {
        own_token = sbi_core::generate_uuid_v4();
        m.header(resip::h_RecordRoutes).push_front(gm_route(own_token, true, tcp_target(m)));
        record = m.header(resip::h_RecordRoutes);
        Entry entry(m, *ue, Party::kCallee);
        entry.icid = icid;
        entry.orig_ioi = orig_ioi;
        dialogs_.emplace(own_token, std::move(entry));
    }
    scrub_to_ue(m);
    if (const int refusal = send_to_ue(m, *ue, way); refusal != 0) {
        end(own_token);
        return refusal;
    }
    std::optional<std::string> offer;
    if (!own_token.empty()) {
        offer = offered(own_token, m);
        track(own_token, m, way);
    }
    way.edit = [this, record, own_token, called, icid, orig_ioi, offer](
                   resip::SipMessage& response) mutable { // 5.2.6.4.4
        const int code = response.header(resip::h_StatusLine).statusCode();
        scrub_from_ue(response);
        response.remove(resip::h_PPreferredIdentities);
        if (called && code < 300) {
            response.header(resip::h_PAssertedIdentities).push_back(*called);
        }
        set_charging_vector(response, icid, orig_ioi, config_.network);
        response.remove(resip::h_RecordRoutes);
        if (!record.empty() && code < 300) { // step 3 b: whatever the UE put there
            record.front() = own_route(core_, own_token, true);
            response.header(resip::h_RecordRoutes) = record;
        }
        if (const auto it = dialogs_.find(own_token); it != dialogs_.end()) {
            it->second.dialog.answered(response);
        }
        answered(own_token, response, Party::kCallee, offer);
    };
    return 0;
}

// 5.2.6.4.5 and 5.2.6.4.9.
int CallProxy::terminating_in_dialog(resip::SipMessage& m, const std::string& token, Way& way) {
    const auto found = dialogs_.find(token);
    if (found == dialogs_.end() || found->second.dialog.sender_of(m) == found->second.ue_party) {
        return 481;
    }
    auto& entry = found->second;
    entry.dialog.requested(m);
    const auto icid = entry.icid;
    std::string orig_ioi;
    if (m.exists(resip::h_PChargingVector) &&
        m.header(resip::h_PChargingVector).exists(resip::p_origIoi)) {
        orig_ioi = text(m.header(resip::h_PChargingVector).param(resip::p_origIoi));
    }
    resip::NameAddrs record;
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(gm_route(token, true, tcp_target(m)));
        record = m.header(resip::h_RecordRoutes);
    }
    scrub_to_ue(m);
    if (const int refusal = send_to_ue(m, entry.ue, way); refusal != 0) {
        return refusal;
    }
    const auto offer = offered(token, m);
    track(token, m, way);
    way.edit = [this, record, token, icid, orig_ioi, offer, party = entry.ue_party](
                   resip::SipMessage& response) mutable {
        scrub_from_ue(response);
        answered(token, response, party, offer);
        response.remove(resip::h_PPreferredIdentities);
        set_charging_vector(response, icid, orig_ioi, config_.network);
        response.remove(resip::h_RecordRoutes);
        if (!record.empty() && response.header(resip::h_StatusLine).statusCode() < 300) {
            record.front() = own_route(core_, token, true);
            response.header(resip::h_RecordRoutes) = record;
        }
    };
    return 0;
}

int CallProxy::send_to_ue(resip::SipMessage& m, const UeRef& ue, Way& way) {
    const auto port = registers_.server_port(ue);
    if (port == 0) {
        return in_dialog(m) ? 481 : 404; // 5.2.8.1.4
    }
    m.remove(resip::h_Routes);
    const bool tcp = tcp_target(m);
    const auto target = ue_target(ue, port, tcp);
    way.send = [this, target](Message out) { sip_.to_ue(std::move(out), target); };
    way.cancel = [this](const resip::Data& branch, const resip::Tokens* reasons) {
        sip_.cancel_to_ue(branch, reasons);
    };
    way.via = ue_via(tcp);
    return 0;
}

// Over the transport of the phone's contact (RFC 3261 19.1.1); TS 33.203 7.1 has both.
resip::Uri CallProxy::ue_target(const UeRef& ue, std::uint16_t port, bool tcp) const {
    resip::Uri target;
    target.scheme() = "sip";
    target.host() = resip::Data(ue.ip);
    target.port() = port;
    target.param(resip::p_transport) = tcp ? "tcp" : "udp";
    return target;
}

// Step 6: answers come to the protected server port, whatever port the request leaves from.
resip::Via CallProxy::ue_via(bool tcp) const {
    resip::Via via;
    via.transport() = tcp ? "TCP" : "UDP";
    via.sentHost() = gm_.host();
    via.sentPort() = gm_.port();
    return via;
}

// ---- Media --------------------------------------------------------------------------------------

Party CallProxy::other(const Entry& entry) const {
    return entry.ue_party == Party::kCaller ? Party::kCallee : Party::kCaller;
}

// What a request says about the call's media. Returns the offer in it.
std::optional<std::string> CallProxy::offered(const std::string& token,
                                              const resip::SipMessage& request) {
    const auto found = dialogs_.find(token);
    if (policy_ == nullptr || found == dialogs_.end() || !found->second.call) {
        return std::nullopt;
    }
    auto& entry = found->second;
    auto offer = entry.media.request(request, entry.dialog.sender_of(request));
    ask_for_qos(token, entry); // the answer may come in a PRACK or an ACK
    return offer;
}

void CallProxy::answered(const std::string& token,
                         const resip::SipMessage& response,
                         Party responder,
                         const std::optional<std::string>& offer) {
    const auto found = dialogs_.find(token);
    if (policy_ != nullptr && found != dialogs_.end() && found->second.call) {
        found->second.media.response(response, responder, offer);
        ask_for_qos(token, found->second);
    }
}

void CallProxy::ask_for_qos(const std::string& token, Entry& entry) {
    const auto agreed = entry.media.take();
    if (!agreed) {
        return;
    }
    const bool caller = entry.ue_party == Party::kCaller;
    auto components = media_components(caller ? agreed->caller : agreed->callee,
                                       caller ? agreed->callee : agreed->caller,
                                       entry.ue.ip);
    if (components.empty() || components == entry.components) {
        return; // also: the 200 repeats the answer of the 183
    }
    entry.components = std::move(components);
    policy_->update(
        token, {.ue_ipv4 = entry.ue.ip, .charging_id = entry.icid, .components = entry.components});
}

bool CallProxy::release(const std::string& call, const std::string& reason, bool ue_reachable) {
    const std::scoped_lock lock(mutex_);
    const auto found = dialogs_.find(call);
    if (found == dialogs_.end()) {
        return false;
    }
    auto& entry = found->second;
    spdlog::info("pcscf: releasing call {}: {}", call, reason);
    const auto unavailable = ims_sip::sip_reason(503, "QoS not available");
    if (!entry.dialog.confirmed()) { // 5.2.8.1.1; ends the dialog with the INVITE
        const auto invite = entry.dialog.invite_id();
        resip::Tokens reasons;
        reasons.push_back(unavailable);
        if (!relay_.abort(invite, 500, reasons)) {
            end(call);
        }
        return true;
    }
    auto bye = entry.dialog.make_bye(other(entry), unavailable);
    set_charging_vector(*bye, entry.icid, config_.network, "");
    sip_.route_to_core(std::move(bye));
    // Not in 5.2.8.1.2, which tells the far end only: a UE that can be reached would keep the call
    // up with nobody at the other end.
    if (const auto port = registers_.server_port(entry.ue); ue_reachable && port != 0) {
        auto to_ue = entry.dialog.make_bye(entry.ue_party, unavailable);
        const bool tcp = tcp_target(*to_ue);
        to_ue->header(resip::h_Vias).front() = ue_via(tcp);
        sip_.to_ue(std::move(to_ue), ue_target(entry.ue, port, tcp));
    }
    end(call);
    return true;
}

// ---- Dialogs ------------------------------------------------------------------------------------

void CallProxy::end(const std::string& token) {
    if (const auto found = dialogs_.find(token); found != dialogs_.end()) {
        if (policy_ != nullptr && found->second.call) {
            policy_->end(token);
        }
        dialogs_.erase(found);
    }
}

// Ends the dialog when this request, or its answer, does.
void CallProxy::track(const std::string& token, const resip::SipMessage& request, Way& way) {
    const bool first = !in_dialog(request);
    const bool bye = request.method() == resip::BYE;
    const bool last_notify =
        request.method() == resip::NOTIFY && request.exists(resip::h_SubscriptionState) &&
        isEqualNoCase(request.header(resip::h_SubscriptionState).value(), "terminated");
    way.answered =
        [this, token, first, bye, last_notify, method = text(request.methodStr())](int code) {
            const auto found = dialogs_.find(token);
            if (found != dialogs_.end()) {
                // A BYE refused with 401 or 407 comes again; 5.2.8.2.
                const bool ended = (first && code >= 300) || (bye && code != 401 && code != 407) ||
                                   (last_notify && !found->second.call);
                if (ended) {
                    end(token);
                }
            }
            if (answered_) {
                answered_(method, code);
            }
        };
}

std::optional<std::string> CallProxy::take_own_route(resip::SipMessage& m,
                                                     const resip::Uri& own) const {
    if (!m.exists(resip::h_Routes) || m.header(resip::h_Routes).empty()) {
        return std::nullopt;
    }
    const auto& top = m.header(resip::h_Routes).front().uri();
    const auto port = [](const resip::Uri& uri) { return uri.port() == 0 ? 5060 : uri.port(); };
    if (!isEqualNoCase(top.host(), own.host()) || port(top) != port(own)) {
        return std::nullopt;
    }
    auto token = text(top.user());
    m.header(resip::h_Routes).pop_front();
    return token;
}

resip::NameAddr
CallProxy::own_route(const resip::Uri& own, const std::string& token, bool outbound) const {
    resip::NameAddr route(own);
    route.uri().user() = resip::Data(token);
    route.uri().param(resip::p_lr);
    if (outbound) {
        route.uri().param(resip::p_ob);
    }
    return route;
}

// A phone on TCP sends its later requests there only if the route says so (RFC 3263 4.1).
resip::NameAddr CallProxy::gm_route(const std::string& token, bool outbound, bool tcp) const {
    auto route = own_route(gm_, token, outbound);
    if (tcp) {
        route.uri().param(resip::p_transport) = "tcp";
    }
    return route;
}

void CallProxy::tick() {
    const std::scoped_lock lock(mutex_);
    if (now_() < next_sweep_) {
        return;
    }
    next_sweep_ = now_() + std::chrono::seconds(1);
    relay_.tick();
    // 5.2.8.1.4: without security associations there is nobody to tell.
    std::vector<std::string> over;
    for (const auto& [token, entry] : dialogs_) {
        if (registers_.server_port(entry.ue) == 0) {
            over.push_back(token);
        }
    }
    for (const auto& token : over) {
        end(token);
    }
}

} // namespace pcscf
