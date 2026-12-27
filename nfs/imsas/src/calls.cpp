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
      own_(resip::Data(config_.route_uri)),
      relay_({.max_transactions = config_.max_transactions}, std::move(now)) {}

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
    lock.unlock();
    for (const auto& what : happened) {
        report_(what);
    }
}

void Calls::apply(Call& call, std::set<Channel> channels) {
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
        const auto token = own_token(m);
        if (token) {
            m.header(resip::h_Routes).pop_front();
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
        ours = relay_.response(response);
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
    calls_.emplace(token, std::move(call));

    m.header(resip::h_RecordRoutes).push_front(own_route(token));
    auto way = plain_way();
    way.edit = [this,
                token,
                offered = sdp_of(m).has_value(),
                routes = m.header(resip::h_RecordRoutes).size()](resip::SipMessage& response) {
        ims_sip::set_own_route(response, routes, own_route(token));
        check_offer(offered, response);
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
    auto way = way_for(m);
    const auto sdp = sdp_of(m);
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(own_route(token));
        way.edit = [this,
                    token,
                    offered = sdp.has_value(),
                    routes = m.header(resip::h_RecordRoutes).size()](resip::SipMessage& response) {
            ims_sip::set_own_route(response, routes, own_route(token));
            check_offer(offered, response);
            answer(token, offered, response);
        };
    } else if (m.method() == resip::ACK && sdp) {
        found->second.agreed = channels_of(*sdp);
        apply(found->second, found->second.agreed);
    } else if (m.method() == resip::BYE) {
        apply(found->second, {});
        calls_.erase(found);
    }
    forward(std::move(message), std::move(way));
}

void Calls::tick() {
    std::unique_lock lock(mutex_);
    relay_.tick();
    finish(lock);
}

std::optional<std::string> Calls::own_token(const resip::SipMessage& m) const {
    if (!m.exists(resip::h_Routes) || m.header(resip::h_Routes).empty()) {
        return std::nullopt;
    }
    const auto port = [](const resip::Uri& uri) { return uri.port() == 0 ? 5060 : uri.port(); };
    const auto& top = m.header(resip::h_Routes).front().uri();
    if (!isEqualNoCase(own_.host(), top.host()) || port(own_) != port(top)) {
        return std::nullopt;
    }
    return text(top.user());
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
    resip::NameAddr route{own_};
    route.uri().user() = resip::Data(token);
    route.uri().param(resip::p_lr);
    return route;
}

} // namespace imsas
