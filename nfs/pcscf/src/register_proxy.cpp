#include "register_proxy.hpp"

#include "sbi_core/uuid.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <rutil/BaseException.hxx>
#include <rutil/DnsUtil.hxx>
#include <stdexcept>
#include <utility>

#include "aka_crypto/hex.hpp"
#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace pcscf {
namespace {

using namespace std::chrono_literals;

const resip::ExtensionParameter kIntegrityProtected("integrity-protected");
const resip::ExtensionParameter kCk("ck");
const resip::ExtensionParameter kIk("ik");
const resip::Data kSecAgree("sec-agree");
const resip::Data kPath("path");

// Headers that only a trusted network element may set (TS 24.229 4.4 and 5.2.1).
const std::array<resip::ExtensionHeader, 3> kNotFromUe{
    resip::ExtensionHeader("Feature-Caps"),
    resip::ExtensionHeader("P-Profile-Key"),
    resip::ExtensionHeader("P-Served-User"),
};

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool lists(const resip::Tokens& header, const resip::Data& option) {
    return std::any_of(header.begin(), header.end(), [&](const resip::Token& token) {
        return isEqualNoCase(token.value(), option);
    });
}

void drop(resip::Tokens& header, const resip::Data& option) {
    for (auto it = header.begin(); it != header.end();) {
        it = isEqualNoCase(it->value(), option) ? header.erase(it) : std::next(it);
    }
}

// The expiry of the contact `uri` in a 200 (OK), 0 if it is not registered any more.
std::chrono::seconds remaining(const resip::SipMessage& ok, const resip::Uri& uri) {
    if (!ok.exists(resip::h_Contacts)) {
        return 0s;
    }
    for (const auto& contact : ok.header(resip::h_Contacts)) {
        if (contact.isAllContacts() || contact.uri().user() != uri.user() ||
            !isEqualNoCase(contact.uri().host(), uri.host()) ||
            contact.uri().port() != uri.port()) {
            continue;
        }
        if (contact.exists(resip::p_expires)) {
            return std::chrono::seconds(contact.param(resip::p_expires));
        }
        return std::chrono::seconds(
            ok.exists(resip::h_Expires) ? ok.header(resip::h_Expires).value() : 0);
    }
    return 0s;
}

} // namespace

struct RegisterProxy::Transaction {
    std::unique_ptr<resip::SipMessage> request; // as received, then as it is to be forwarded
    std::string impi;
    std::string impu;
    std::string ue_ip;
    std::optional<resip::Uri> contact; // nullopt: asks for the bindings, or "*"
    bool all_contacts = false;
    std::uint64_t set = 0; // which protected the request; 0: none did
    bool answers_challenge = false;
    Mechanisms client_list;
    std::optional<Agreement> agreement; // of the offer in this request
    std::size_t first_icscf = 0;
    std::size_t tried = 0;
    resip::Data branch;
    Clock::time_point deadline;
};

