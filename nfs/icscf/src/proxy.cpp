#include "proxy.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <rutil/BaseException.hxx>
#include <string_view>
#include <utility>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace icscf {
namespace {

using namespace std::chrono_literals;

// 64*T1 of RFC 3261: how long the sender of a request waits, and how long late answers may come.
constexpr auto kTransactionLife = 32s;

const resip::ExtensionParameter kOrig("orig");
const resip::ExtensionParameter kReselection("scscf-reselection"); // TS 24.229 5.3.1.3
const resip::ExtensionHeader kProfileKey("P-Profile-Key");

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

// The branch of the topmost Via. Not getTransactionId(): for a response the stack makes itself that
// also holds the sent-by part.
resip::Data branch_of(const resip::SipMessage& response) {
    return response.header(resip::h_Vias).front().param(resip::p_branch).getTransactionId();
}

int port_of(const resip::Uri& uri) {
    return uri.port() == 0 ? 5060 : uri.port();
}

// TS 24.229 5.3.1.2: without a private identity, the public one without scheme, port, parameters.
std::string private_identity(const resip::SipMessage& request, const std::string& impu) {
    if (request.exists(resip::h_Authorizations)) {
        for (const auto& auth : request.header(resip::h_Authorizations)) {
            if (auth.isWellFormed() && auth.exists(resip::p_username) &&
                !auth.param(resip::p_username).empty()) {
                return text(auth.param(resip::p_username));
            }
        }
    }
    return impu.substr(impu.find(':') + 1);
}

// Every contact is to be removed: expiry 0 in the Contact, or else in Expires (RFC 3261 10.2.2).
bool deregisters(const resip::SipMessage& request) {
    const bool zero =
        request.exists(resip::h_Expires) && request.header(resip::h_Expires).value() == 0;
    if (!request.exists(resip::h_Contacts) || request.header(resip::h_Contacts).empty()) {
        return false; // only asks for the current bindings
    }
    const auto& contacts = request.header(resip::h_Contacts);
    return std::all_of(contacts.begin(), contacts.end(), [&](const resip::NameAddr& contact) {
        return !contact.isAllContacts() && contact.exists(resip::p_expires)
                   ? contact.param(resip::p_expires) == 0
                   : zero;
    });
}

// RFC 3966 5.1.1: visual separators do not count when numbers are compared.
std::string without_separators(const std::string& number) {
    std::string out;
    std::ranges::copy_if(number, std::back_inserter(out), [](char c) {
        return std::string_view("-.()").find(c) == std::string_view::npos;
    });
    return out;
}

} // namespace

struct Proxy::Transaction {
    std::unique_ptr<resip::SipMessage> request; // as received, then as it is to be forwarded
    resip::Data server_id;
    std::string method;
    std::string impu;
    std::optional<Registration> registration;
    std::optional<Assistance> assistance;
    std::set<std::string> tried;
    bool fixed_route = false; // forwarded by its Route header; there is no other S-CSCF to try
    bool trusted = false;
    resip::Data branch; // the running client transaction; empty while the HSS is asked
    std::vector<resip::Data> branches;
    bool provisional = false;
    bool cancelled = false;
    bool done = false;
    Clock::time_point give_up_at;
    Clock::time_point deadline; // of the newest timer; older ones are ignored
};

Proxy::Proxy(ProxyConfig config,
             const ScscfSelector& selector,
             Hss& hss,
             SipSender& sip,
             Executor executor,
             Answered answered,
             Now now)
    : config_(std::move(config)), selector_(selector), hss_(hss), sip_(sip),
      executor_(std::move(executor)), answered_(std::move(answered)), now_(std::move(now)) {
    for (const auto& uri : config_.own_uris) {
        own_.emplace_back(resip::Data(uri));
    }
}

std::size_t Proxy::transactions() const {
    const std::scoped_lock lock(mutex_);
    return by_server_id_.size();
}

std::size_t Proxy::reselections() const {
    const std::scoped_lock lock(mutex_);
    return reselections_;
}

void Proxy::receive(std::unique_ptr<resip::SipMessage> message, bool trusted) {
    const std::scoped_lock lock(mutex_);
    try {
        if (message->isResponse()) {
            response(*message);
        } else if (message->method() == resip::CANCEL) {
            cancel(*message);
        } else if (message->method() != resip::ACK) { // the ACK of a 2xx does not pass here
            request(std::move(message), trusted);
        }
    } catch (const resip::BaseException& error) {
        // reSIProcate parses a header when it is first read and throws if it is malformed.
        spdlog::warn("icscf: SIP response not understood: {}", error.getMessage().c_str());
    }
}

