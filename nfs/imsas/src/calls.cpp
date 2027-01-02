#include "calls.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <resip/stack/Contents.hxx>
#include <resip/stack/GenericContents.hxx>
#include <rutil/BaseException.hxx>
#include <utility>

#include "ims_sip/dialog.hpp"
#include "ims_sip/identity.hpp"

namespace imsas {
namespace {

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool refreshes_target(const resip::SipMessage& m) {
    return m.method() == resip::INVITE || m.method() == resip::UPDATE;
}

// The channels of one kind, as the event `event`.
std::optional<Happening> event_of(const Happening& about,
                                  const std::set<Channel>& channels,
                                  bool bootstrap,
                                  const std::string& event) {
    auto out = about;
    bool any = false;
    for (const auto& channel : channels) {
        if (channel.bootstrap == bootstrap) {
            any = true;
            if (!channel.application.empty()) {
                out.applications.insert(channel.application);
            }
        }
    }
    out.event = std::string(bootstrap ? "BDC_" : "ADC_") + event;
    return any ? std::optional(out) : std::nullopt;
}

std::set<Channel> missing_in(const std::set<Channel>& from, const std::set<Channel>& other) {
    std::set<Channel> out;
    for (const auto& channel : from) {
        if (!other.contains(channel)) {
            out.insert(channel);
        }
    }
    return out;
}

} // namespace

std::optional<std::string> sdp_of(const resip::SipMessage& m) {
    const auto* body = m.getContents();
    if (body == nullptr || !isEqualNoCase(body->getType().subType(), "sdp")) {
        return std::nullopt;
    }
    return text(body->getBodyData());
}

void set_sdp(resip::SipMessage& m, const std::string& sdp) {
    m.setContents(std::make_unique<resip::GenericContents>(resip::Data(sdp),
                                                           resip::Mime("application", "sdp")));
}

Calls::Calls(CallsConfig config, Sip& sip, Report report, ims_sip::Relay::Now now)
    : config_(std::move(config)), sip_(sip), report_(std::move(report)),
      self_(resip::Data(config_.route_uri)),
      relay_({.max_transactions = config_.max_transactions}, now), now_(now) {}

std::size_t Calls::size() const {
    const std::scoped_lock lock(mutex_);
    return calls_.size();
}

std::vector<Happening> Calls::open(const std::optional<std::string>& user) const {
    const std::scoped_lock lock(mutex_);
    std::vector<Happening> out;
    for (const auto& [token, call] : calls_) {
        if (user && call.about.user != *user) {
            continue;
        }
        for (const bool bootstrap : {true, false}) {
            if (auto event = event_of(call.about, call.open, bootstrap, "ESTABLISHMENT")) {
                out.push_back(std::move(*event));
            }
        }
    }
    return out;
}

void Calls::finish(std::unique_lock<std::mutex>& lock) {
    const auto happened = std::exchange(happened_, {});
    const auto later = std::exchange(later_, {});
    lock.unlock();
    for (const auto& what : later) {
        what();
    }
    for (const auto& what : happened) {
        report_(what);
    }
}

void Calls::apply(Call& call, std::set<Channel> channels) {
    for (const auto& [id, ours] : call.ours) {
        channels.insert(ours.begin(), ours.end());
    }
    const auto opened = missing_in(channels, call.open);
    const auto closed = missing_in(call.open, channels);
    call.open = std::move(channels);
    for (const bool bootstrap : {true, false}) {
        if (auto event = event_of(call.about, closed, bootstrap, "RELEASE")) {
            happened_.push_back(std::move(*event));
        }
        if (auto event = event_of(call.about, opened, bootstrap, "ESTABLISHMENT")) {
            happened_.push_back(std::move(*event));
        }
    }
}

void Calls::respond(const resip::SipMessage& request, int code) {
    if (request.method() != resip::ACK) {
        sip_.send(ims_sip::make_answer(request, code));
    }
}

Calls::Way Calls::plain_way() {
    Way way;
    way.send = [this](Message out) { sip_.send(std::move(out)); };
    way.respond = [this](Message out) { sip_.send(std::move(out)); };
    way.cancel = [this](const resip::Data& branch, const resip::Tokens* reasons) {
        sip_.cancel(branch, reasons);
    };
    return way;
}

// A way that keeps nothing of the call.
Calls::Way Calls::way_for(const resip::SipMessage& request) {
    auto way = plain_way();
    if (config_.controlled) {
        way.edit = [this, offered = sdp_of(request).has_value()](resip::SipMessage& response) {
            check_offer(offered, response);
        };
    }
    return way;
}

// An offer in a response goes on without data channels: nobody was asked about them.
void Calls::check_offer(bool offered, resip::SipMessage& response) const {
    const auto sdp = config_.controlled && !offered ? sdp_of(response) : std::nullopt;
    if (!sdp) {
        return;
    }
    std::set<std::size_t> refused;
    for (const auto& media : data_media(*sdp)) {
        refused.insert(media.index);
    }
    if (!refused.empty()) {
        set_sdp(response, without_media(*sdp, refused));
    }
}

void Calls::forward(Message message, Way way) {
    if (message->method() == resip::ACK) {
        return ims_sip::Relay::forward_ack(std::move(message), way);
    }
    const resip::SipMessage received(*message);
    if (!relay_.forward(std::move(message), std::move(way))) {
        respond(received, 503);
    }
}

void Calls::request(Message message, const std::string& session) {
    std::unique_lock lock(mutex_);
    try {
        auto& m = *message;
        if (m.method() == resip::CANCEL) {
            respond(m, relay_.cancel(m) ? 200 : 481);
            return finish(lock);
        }
        if (const int refusal = ims_sip::check_hop(m); refusal != 0) {
            respond(m, refusal);
            return finish(lock);
        }
        auto token = own_token(m);
        if (token) {
            m.header(resip::h_Routes).pop_front();
        } else if (const auto& uri = m.header(resip::h_RequestLine).uri();
                   isEqualNoCase(self_.host(), uri.host()) && calls_.contains(text(uri.user())) &&
                   calls_.at(text(uri.user())).own_call) {
            token = text(uri.user()); // to our Contact
        }
        if (m.header(resip::h_To).exists(resip::p_tag)) {
            in_dialog(std::move(message), token.value_or(""));
        } else if (m.method() == resip::INVITE && calls_.size() < config_.max_calls) {
            initial_invite(std::move(message), session);
        } else {
            auto way = way_for(m);
            forward(std::move(message), std::move(way));
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsas: SIP request not understood: {}", error.getMessage().c_str());
        if (message) {
            respond(*message, 400);
        }
    }
    finish(lock);
}

bool Calls::response(const resip::SipMessage& response) {
    std::unique_lock lock(mutex_);
    bool ours = true;
    try {
        ours = own_response(response) || relay_.response(response);
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsas: SIP response not understood: {}", error.getMessage().c_str());
    }
    finish(lock);
    return ours;
}

// RFC 3264: an SDP in a response answers the offer of its request. If the request had none it is
// the offer, and the ACK has the answer.
void Calls::answer(const std::string& token, bool offered, resip::SipMessage& response) {
    const auto it = calls_.find(token);
    const int code = response.header(resip::h_StatusLine).statusCode();
    if (it == calls_.end() || code <= 100 || code >= 300) {
        return;
    }
    auto& call = it->second;
    if (const auto sdp = offered ? sdp_of(response) : std::nullopt) {
        call.agreed = channels_of(*sdp);
    }
    if (code >= 200) {
        call.answered = call.answered || response.method() == resip::INVITE;
        if (call.answered) {
            apply(call, call.agreed);
        }
    }
}

void Calls::initial_invite(Message message, const std::string& session) {
    auto& m = *message;
    const auto served = ims_sip::served_user(m);
    if (!served || served->user.empty()) {
        auto way = way_for(m);
        return forward(std::move(message), std::move(way));
    }
    const auto token = session.empty() ? sbi_core::generate_uuid_v4() : session;
    Call call;
    call.originating = served->originating;
    call.about.user = served->user;
    call.about.session = token;
    if (m.exists(resip::h_PAssertedIdentities) && !m.header(resip::h_PAssertedIdentities).empty()) {
        call.about.calling =
            ims_sip::public_identity(m.header(resip::h_PAssertedIdentities).front().uri());
    }
    call.about.called = ims_sip::public_identity(m.header(resip::h_RequestLine).uri());
    m.header(resip::h_RecordRoutes).push_front(own_route(token));
    call.dialog.emplace(m);
    const auto sdp = sdp_of(m);
    if (sdp) {
        call.callee.to_side(*sdp, true);
    }
    call.passing = now_();
    calls_.emplace(token, std::move(call));

    auto way = plain_way();
    way.edit = [this,
                token,
                offered = sdp.has_value(),
                routes = m.header(resip::h_RecordRoutes).size()](resip::SipMessage& response) {
        ims_sip::set_own_route(response, routes, own_route(token));
        check_offer(offered, response);
        if (const auto it = calls_.find(token); it != calls_.end()) {
            it->second.dialog->answered(response);
            if (const auto theirs = sdp_of(response)) {
                it->second.caller.to_side(*theirs, !offered);
            }
        }
        answer(token, offered, response);
    };
    way.answered = [this, token](int code) {
        if (code >= 300) {
            calls_.erase(token);
        }
    };
    const resip::SipMessage received(m);
    if (!relay_.forward(std::move(message), std::move(way))) {
        calls_.erase(token);
        respond(received, 503);
    }
}

// One SDP from a side to the other. Nothing: it goes as it is.
std::optional<std::string> Calls::pass(Call& call, Party from, const std::string& sdp, bool offer) {
    const bool touched = call.caller.touched() || call.callee.touched();
    auto out = call.sdp(other(from)).to_side(call.sdp(from).from_side(sdp, offer), offer);
    return touched ? std::optional(std::move(out)) : std::nullopt;
}

void Calls::in_dialog(Message message, const std::string& token) {
    auto& m = *message;
    const auto found = calls_.find(token);
    if (found == calls_.end()) {
        if (m.exists(resip::h_Routes) && !m.header(resip::h_Routes).empty()) {
            auto way = way_for(m);
            return forward(std::move(message), std::move(way)); // a call this AS does not follow
        }
        return respond(m, 481);
    }
    auto& call = found->second;
    if (call.own_call) {
        return own_request(std::move(message), token);
    }
    auto way = plain_way();
    const auto sdp = sdp_of(m);
    const auto from = call.dialog->sender_of(m);
    const bool offers = sdp.has_value() && m.method() != resip::ACK;
    const bool invites = m.method() == resip::INVITE;
    if (call.offering && (refreshes_target(m) || offers)) {
        return respond(m, 491); // RFC 3261 14.2: an offer of our own is open
    }
    const auto sequence = m.header(resip::h_CSeq).sequence();
    m.header(resip::h_CSeq).sequence() = sequence + call.added(other(from));
    if (m.method() == resip::PRACK && m.exists(resip::h_RAck)) {
        m.header(resip::h_RAck).cSequence() += call.added(other(from));
    }
    call.dialog->requested(m);
    std::optional<std::pair<SideSdp, SideSdp>> before;
    if (offers) {
        before.emplace(call.caller, call.callee);
    }
    if (sdp) {
        if (const auto changed = pass(call, from, *sdp, m.method() != resip::ACK)) {
            set_sdp(m, *changed);
        }
    }
    if (invites || offers) {
        call.passing = now_();
    } else if (m.method() == resip::ACK) {
        call.passing.reset();
    }
    const auto routes = refreshes_target(m) ? m.header(resip::h_RecordRoutes).size() + 1 : 0;
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(own_route(token));
    }
    way.edit = [this, token, from, sequence, routes, invites, offers, before = std::move(before)](
                   resip::SipMessage& response) {
        response.header(resip::h_CSeq).sequence() = sequence;
        if (routes > 0) {
            ims_sip::set_own_route(response, routes, own_route(token));
        }
        const int code = response.header(resip::h_StatusLine).statusCode();
        const auto it = calls_.find(token);
        if (it != calls_.end()) {
            auto& now = it->second;
            if (code > 100 && code < 300) {
                if (routes > 0) {
                    now.dialog->refreshed(response, other(from));
                }
                if (const auto theirs = sdp_of(response)) {
                    if (const auto changed = pass(now, other(from), *theirs, !offers)) {
                        set_sdp(response, *changed);
                    }
                }
            } else if (code >= 300 && before.has_value()) {
                now.caller.back_to(before->first);
                now.callee.back_to(before->second);
            }
            if (code >= 300 || (code >= 200 && !invites)) {
                now.passing.reset();
            }
        }
        check_offer(offers, response);
        if (routes > 0) {
            answer(token, offers, response);
        }
        if (const auto now = calls_.find(token); now != calls_.end()) {
            look(token, now->second);
        }
    };
    if (m.method() == resip::ACK && sdp) {
        call.agreed = channels_of(sdp_of(m).value_or(""));
        apply(call, call.agreed);
    }
    const bool over = m.method() == resip::BYE;
    if (!over) {
        look(token, call);
    }
    forward(std::move(message), std::move(way));
    if (over) {
        end(token);
    }
}

void Calls::look(const std::string& token, Call& call) {
    for (const auto party : {Party::kCaller, Party::kCallee}) {
        for (const auto& id : call.sdp(party).closed()) {
            call.ours.erase(id);
            apply(call, call.agreed);
            if (tell_ended_) {
                later_.push_back(
                    [this,
                     what = Ended{.session = token,
                                  .media = id,
                                  .by_served = (party == Party::kCaller) == call.originating}] {
                        tell_ended_(what);
                    });
            }
        }
    }
}

void Calls::end(const std::string& token) {
    const auto found = calls_.find(token);
    if (found == calls_.end()) {
        return;
    }
    found->second.ours.clear();
    apply(found->second, {});
    calls_.erase(found);
    for (auto& [branch, own] : own_) {
        if (own.session == token && own.done) {
            later_.push_back([done = std::exchange(own.done, {})] { done({.code = 481}); });
        }
    }
    if (tell_ended_) {
        later_.push_back([this, token] { tell_ended_({.session = token}); });
    }
}

// --- of this IMS AS itself ---

void Calls::offer(const std::string& session, bool to_served, const Changes& changes, Done done) {
    std::unique_lock lock(mutex_);
    const auto no = [&](int code) {
        later_.push_back([done, code] { done({.code = code}); });
        finish(lock);
    };
    const auto found = calls_.find(session);
    if (found == calls_.end() || !found->second.answered) {
        return no(481);
    }
    auto& call = found->second;
    if (call.offering ||
        (call.passing.has_value() && now_() - *call.passing < std::chrono::seconds(32))) {
        return no(491);
    }
    const auto to = to_served == call.originating ? Party::kCaller : Party::kCallee;
    if (call.own_call && to == Party::kCaller) {
        return no(481);
    }
    const auto sdp = call.sdp(to).own_offer(changes);
    if (!sdp) {
        return no(488);
    }
    auto invite = call.dialog->make_request(resip::INVITE, to);
    ++call.added(to);
    set_sdp(*invite, *sdp);
    call.offering = true;
    Own own{.session = session,
            .to = to,
            .invite = {},
            .ids = {},
            .done = std::move(done),
            .ack = {},
            .until = now_() + std::chrono::seconds(64)};
    for (const auto& [id, text] : changes) {
        own.ids.insert(id);
    }
    send_own(std::move(invite), std::move(own));
    finish(lock);
}

void Calls::send_own(Message invite, Own own) {
    auto& branch = invite->header(resip::h_Vias).front().param(resip::p_branch);
    branch.reset();
    own.invite = std::make_unique<resip::SipMessage>(*invite);
    own_.insert_or_assign(text(branch.getTransactionId()), std::move(own));
    sip_.send(std::move(invite));
}

bool Calls::own_response(const resip::SipMessage& response) {
    const auto found = own_.find(
        text(response.header(resip::h_Vias).front().param(resip::p_branch).getTransactionId()));
    if (found == own_.end()) {
        return false;
    }
    auto& own = found->second;
    const int code = response.header(resip::h_StatusLine).statusCode();
    const auto at = calls_.find(own.session);
    if (code < 200) {
        if (at != calls_.end() && at->second.own_call) {
            at->second.dialog->answered(response);
        }
        return true;
    }
    if (own.ack) { // the 2xx once more: RFC 3261 13.2.2.4
        sip_.send(std::make_unique<resip::SipMessage>(*own.ack));
        return true;
    }
    Outcome outcome{.code = code, .media = {}, .session = {}};
    if (at == calls_.end()) {
        own.done = {};
    }
    if (at != calls_.end()) {
        auto& call = at->second;
        auto& side = call.sdp(own.to);
        call.offering = false;
        const auto sdp = sdp_of(response);
        if (code < 300) {
            if (call.own_call) {
                call.dialog->answered(response);
            } else {
                call.dialog->refreshed(response, own.to);
            }
            own.ack = call.dialog->make_ack(*own.invite, own.to);
            side.own_answer(sdp.value_or(""));
            const auto session = sections_of(sdp.value_or("")).session;
            outcome.session = session;
            for (const auto& id : own.ids) {
                outcome.media[id] = side.ours(id);
                auto channels = channels_of(session + side.ours(id));
                if (channels.empty()) {
                    call.ours.erase(id);
                } else {
                    call.ours[id] = std::move(channels);
                }
            }
            (void)side.closed(); // the outcome says it
            call.answered = true;
            apply(call, call.agreed);
            sip_.send(std::make_unique<resip::SipMessage>(*own.ack));
        } else {
            side.own_refused();
            if (call.own_call && !call.answered) {
                calls_.erase(at);
            }
        }
    }
    if (own.done) {
        later_.push_back([done = std::exchange(own.done, {}), outcome] { done(outcome); });
    }
    if (!own.ack) {
        own_.erase(found);
    }
    return true;
}

void Calls::start(const std::string& session,
                  const std::string& from,
                  const std::string& to,
                  const resip::Uri& via,
                  const Changes& media,
                  Done done) {
    std::unique_lock lock(mutex_);
    try {
        const resip::NameAddr caller{resip::Uri(resip::Data(from))};
        const resip::NameAddr callee{resip::Uri(resip::Data(to))};
        auto invite = std::make_unique<resip::SipMessage>();
        invite->header(resip::h_RequestLine) = resip::RequestLine(resip::INVITE);
        invite->header(resip::h_RequestLine).uri() = callee.uri();
        resip::NameAddr route{via};
        route.uri().param(resip::p_lr);
        invite->header(resip::h_Routes).push_back(route);
        invite->header(resip::h_To) = callee;
        invite->header(resip::h_From) = caller;
        invite->header(resip::h_From).param(resip::p_tag) =
            resip::Data(sbi_core::generate_uuid_v4());
        invite->header(resip::h_PAssertedIdentities).push_back(caller);
        invite->header(resip::h_CallId).value() = resip::Data(sbi_core::generate_uuid_v4());
        invite->header(resip::h_CSeq).method() = resip::INVITE;
        invite->header(resip::h_CSeq).sequence() = 1;
        invite->header(resip::h_MaxForwards).value() = 70;
        invite->header(resip::h_Vias).push_back(resip::Via());
        invite->header(resip::h_Contacts).push_back(own_route(session));

        Call call;
        call.own_call = true;
        call.originating = false; // the called one is the served user
        call.about.user = to;
        call.about.session = session;
        call.about.calling = from;
        call.about.called = to;
        // The dialog takes its first Record-Route entry for ours.
        resip::SipMessage begun(*invite);
        begun.header(resip::h_RecordRoutes).push_front(own_route(session));
        call.dialog.emplace(begun);
        call.callee.to_side("v=0\r\no=- " + std::to_string(std::hash<std::string>{}(session)) +
                                " 1 IN IP4 " + text(self_.host()) + "\r\ns=-\r\nc=IN IP4 " +
                                text(self_.host()) + "\r\nt=0 0\r\n",
                            true);
        set_sdp(*invite, call.callee.own_offer(media).value());
        call.offering = true;
        calls_.insert_or_assign(session, std::move(call));
        Own own{.session = session,
                .to = Party::kCallee,
                .invite = {},
                .ids = {},
                .done = std::move(done),
                .ack = {},
                .until = now_() + std::chrono::minutes(4)};
        for (const auto& [id, words] : media) {
            own.ids.insert(id);
        }
        send_own(std::move(invite), std::move(own));
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsas: a call cannot start: {}", error.getMessage().c_str());
        later_.push_back([done = std::move(done)] { done({.code = 400}); });
    }
    finish(lock);
}

bool Calls::stop(const std::string& session) {
    std::unique_lock lock(mutex_);
    const auto found = calls_.find(session);
    if (found == calls_.end() || !found->second.own_call) {
        return false;
    }
    if (found->second.answered) {
        sip_.send(found->second.dialog->make_request(resip::BYE, Party::kCallee));
    } else {
        for (const auto& [branch, own] : own_) {
            if (own.session == session) {
                sip_.cancel(resip::Data(branch), nullptr);
            }
        }
    }
    end(session);
    finish(lock);
    return true;
}

// A request of the phone within a call that started here. There is nobody behind this IMS AS.
void Calls::own_request(Message message, const std::string& token) {
    auto& m = *message;
    auto& call = calls_.at(token);
    if (m.method() == resip::ACK) {
        return;
    }
    if (m.method() == resip::BYE) {
        respond(m, 200);
        return end(token);
    }
    call.dialog->requested(m);
    const auto sdp = sdp_of(m);
    if (!refreshes_target(m)) {
        return respond(m, m.method() == resip::OPTIONS || m.method() == resip::INFO ? 200 : 501);
    }
    if (call.offering) {
        return respond(m, 491);
    }
    auto response = ims_sip::make_answer(m, 200);
    response->header(resip::h_Contacts).clear();
    response->header(resip::h_Contacts).push_back(own_route(token));
    if (sdp) {
        // It can close what we offered, but there is nobody for more.
        const auto more = sections_of(call.callee.from_side(*sdp, true));
        auto none = more;
        for (auto& media : none.media) {
            const auto space = media.find(' ');
            media = media.substr(0, space) + " 0" + media.substr(media.find(' ', space + 1));
        }
        const auto base = sections_of(call.callee.passing()).session;
        none.session = base;
        set_sdp(*response, call.callee.to_side(none.whole(), false));
        look(token, call);
    }
    sip_.send(std::move(response));
}

void Calls::tick() {
    std::unique_lock lock(mutex_);
    relay_.tick();
    for (auto it = own_.begin(); it != own_.end();) {
        if (now_() < it->second.until) {
            ++it;
            continue;
        }
        if (it->second.done) { // the stack should have said 408
            if (const auto call = calls_.find(it->second.session); call != calls_.end()) {
                call->second.offering = false;
                call->second.sdp(it->second.to).own_refused();
            }
            later_.push_back([done = it->second.done] { done({.code = 408}); });
        }
        it = own_.erase(it);
    }
    finish(lock);
}

std::optional<std::string> Calls::own_token(const resip::SipMessage& m) const {
    if (!m.exists(resip::h_Routes) || m.header(resip::h_Routes).empty()) {
        return std::nullopt;
    }
    const auto port = [](const resip::Uri& uri) { return uri.port() == 0 ? 5060 : uri.port(); };
    const auto& top = m.header(resip::h_Routes).front().uri();
    if (!isEqualNoCase(self_.host(), top.host()) || port(self_) != port(top)) {
        return std::nullopt;
    }
    return text(top.user());
}

std::optional<Calls::Known> Calls::known(const std::string& session) const {
    const std::scoped_lock lock(mutex_);
    const auto found = calls_.find(session);
    if (found == calls_.end() || !found->second.answered) {
        return std::nullopt;
    }
    const auto& call = found->second;
    return Known{.about = call.about, .originating = call.originating, .open = call.open};
}

std::optional<Calls::Known> Calls::call_of(const resip::SipMessage& request) const {
    const std::scoped_lock lock(mutex_);
    const auto found = calls_.find(own_token(request).value_or(""));
    if (found == calls_.end()) {
        return std::nullopt;
    }
    const auto& call = found->second;
    return Known{.about = call.about, .originating = call.originating, .open = call.open};
}

resip::NameAddr Calls::own_route(const std::string& token) const {
    resip::NameAddr route{self_};
    route.uri().user() = resip::Data(token);
    route.uri().param(resip::p_lr);
    return route;
}

} // namespace imsas