RegisterProxy::RegisterProxy(
    RegisterConfig config, Associations& associations, Sip& sip, Answered answered, Now now)
    : config_(std::move(config)), associations_(associations), sip_(sip),
      answered_(std::move(answered)), now_(std::move(now)), token_key_(32) {
    for (const auto& uri : config_.icscfs) {
        icscfs_.emplace_back(resip::Data(uri));
    }
    if (RAND_bytes(token_key_.data(), static_cast<int>(token_key_.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
}

std::optional<Registration> RegisterProxy::registration(const std::string& impi,
                                                        const std::string& ue_ip) const {
    const std::scoped_lock lock(mutex_);
    const auto found = registrations_.find({impi, ue_ip});
    return found == registrations_.end() ? std::nullopt : std::optional(found->second);
}

std::size_t RegisterProxy::registrations() const {
    const std::scoped_lock lock(mutex_);
    return registrations_.size();
}

std::size_t RegisterProxy::security_associations() const {
    const std::scoped_lock lock(mutex_);
    return associations_.size();
}

void RegisterProxy::count(const std::string& method, int code) const {
    if (answered_) {
        answered_(method, code);
    }
}

// ---- From the UE --------------------------------------------------------------------------------

void RegisterProxy::from_ue(std::unique_ptr<resip::SipMessage> message) {
    if (message->isResponse()) {
        return; // nothing is sent to a UE that it would answer
    }
    const std::scoped_lock lock(mutex_);
    try {
        request(std::move(message));
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP message not understood: {}", error.getMessage().c_str());
    }
}

void RegisterProxy::request(std::unique_ptr<resip::SipMessage> message) {
    const auto t = std::make_shared<Transaction>();
    t->request = std::move(message);
    int refusal = 0;
    try {
        refusal = prepare(*t);
    } catch (const resip::BaseException& error) {
        // reSIProcate parses a header when it is first read and throws if it is malformed.
        spdlog::warn("pcscf: SIP request not understood: {}", error.getMessage().c_str());
        refusal = 400;
    }
    if (refusal != 0) {
        return refuse(t, refusal);
    }
    t->first_icscf = first_icscf_;
    forward(t);
}

// Returns the code to refuse with, or 0.
int RegisterProxy::prepare(Transaction& t) {
    auto& m = *t.request;
    const auto source = ims_sip::source_of(m);
    const bool is_protected = source.local_port == config_.protected_port;
    t.ue_ip = source.ip;
    if (is_protected) {
        const auto* set = associations_.find(source.ip, source.port);
        if (set == nullptr) {
            return 403;
        }
        t.set = set->id;
        associations_.used(set->id, now_());
    }
    if (by_branch_.size() >= config_.max_transactions) {
        return 503;
    }
    if (!m.exists(resip::h_MaxForwards)) {
        m.header(resip::h_MaxForwards).value() = 70;
    } else if (m.header(resip::h_MaxForwards).value() == 0) {
        return 483;
    } else {
        --m.header(resip::h_MaxForwards).value();
    }

    t.impu = ims_sip::public_identity(m.header(resip::h_To).uri());
    if (t.impu.empty()) {
        return 400;
    }
    if (m.exists(resip::h_Contacts) && !m.header(resip::h_Contacts).empty()) {
        const auto& contact = m.header(resip::h_Contacts).front();
        t.all_contacts = contact.isAllContacts();
        if (!t.all_contacts) {
            t.contact = contact.uri();
        }
    }
    if (m.exists(resip::h_Authorizations) && !m.header(resip::h_Authorizations).empty()) {
        const auto& auth = m.header(resip::h_Authorizations).front();
        if (auth.exists(resip::p_username)) {
            t.impi = text(auth.param(resip::p_username));
        }
    }
    if (t.impi.empty()) {
        return 403; // GIBA and the like are not supported
    }

    // sec-agree is between the UE and us: the next hop must not see it (RFC 3329).
    const bool sec_agree = m.exists(resip::h_ProxyRequires) && m.exists(resip::h_Requires) &&
                           lists(m.header(resip::h_ProxyRequires), kSecAgree) &&
                           lists(m.header(resip::h_Requires), kSecAgree);
    if (m.exists(resip::h_ProxyRequires)) {
        auto& required = m.header(resip::h_ProxyRequires);
        drop(required, kSecAgree);
        if (!required.empty()) {
            return 420; // RFC 3261 16.3 step 5: what is left is not supported
        }
        m.remove(resip::h_ProxyRequires);
    }
    if (!sec_agree) {
        return 421;
    }
    drop(m.header(resip::h_Requires), kSecAgree);
    const auto offered = m.exists(resip::h_SecurityClients)
                             ? parse_mechanisms(m.header(resip::h_SecurityClients))
                             : Mechanisms{};
    const int refusal = is_protected ? check_protected(t, offered) : check_unprotected(t, offered);
    if (refusal != 0) {
        return refusal;
    }
    m.remove(resip::h_SecurityClients);
    m.remove(resip::h_SecurityVerifies);

    for (auto& auth : m.header(resip::h_Authorizations)) {
        auth.remove(kIntegrityProtected);
    }
    // 5.2.2.2 item 1: over a set still waiting for its answer, only a REGISTER that has one.
    auto& auth = m.header(resip::h_Authorizations).front();
    const bool answered = auth.exists(resip::p_response) && !auth.param(resip::p_response).empty();
    const bool yes = t.set != 0 && (!t.answers_challenge || answered);
    auth.param(kIntegrityProtected) = resip::Data(yes ? "yes" : "no");

    for (const auto& header : kNotFromUe) {
        m.remove(header);
    }
    m.remove(resip::h_Routes);
    m.remove(resip::h_PAssertedIdentities);
    m.remove(resip::h_PChargingFunctionAddresses);
    resip::Uri self{resip::Data(config_.core_uri)};
    self.user() = resip::Data(flow_token(t));
    self.param(resip::p_lr);
    self.param(resip::p_ob); // RFC 5626
    m.remove(resip::h_Paths);
    m.header(resip::h_Paths).push_back(resip::NameAddr(self));
    if (!lists(m.header(resip::h_Requires), kPath)) {
        m.header(resip::h_Requires).push_back(resip::Token(kPath));
    }
    m.remove(resip::h_PVisitedNetworkIDs);
    m.header(resip::h_PVisitedNetworkIDs)
        .push_back(resip::TokenOrQuotedStringCategory(resip::Data(config_.visited_network), true));
    m.header(resip::h_PChargingVector) =
        *ims_sip::make_charging_vector(sbi_core::generate_uuid_v4(), "", config_.network);
    return 0;
}

// 5.2.2.2 item 2.
int RegisterProxy::check_unprotected(Transaction& t, const Mechanisms& offered) {
    if (offered.empty()) {
        return 400;
    }
    t.agreement = agree(config_.algorithms, offered);
    if (!t.agreement) {
        return 488; // 33.203 7.3.2.1
    }
    if (!associations_.acceptable(t.impi, t.ue_ip, t.agreement->ue)) {
        return 400; // 33.203 7.1 rule 3
    }
    t.client_list = offered;
    auto& via = t.request->header(resip::h_Vias).front();
    via.param(resip::p_received) = resip::Data(t.ue_ip);
    if (via.exists(resip::p_rport)) {
        via.param(resip::p_rport).port() = t.request->getSource().getPort();
    }
    return 0;
}

// 5.2.2.2 item 3.
int RegisterProxy::check_protected(Transaction& t, const Mechanisms& offered) {
    auto& m = *t.request;
    const auto& set = *associations_.find(t.set);
    if (set.impi != t.impi) {
        return 403;
    }
    // 33.203 7.1 rule 2. Compared as addresses: an IPv6 one can be written in several ways.
    auto host = text(m.header(resip::h_Vias).front().sentHost());
    if (host.starts_with('[') && host.ends_with(']')) {
        host = host.substr(1, host.size() - 2);
    }
    const resip::Data literal(host);
    const bool v4 = m.getSource().ipVersion() == resip::V4;
    if (!(v4 ? resip::DnsUtil::isIpV4Address(literal) : resip::DnsUtil::isIpV6Address(literal)) ||
        text(resip::Tuple::inet_ntop(
            resip::Tuple(literal, 0, v4 ? resip::V4 : resip::V6, resip::UDP))) != t.ue_ip) {
        return 400;
    }
    if (set.state == SaSet::State::kTemporary) {
        if (offered.empty() || !m.exists(resip::h_SecurityVerifies)) {
            return 400;
        }
        if (offered != set.client_list ||
            parse_mechanisms(m.header(resip::h_SecurityVerifies)) != set.server_list) {
            spdlog::warn("pcscf: the security agreement of a UE was changed on its way");
            return 494; // RFC 3329: Security Agreement Required
        }
        t.answers_challenge = true;
        return 0;
    }
    t.agreement = agree(config_.algorithms, offered);
    if (!t.agreement) {
        return offered.empty() ? 400 : 488;
    }
    // 33.203 7.4: new client port, same server port.
    if (t.agreement->ue.port_server != set.ue.port_server ||
        !associations_.acceptable(t.impi, t.ue_ip, t.agreement->ue)) {
        return 400;
    }
    t.client_list = offered;
    return 0;
}

// 5.2.2.1 item 1: one value for a registration from its first REGISTER to its last, and one that
// nobody else can guess, as it names the UE in requests from the core. Being in a Path entry, it
// also marks the terminating direction.
std::string RegisterProxy::flow_token(const Transaction& t) const {
    const auto port =
        t.agreement ? t.agreement->ue.port_server : associations_.find(t.set)->ue.port_server;
    const auto flow = t.impi + '\n' + t.impu + '\n' + t.ue_ip + '\n' + std::to_string(port);
    std::array<std::uint8_t, EVP_MAX_MD_SIZE> mac{};
    unsigned int size = 0;
    HMAC(EVP_sha256(),
         token_key_.data(),
         static_cast<int>(token_key_.size()),
         reinterpret_cast<const unsigned char*>(flow.data()),
         flow.size(),
         mac.data(),
         &size);
    return aka_crypto::to_hex(std::vector<std::uint8_t>(mac.begin(), mac.begin() + 16));
}

// ---- Towards the I-CSCF -------------------------------------------------------------------------

void RegisterProxy::forward(const Ref& t) {
    if (t->tried >= icscfs_.size()) {
        return refuse(t, 504);
    }
    const auto& next = icscfs_[(t->first_icscf + t->tried) % icscfs_.size()];
    ++t->tried;
    auto message = std::make_unique<resip::SipMessage>(*t->request);
    const resip::Via via; // has a new branch; the stack fills in the address
    message->header(resip::h_Vias).push_front(via);
    t->branch = via.param(resip::p_branch).getTransactionId();
    t->deadline = now_() + config_.response_timeout;
    by_branch_[t->branch] = t;
    sip_.to_core(std::move(message), next);
}

void RegisterProxy::from_core(const resip::SipMessage& message) {
    const std::scoped_lock lock(mutex_);
    try {
        response(message);
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SIP message not understood: {}", error.getMessage().c_str());
    }
}

void RegisterProxy::response(const resip::SipMessage& message) {
    const auto found = by_branch_.find(
        message.header(resip::h_Vias).front().param(resip::p_branch).getTransactionId());
    const int code = message.header(resip::h_StatusLine).statusCode();
    if (found == by_branch_.end() || code < 200) {
        return;
    }
    const Ref t = found->second;
    by_branch_.erase(found);
    // The stack makes a 408 or 503 itself when nobody answers or nothing can be sent.
    if (!message.isFromWire() || code / 100 == 3 || code == 480) {
        spdlog::warn("pcscf: an I-CSCF did not take a REGISTER ({})", code);
        if (!message.isFromWire() && first_icscf_ == t->first_icscf) {
            ++first_icscf_; // the next REGISTER starts with another one
        }
        return forward(t);
    }
    auto out = std::make_unique<resip::SipMessage>(message);
    out->header(resip::h_Vias).pop_front();
    try {
        if (code == 401) {
            return challenged(t, std::move(out));
        }
        if (code / 100 == 2) {
            succeeded(t, *out);
        } else if (t->answers_challenge) {
            associations_.wind_down(t->set, now_()); // 33.203 7.3.1.1
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: answer to a REGISTER not understood: {}", error.getMessage().c_str());
        return refuse(t, 500);
    }
    pass_back(std::move(out));
}

void RegisterProxy::challenged(const Ref& t, std::unique_ptr<resip::SipMessage> message) {
    if (t->answers_challenge) {
        associations_.wind_down(t->set, now_());
        return refuse(t, 403);
    }
    std::optional<Key128> ck;
    std::optional<Key128> ik;
    if (message->exists(resip::h_WWWAuthenticates)) {
        for (auto& auth : message->header(resip::h_WWWAuthenticates)) {
            if (auth.exists(kCk) && auth.exists(kIk)) {
                ck = aka_crypto::from_hex<16>(text(auth.param(kCk)));
                ik = aka_crypto::from_hex<16>(text(auth.param(kIk)));
            }
            auth.remove(kCk);
            auth.remove(kIk);
        }
    }
    if (!ck || !ik) {
        spdlog::error("pcscf: the S-CSCF challenged a UE without giving CK and IK");
        return refuse(t, 500); // 5.2.2.2: not passed on
    }
    const auto* set = associations_.challenge({.impi = t->impi,
                                               .ue_ip = t->ue_ip,
                                               .client_list = t->client_list,
                                               .agreement = *t->agreement,
                                               .initiator = t->set,
                                               .ck = *ck,
                                               .ik = *ik},
                                              now_());
    if (set == nullptr) {
        spdlog::error("pcscf: no security associations set up for a UE");
        return refuse(t, 503);
    }
    message->remove(resip::h_SecurityServers);
    for (const auto& mechanism : set->server_list) {
        message->header(resip::h_SecurityServers).push_back(to_token(mechanism));
    }
    pass_back(std::move(message));
}

// A 200 (OK): 5.2.2.1, 5.2.2.2 and, if the contact is gone, 5.2.5.1.
void RegisterProxy::succeeded(const Ref& t, const resip::SipMessage& message) {
    const auto now = now_();
    const Ue ue{t->impi, t->ue_ip};
    const auto life = t->contact ? remaining(message, *t->contact) : 0s;
    const auto known = registrations_.find(ue);

    if (life > 0s) {
        auto& registration = registrations_[ue];
        const auto contact = text(t->contact->toString());
        if (registration.contact != contact) {
            for (const auto& [impu, identity] : registration.identities) {
                forget(identity);
            }
            registration = {};
            registration.contact = contact;
        }
        registration.flow_token = text(t->request->header(resip::h_Paths).front().uri().user());
        auto& identity = registration.identities[t->impu];
        identity.expires = now + life;
        forget(identity);
        identity.flow_token = registration.flow_token;
        by_token_[identity.flow_token] = ue;
        identity.associated.clear();
        if (message.exists(resip::h_PAssociatedUris)) {
            identity.associated = message.header(resip::h_PAssociatedUris);
        }
        registration.service_route.clear();
        if (message.exists(resip::h_ServiceRoutes)) {
            registration.service_route = message.header(resip::h_ServiceRoutes);
        }
        registration.charging_functions.clear();
        if (message.exists(resip::h_PChargingFunctionAddresses)) {
            registration.charging_functions =
                text(resip::Data::from(message.header(resip::h_PChargingFunctionAddresses)));
        }
        if (message.exists(resip::h_PChargingVector) &&
            message.header(resip::h_PChargingVector).exists(resip::p_termIoi)) {
            registration.home_network =
                text(message.header(resip::h_PChargingVector).param(resip::p_termIoi));
        }
    } else if (known != registrations_.end() && (t->contact || t->all_contacts)) {
        if (const auto gone = known->second.identities.find(t->impu);
            gone != known->second.identities.end()) {
            forget(gone->second);
            known->second.identities.erase(gone);
        }
        if (known->second.identities.empty()) {
            registrations_.erase(known);
        }
    }

    const auto left = registrations_.find(ue);
    auto longest = 0s;
    if (left != registrations_.end()) {
        for (const auto& [impu, identity] : left->second.identities) {
            longest =
                std::max(longest, std::chrono::ceil<std::chrono::seconds>(identity.expires - now));
        }
    }
    associations_.registered(t->set, longest, now);
    if (left == registrations_.end()) { // after this transaction: its answer is still protected
        associations_.wind_down(t->impi, t->ue_ip, now);
    } else if (life > 0s && registered_) {
        registered_(t->impi, left->second, longest);
    }
}

void RegisterProxy::forget(const Registration::Identity& identity) {
    by_token_.erase(identity.flow_token);
}

// 5.2.5.2.
void RegisterProxy::ended_by_network(const std::string& impi,
                                     const std::vector<EndedIdentity>& ended) {
    const std::scoped_lock lock(mutex_);
    const auto now = now_();
    for (auto it = registrations_.lower_bound({impi, ""});
         it != registrations_.end() && it->first.first == impi;) {
        auto& registration = it->second;
        for (const auto& [impu, contact] : ended) {
            if (contact && *contact != registration.contact) {
                continue;
            }
            for (auto identity = registration.identities.begin();
                 identity != registration.identities.end();) {
                auto& associated = identity->second.associated;
                bool last = false;
                for (auto uri = associated.begin(); uri != associated.end();) {
                    if (ims_sip::public_identity(uri->uri()) == impu) {
                        uri = associated.erase(uri);
                        last = associated.empty();
                    } else {
                        ++uri;
                    }
                }
                if (identity->first == impu || last) {
                    forget(identity->second);
                    identity = registration.identities.erase(identity);
                } else {
                    ++identity;
                }
            }
        }
        if (registration.identities.empty()) {
            spdlog::info("pcscf: the network ended the registration of a UE");
            associations_.wind_down(impi, it->first.second, now); // its NOTIFY still gets there
            it = registrations_.erase(it);
        } else {
            ++it;
        }
    }
}

bool RegisterProxy::registered(const std::string& impi) const {
    const std::scoped_lock lock(mutex_);
    const auto it = registrations_.lower_bound({impi, ""});
    return it != registrations_.end() && it->first.first == impi;
}

std::optional<RegisterProxy::Sender> RegisterProxy::sender(const std::string& ip,
                                                           std::uint16_t port) {
    const std::scoped_lock lock(mutex_);
    const auto* set = associations_.find(ip, port);
    if (set == nullptr || set->state == SaSet::State::kTemporary) {
        return std::nullopt; // 5.2.2.2: before the 200 (OK) only a REGISTER may come
    }
    associations_.used(set->id, now_());
    return Sender{.ue = {.impi = set->impi, .ip = set->ue_ip}, .server_list = set->server_list};
}

std::optional<UeRef> RegisterProxy::by_flow_token(const std::string& token) const {
    const std::scoped_lock lock(mutex_);
    const auto found = by_token_.find(token);
    return found == by_token_.end()
               ? std::nullopt
               : std::optional(UeRef{.impi = found->second.first, .ip = found->second.second});
}

std::uint16_t RegisterProxy::server_port(const UeRef& ue) const {
    const std::scoped_lock lock(mutex_);
    const auto* set = associations_.towards(ue.impi, ue.ip);
    return set == nullptr ? 0 : set->ue.port_server;
}

// ---- Answers ------------------------------------------------------------------------------------

void RegisterProxy::pass_back(std::unique_ptr<resip::SipMessage> message) {
    message->remove(resip::h_PChargingVector);
    message->remove(resip::h_PChargingFunctionAddresses);
    const int code = message->header(resip::h_StatusLine).statusCode();
    sip_.to_ue(std::move(message));
    count("REGISTER", code);
}

void RegisterProxy::refuse(const Ref& t, int code) {
    sip_.to_ue(make_response(*t->request, code));
    count(text(t->request->methodStr()), code);
}

std::unique_ptr<resip::SipMessage> RegisterProxy::make_response(const resip::SipMessage& request,
                                                                int code) const {
    const resip::Data reason(code == 494 ? "Security Agreement Required" : "");
    std::unique_ptr<resip::SipMessage> response(resip::Helper::makeResponse(request, code, reason));
    response->remove(resip::h_Contacts);
    if (code == 420) {
        response->header(resip::h_Unsupporteds) = request.header(resip::h_ProxyRequires);
    } else if (code == 421) {
        response->header(resip::h_Requires).push_back(resip::Token(kSecAgree));
    }
    return response;
}

void RegisterProxy::tick() {
    const std::scoped_lock lock(mutex_);
    const auto now = now_();
    if (now < next_sweep_) {
        return;
    }
    next_sweep_ = now + 1s;
    std::vector<Ref> silent;
    for (const auto& [branch, t] : by_branch_) {
        if (t->deadline <= now) {
            silent.push_back(t);
        }
    }
    for (const auto& t : silent) {
        spdlog::warn("pcscf: an I-CSCF did not answer a REGISTER in time");
        by_branch_.erase(t->branch);
        if (first_icscf_ == t->first_icscf) {
            ++first_icscf_;
        }
        forward(t);
    }
    for (auto it = registrations_.begin(); it != registrations_.end();) {
        std::erase_if(it->second.identities, [&](const auto& identity) {
            const bool over = identity.second.expires <= now;
            if (over) {
                forget(identity.second);
            }
            return over;
        });
        it = it->second.identities.empty() ? registrations_.erase(it) : std::next(it);
    }
    associations_.expire(now);
}

} // namespace pcscf