// ---- Requests -----------------------------------------------------------------------------------

void Proxy::request(std::unique_ptr<resip::SipMessage> message, bool trusted) {
    const auto t = std::make_shared<Transaction>();
    t->request = std::move(message);
    t->method = text(t->request->methodStr());
    t->trusted = trusted;
    auto& m = *t->request;
    int refusal = 0;
    try {
        t->server_id = m.getTransactionId();
        if (by_server_id_.size() >= config_.max_transactions) {
            refusal = 503;
        } else if (m.exists(resip::h_ProxyRequires) && !m.header(resip::h_ProxyRequires).empty()) {
            refusal = 420; // RFC 3261 16.3 step 5: no extension is supported
        } else if (!m.exists(resip::h_MaxForwards)) {
            m.header(resip::h_MaxForwards).value() = 70;
        } else if (m.header(resip::h_MaxForwards).value() == 0) {
            refusal = 483;
        } else {
            --m.header(resip::h_MaxForwards).value();
        }
        if (refusal == 0) {
            refusal = m.method() == resip::REGISTER ? prepare_register(*t) : prepare_initial(*t);
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("icscf: SIP request not understood: {}", error.getMessage().c_str());
        refusal = 400;
    }
    if (refusal != 0) {
        reply(m, refusal);
        if (answered_) {
            answered_(t->method, refusal);
        }
        return;
    }
    t->give_up_at = now_() + kTransactionLife;
    by_server_id_[t->server_id] = t;
    if (t->fixed_route) {
        relay(t);
    } else {
        start_query(t);
    }
}

// Removes our own entry from the top of the Route header. True if it was there.
bool Proxy::take_own_route(resip::SipMessage& message, bool& orig) const {
    if (!message.exists(resip::h_Routes) || message.header(resip::h_Routes).empty()) {
        return false;
    }
    const auto& top = message.header(resip::h_Routes).front().uri();
    const bool own = std::ranges::any_of(own_, [&](const resip::Uri& uri) {
        return isEqualNoCase(uri.host(), top.host()) && port_of(uri) == port_of(top);
    });
    if (own) {
        orig = top.exists(kOrig);
        message.header(resip::h_Routes).pop_front();
    }
    return own;
}

// Returns the code to refuse with, or 0.
int Proxy::prepare_register(Transaction& t) const {
    auto& m = *t.request;
    if (!t.trusted) {
        return 403;
    }
    m.remove(resip::h_Routes); // the S-CSCF is addressed by the Request-URI
    t.impu = ims_sip::public_identity(m.header(resip::h_To).uri());
    if (t.impu.empty()) {
        return 400;
    }
    Registration registration{.impi = private_identity(m, t.impu),
                              .visited_network = "",
                              .deregistration = deregisters(m)};
    if (m.exists(resip::h_PVisitedNetworkIDs) && !m.header(resip::h_PVisitedNetworkIDs).empty()) {
        registration.visited_network = text(m.header(resip::h_PVisitedNetworkIDs).front().value());
    }
    t.registration = std::move(registration);
    return 0;
}

int Proxy::prepare_initial(Transaction& t) const {
    auto& m = *t.request;
    bool orig = false;
    take_own_route(m, orig);
    if (orig) {
        return t.trusted ? 501 : 403;
    }
    if (!t.trusted) {
        m.remove(resip::h_PChargingVector);
        m.remove(resip::h_PChargingFunctionAddresses);
    }
    m.remove(kProfileKey);
    if (m.exists(resip::h_Routes) && !m.header(resip::h_Routes).empty()) {
        t.fixed_route = true;
        return t.trusted ? 0 : 403;
    }
    if (m.header(resip::h_To).exists(resip::p_tag)) {
        return 481;
    }

    auto& uri = m.header(resip::h_RequestLine).uri();
    const std::string user = text(uri.user());
    if (uri.scheme() == "sip" && !uri.exists(resip::p_gr) && user.starts_with('+') &&
        uri.exists(resip::p_user) && isEqualNoCase(uri.param(resip::p_user), "phone")) {
        resip::Data tel("tel:" + user);
        if (!uri.userParameters().empty()) {
            tel += ";" + uri.userParameters();
        }
        uri = resip::Uri(tel);
    }
    t.impu = ims_sip::public_identity(uri);
    if (t.impu.empty()) {
        return 416;
    }
    if (t.impu.starts_with("tel:")) {
        t.impu = without_separators(t.impu);
    }
    if (!m.exists(resip::h_PChargingVector) ||
        !ims_sip::icid_value(m.header(resip::h_PChargingVector))) {
        m.header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector(sbi_core::generate_uuid_v4(), "", "");
    }
    return 0;
}

void Proxy::start_query(const Ref& t) {
    const bool accepted = executor_([this, t, impu = t->impu, registration = t->registration] {
        const auto location = hss_.authorize(impu, registration);
        const std::scoped_lock lock(mutex_);
        located(t, location);
    });
    if (!accepted) {
        answer(t, 503);
    }
}

void Proxy::located(const Ref& t, const tl::expected<Location, HssError>& location) {
    if (t->done) {
        return; // cancelled meanwhile
    }
    if (!location) {
        using Kind = HssError::Kind;
        const auto kind = location.error().kind;
        spdlog::info("icscf: {} not routed: {}", t->method, location.error().detail);
        if (t->registration) {
            return answer(t, kind == Kind::kFailed ? 480 : 403); // 5.3.1.3
        }
        return answer(t, kind == Kind::kUnknownUser ? 404 : kind == Kind::kRefused ? 480 : 504);
    }
    if (!location->server_name.empty()) {
        return forward(t, location->server_name, false);
    }
    t->assistance = location->assistance;
    choose(t, t->registration ? 600 : 480); // 5.3.1.3 for a REGISTER; nothing is set for others
}

// ---- Towards the S-CSCF -------------------------------------------------------------------------

void Proxy::choose(const Ref& t, int none_left_code) {
    const auto name = selector_.select(*t->assistance, t->tried);
    if (name) {
        return forward(t, *name, !t->tried.empty());
    }
    if (t->tried.empty()) { // TS 29.228 6.7: tell the operator
        spdlog::error("icscf: no configured S-CSCF has the mandatory capabilities of a user");
    }
    answer(t, none_left_code);
}

// The S-CSCF tried last did not serve the request: 5.3.1.3, 5.3.2.2 and TS 23.380.
void Proxy::reselect(const Ref& t, int give_up_code) {
    t->branch.clear();
    if (t->cancelled) {
        return answer(t, 487);
    }
    if (t->fixed_route || now_() >= t->give_up_at) {
        return answer(t, give_up_code);
    }
    ++reselections_;
    if (t->assistance) {
        return choose(t, give_up_code);
    }
    const bool accepted = executor_([this, t, impu = t->impu, give_up_code] {
        const auto assistance = hss_.assistance(impu);
        const std::scoped_lock lock(mutex_);
        if (t->done) {
            return;
        }
        if (!assistance) {
            spdlog::warn("icscf: no S-CSCF reselection: {}", assistance.error().detail);
            return answer(t, give_up_code);
        }
        t->assistance = *assistance;
        choose(t, give_up_code);
    });
    if (!accepted) {
        answer(t, 503);
    }
}

void Proxy::forward(const Ref& t, const std::string& server_name, bool reselected) {
    auto message = std::make_unique<resip::SipMessage>(*t->request);
    resip::Uri server{resip::Data(server_name)};
    auto& request_uri = message->header(resip::h_RequestLine).uri();
    if (t->registration) {
        request_uri = server;
    } else {
        server.param(resip::p_lr);
        message->header(resip::h_Routes).push_front(resip::NameAddr(server));
    }
    if (reselected) {
        request_uri.param(kReselection);
    }
    t->tried.insert(server_name);
    launch(t, std::move(message), selector_.next_hop(server_name));
}

void Proxy::relay(const Ref& t) {
    launch(t, std::make_unique<resip::SipMessage>(*t->request), std::nullopt);
}

void Proxy::launch(const Ref& t,
                   std::unique_ptr<resip::SipMessage> message,
                   const std::optional<std::string>& next_hop) {
    const resip::Via via; // has a new branch; the stack fills in the address
    message->header(resip::h_Vias).push_front(via);
    t->branch = via.param(resip::p_branch).getTransactionId();
    t->branches.push_back(t->branch);
    t->provisional = false;
    by_branch_[t->branch] = t;
    arm(t, config_.response_timeout);
    if (next_hop) {
        sip_.send_to(std::move(message), resip::Uri(resip::Data(*next_hop)));
    } else {
        sip_.send(std::move(message));
    }
}

// ---- Responses ----------------------------------------------------------------------------------

void Proxy::response(const resip::SipMessage& message) {
    if (message.method() == resip::CANCEL) {
        return; // the answer to our CANCEL
    }
    const auto found = by_branch_.find(branch_of(message));
    if (found == by_branch_.end()) {
        return;
    }
    const Ref t = found->second;
    const int code = message.header(resip::h_StatusLine).statusCode();
    const bool invite = message.method() == resip::INVITE;
    if (code / 100 == 2 && invite) { // RFC 3261 16.7: always passed on, late or repeated ones too
        return pass_back(t, message);
    }
    if (t->done || found->first != t->branch) {
        return; // of an S-CSCF given up
    }
    if (code < 200) {
        t->provisional = true;
        if (invite) {
            arm(t, config_.timer_c);
        } else {
            arm(t, kTransactionLife + 1s); // the stack itself gives up after 32 s
        }
        if (code != 100) {
            pass_back(t, message);
        }
        return;
    }
    // The stack makes a 408 or 503 itself when nobody answers or nothing can be sent.
    if (!message.isFromWire()) {
        spdlog::warn("icscf: no answer to a {} from the S-CSCF", t->method);
        return reselect(t, 504);
    }
    if (t->registration && (code / 100 == 3 || code == 480)) { // 5.3.1.3
        return reselect(t, code == 480 ? 480 : 504);
    }
    if (code == 305 && invite && message.exists(resip::h_Contacts) &&
        !message.header(resip::h_Contacts).empty()) { // 5.3.2.1: goes to the proxy named
        const auto proxy = text(message.header(resip::h_Contacts).front().uri().toString());
        if (ims_sip::valid_sip_uri(proxy) && !t->tried.contains(proxy)) {
            return forward(t, proxy, false);
        }
    }
    if (code == 503) { // RFC 3261 16.7 step 6: 503 would be about this proxy
        return answer(t, 500);
    }
    pass_back(t, message);
}

void Proxy::pass_back(const Ref& t, const resip::SipMessage& message) {
    auto out = std::make_unique<resip::SipMessage>(message);
    out->header(resip::h_Vias).pop_front();
    out->remove(kProfileKey);
    if (!t->trusted) {
        out->remove(resip::h_PChargingFunctionAddresses);
    }
    const int code = out->header(resip::h_StatusLine).statusCode();
    sip_.send(std::move(out));
    if (code >= 200) {
        finish(t, code);
    }
}

void Proxy::answer(const Ref& t, int code) {
    if (t->done) {
        return;
    }
    reply(*t->request, code);
    finish(t, code);
}

// The final answer is sent. The entry stays for late answers to an INVITE.
void Proxy::finish(const Ref& t, int code) {
    if (t->done) {
        return;
    }
    t->done = true;
    if (answered_) {
        answered_(t->method, code);
    }
    arm(t, kTransactionLife);
}

void Proxy::reply(const resip::SipMessage& request, int code) {
    std::unique_ptr<resip::SipMessage> response(resip::Helper::makeResponse(request, code));
    response->remove(resip::h_Contacts);
    if (code == 420) {
        response->header(resip::h_Unsupporteds) = request.header(resip::h_ProxyRequires);
    }
    sip_.send(std::move(response));
}

// ---- CANCEL and timers --------------------------------------------------------------------------

void Proxy::cancel(const resip::SipMessage& message) {
    const auto found = by_server_id_.find(message.getTransactionId());
    if (found == by_server_id_.end()) {
        return reply(message, 481);
    }
    reply(message, 200);
    const Ref t = found->second;
    if (t->done || t->method != "INVITE") { // RFC 3261 9.2: no effect
        return;
    }
    if (t->branch.empty()) { // 5.3.2.2: the HSS is being asked
        return answer(t, 487);
    }
    t->cancelled = true;
    sip_.cancel(t->branch); // its 487 comes back as the answer
}

void Proxy::arm(const Ref& t, std::chrono::milliseconds delay) {
    t->deadline = now_() + delay;
    timers_.push({.at = t->deadline, .transaction = t});
}

void Proxy::tick() {
    const std::scoped_lock lock(mutex_);
    const auto now = now_();
    while (!timers_.empty() && timers_.top().at <= now) {
        const auto timer = timers_.top();
        timers_.pop();
        const Ref t = timer.transaction.lock();
        if (!t || t->deadline != timer.at) {
            continue; // gone, or armed again since
        }
        if (t->done) {
            by_server_id_.erase(t->server_id);
            for (const auto& branch : t->branches) {
                by_branch_.erase(branch);
            }
            continue;
        }
        if (t->branch.empty()) {
            continue; // the HSS client has a timeout of its own
        }
        if (t->method == "INVITE") {
            sip_.cancel(t->branch);
        }
        if (t->provisional) { // timer C
            answer(t, 408);
        } else {
            spdlog::warn("icscf: an S-CSCF did not answer a {} in time", t->method);
            reselect(t, 504);
        }
    }
}

} // namespace icscf
