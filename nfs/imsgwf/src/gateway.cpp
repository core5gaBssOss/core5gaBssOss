#include "gateway.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <resip/stack/ExtensionHeader.hxx>
#include <rutil/BaseException.hxx>
#include <utility>

#include "diameter_core/dictionary.hpp"
#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace imsgwf {
namespace {

namespace dict = diameter_core::dictionary;
using namespace std::chrono_literals;
using Party = ims_sip::Dialog::Party;

const resip::ExtensionHeader kServedUser("P-Served-User");
constexpr std::int32_t kNotApplicable = 4011; // DIAMETER_CREDIT_CONTROL_NOT_APPLICABLE, RFC 4006

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool has_tag(const resip::SipMessage& m) {
    return m.header(resip::h_To).exists(resip::p_tag);
}

bool refreshes_target(const resip::SipMessage& m) {
    return m.method() == resip::INVITE || m.method() == resip::UPDATE;
}

bool success(std::int32_t code) {
    return code / 1000 == 2;
}

// The served user and the session case: P-Served-User (RFC 5502, sescase of RFC 5502 4), else the
// asserted identity of an originating request.
struct Served {
    std::string user;
    bool originating = true;
};

std::optional<Served> served_of(const resip::SipMessage& m) {
    if (m.exists(kServedUser) && !m.header(kServedUser).empty()) {
        const auto value = text(m.header(kServedUser).front().value());
        const auto open = value.find('<');
        const auto close = value.find('>');
        if (open == std::string::npos || close == std::string::npos || close < open) {
            return std::nullopt;
        }
        const resip::Uri uri(resip::Data(value.substr(open + 1, close - open - 1)));
        return Served{.user = ims_sip::public_identity(uri),
                      .originating = value.find("sescase=term", close) == std::string::npos};
    }
    if (m.exists(resip::h_PAssertedIdentities) && !m.header(resip::h_PAssertedIdentities).empty()) {
        return Served{
            .user = ims_sip::public_identity(m.header(resip::h_PAssertedIdentities).front().uri()),
            .originating = true};
    }
    return std::nullopt;
}

std::string uri_text(const resip::Uri& uri) {
    return text(resip::Data::from(uri));
}

} // namespace

Gateway::Gateway(
    GatewayConfig config, Ro& ro, Identities& identities, GatewaySip& sip, ims_sip::Relay::Now now)
    : config_(std::move(config)), ro_(ro), identities_(identities), sip_(sip), now_(now),
      own_(resip::Data(config_.route_uri)),
      relay_({.max_transactions = config_.max_transactions}, std::move(now)) {}

std::size_t Gateway::calls() const {
    const std::scoped_lock lock(mutex_);
    return calls_.size();
}

Counts Gateway::counts() const {
    const std::scoped_lock lock(mutex_);
    return counts_;
}

std::uint32_t Gateway::seconds_since(Clock::time_point from) const {
    const auto elapsed = now_() - from;
    return static_cast<std::uint32_t>(
        std::chrono::ceil<std::chrono::seconds>(
            elapsed < Clock::duration::zero() ? Clock::duration::zero() : elapsed)
            .count());
}

void Gateway::finish(std::unique_lock<std::mutex>& lock) {
    auto work = std::exchange(deferred_, {});
    lock.unlock();
    for (const auto& w : work) {
        w();
    }
}

void Gateway::respond(const resip::SipMessage& request, int code) {
    if (request.method() != resip::ACK) {
        sip_.send(ims_sip::make_answer(request, code));
    }
}

Gateway::Way Gateway::plain_way() {
    Way way;
    way.send = [this](Message out) { sip_.send(std::move(out)); };
    way.respond = [this](Message out) { sip_.send(std::move(out)); };
    way.cancel = [this](const resip::Data& branch, const resip::Tokens* reasons) {
        sip_.cancel(branch, reasons);
    };
    return way;
}

void Gateway::forward(Message message, Way way) {
    if (message->method() == resip::ACK) {
        return ims_sip::Relay::forward_ack(std::move(message), way);
    }
    const resip::SipMessage received(*message);
    if (!relay_.forward(std::move(message), std::move(way))) {
        respond(received, 503);
    }
}

void Gateway::request(Message message) {
    std::unique_lock lock(mutex_);
    try {
        auto& m = *message;
        if (m.method() == resip::CANCEL) {
            if (const auto it = waiting_.find(m.getTransactionId()); it != waiting_.end()) {
                it->second = true; // answered 487 once the CHF has answered
                respond(m, 200);
            } else {
                respond(m, relay_.cancel(m) ? 200 : 481);
            }
            return finish(lock);
        }
        if (const int refusal = ims_sip::check_hop(m); refusal != 0) {
            respond(m, refusal);
            return finish(lock);
        }
        const auto token = take_own_route(m);
        if (has_tag(m)) {
            in_dialog(std::move(message), token.value_or(""));
        } else if (m.method() == resip::INVITE && calls_.size() < config_.max_calls) {
            initial_invite(std::move(message), lock);
        } else {
            forward(std::move(message), plain_way()); // not charged here: passes as it came
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsgwf: SIP request not understood: {}", error.getMessage().c_str());
        if (message) {
            respond(*message, 400);
        }
    }
    finish(lock);
}

bool Gateway::response(const resip::SipMessage& response) {
    std::unique_lock lock(mutex_);
    bool ours = true;
    try {
        ours = relay_.response(response);
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsgwf: SIP response not understood: {}", error.getMessage().c_str());
    }
    finish(lock);
    return ours;
}

// 5.3.2.2.1.3.1 steps 1 to 4: CCR-I before the INVITE goes on.
void Gateway::initial_invite(Message message, std::unique_lock<std::mutex>& lock) {
    auto& m = *message;
    const auto served = served_of(m);
    if (!served || (!served->originating && !config_.charge_terminating)) {
        return forward(std::move(message), plain_way());
    }
    const auto id = m.getTransactionId();
    if (waiting_.contains(id)) {
        return; // a repeated INVITE while the CHF is asked: the stack absorbs it
    }
    waiting_.emplace(id, false);
    sip_.send(ims_sip::make_answer(m, 100)); // RFC 3261 16.2: the HSS and the CHF take a moment

    ChargingRequest charging;
    charging.served_user = served->user;
    charging.originating = served->originating;
    charging.rating_group = config_.rating_group;
    if (m.exists(resip::h_PAssertedIdentities) && !m.header(resip::h_PAssertedIdentities).empty()) {
        charging.calling_party = uri_text(m.header(resip::h_PAssertedIdentities).front().uri());
    }
    charging.called_party = uri_text(m.header(resip::h_RequestLine).uri());
    if (m.exists(resip::h_PChargingVector)) {
        charging.icid = ims_sip::icid_value(m.header(resip::h_PChargingVector)).value_or("");
    }
    // RFC 6733 8.8: <DiameterIdentity>;<high 32 bits>;<low 32 bits>[;<optional value>]
    charging.session_id = config_.diameter_identity + ";" + sbi_core::generate_uuid_v4();
    charging.call_id = text(m.header(resip::h_CallID).value());
    charging.type = dict::Dcc::CcRequestType::kInitial;
    charging.number = 0;
    charging.requested_s = config_.requested_seconds;

    lock.unlock();
    std::optional<ChargingAnswer> answer;
    if (const auto imsi = identities_.imsi_of(served->user)) {
        charging.imsi = *imsi;
        answer = ro_.charge(charging);
    }
    lock.lock();

    const bool cancelled = waiting_[id];
    waiting_.erase(id);
    enum class Outcome { kCharge, kUncharged, kRefuse } outcome = Outcome::kRefuse;
    if (!answer) {
        outcome = config_.continue_uncharged ? Outcome::kUncharged : Outcome::kRefuse;
        spdlog::warn("imsgwf: no charging for a call (no IMSI or no answer from the CHF)");
    } else if (answer->result == kNotApplicable || answer->unit_result == kNotApplicable) {
        outcome = Outcome::kUncharged;
    } else if (success(answer->result) &&
               (answer->unit_result == 0 || success(answer->unit_result)) &&
               answer->granted_s.value_or(0) > 0) {
        outcome = Outcome::kCharge;
    }
    if (answer) {
        charging.resource = answer->resource;
    }
    if (cancelled) {
        respond(m, 487);
        if (outcome == Outcome::kCharge) {
            auto end = charging;
            end.type = dict::Dcc::CcRequestType::kTermination;
            end.number = 1;
            end.requested_s.reset();
            end.used_s = 0;
            deferred_.push_back([this, end] { ro_.charge(end); });
        }
        return;
    }
    if (outcome == Outcome::kRefuse) {
        ++counts_.refused;
        return respond(m, 403);
    }
    if (outcome == Outcome::kUncharged) {
        ++counts_.uncharged;
        return forward(std::move(message), plain_way());
    }

    const auto token = sbi_core::generate_uuid_v4();
    m.header(resip::h_RecordRoutes).push_front(own_route(token));
    const auto routes = m.header(resip::h_RecordRoutes).size();
    calls_.emplace(token,
                   Call{.charging = charging,
                        .dialog = ims_sip::Dialog(m),
                        .reported_at = std::nullopt,
                        .granted_s = *answer->granted_s,
                        .last_units = answer->final_units});
    auto way = plain_way();
    way.edit = [this, token, routes](resip::SipMessage& response) {
        ims_sip::set_own_route(response, routes, own_route(token));
        const auto it = calls_.find(token);
        if (it == calls_.end()) {
            return;
        }
        const int code = response.header(resip::h_StatusLine).statusCode();
        if (code > 100 && code < 300) {
            it->second.dialog.answered(response);
        }
        if (code / 100 == 2 && !it->second.reported_at) {
            it->second.reported_at = now_(); // the call is answered: seconds count from here
        }
    };
    way.answered = [this, token](int code) {
        if (code >= 300) { // 5.3.1.1: an unsuccessful set-up ends the Credit-Control session
            if (auto work = terminate(token, 0)) {
                deferred_.push_back(std::move(work));
            }
        }
    };
    forward(std::move(message), std::move(way));
}

void Gateway::in_dialog(Message message, const std::string& token) {
    auto& m = *message;
    const auto found = calls_.find(token);
    if (found == calls_.end()) {
        if (m.exists(resip::h_Routes) && !m.header(resip::h_Routes).empty()) {
            return forward(std::move(message), plain_way()); // not a call charged here
        }
        return respond(m, 481);
    }
    found->second.dialog.requested(m);
    auto way = plain_way();
    if (refreshes_target(m)) {
        m.header(resip::h_RecordRoutes).push_front(own_route(token));
        way.edit = [this, token, routes = m.header(resip::h_RecordRoutes).size()](
                       resip::SipMessage& response) {
            ims_sip::set_own_route(response, routes, own_route(token));
        };
    }
    if (m.method() == resip::BYE) { // 5.3.2.2.1.3.1, figure .4: CCR-T after the BYE goes on
        const auto& call = found->second;
        const auto used = call.reported_at ? seconds_since(*call.reported_at) : 0;
        if (auto work = terminate(token, used)) {
            deferred_.push_back(std::move(work));
        }
    }
    forward(std::move(message), std::move(way));
}

// Reserve Units Request[Terminate]; the call is forgotten. Empty if it was already ended.
Gateway::Work Gateway::terminate(const std::string& token, std::uint32_t used_s) {
    const auto it = calls_.find(token);
    if (it == calls_.end()) {
        return {};
    }
    if (it->second.over) { // went on uncharged: nothing to end at the CHF
        calls_.erase(it);
        return {};
    }
    auto end = it->second.charging;
    end.type = dict::Dcc::CcRequestType::kTermination;
    end.number = ++it->second.charging.number;
    end.requested_s.reset();
    end.used_s = used_s;
    calls_.erase(it);
    return [this, end] {
        if (const auto answer = ro_.charge(end); !answer || !success(answer->result)) {
            spdlog::warn("imsgwf: the CHF did not confirm the end of a call's charging session");
        }
    };
}

// Reserve Units Request[Update] on expiration of quota (table 5.3.1.1). Runs outside the lock.
void Gateway::update(const std::string& token) {
    ChargingRequest request;
    Clock::time_point at;
    std::uint32_t used = 0;
    std::uint32_t granted_before = 0;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = calls_.find(token);
        if (it == calls_.end() || !it->second.reported_at) {
            return;
        }
        auto& call = it->second;
        at = now_();
        used = seconds_since(*call.reported_at);
        granted_before = call.granted_s;
        request = call.charging;
        request.type = dict::Dcc::CcRequestType::kUpdate;
        request.number = ++call.charging.number;
        request.requested_s = config_.requested_seconds;
        request.used_s = used;
    }
    const auto answer = ro_.charge(request);
    const std::scoped_lock lock(mutex_);
    const auto it = calls_.find(token);
    if (it == calls_.end()) {
        return; // ended meanwhile
    }
    auto& call = it->second;
    call.updating = false;
    call.reported_at = at;
    if (answer && success(answer->result) &&
        (answer->unit_result == 0 || success(answer->unit_result)) &&
        answer->granted_s.value_or(0) > 0) {
        call.granted_s = *answer->granted_s;
        call.last_units = answer->final_units;
        return;
    }
    if (!answer && config_.continue_uncharged) {
        ++counts_.uncharged;
        call.over = true; // goes on, uncharged from here
        return;
    }
    // 5.3.2.3: refused; the rest of the last grant is used, then the call is released.
    call.granted_s = granted_before > used ? granted_before - used : 0;
    call.last_units = true;
}

void Gateway::tick() {
    std::unique_lock lock(mutex_);
    const auto now = now_();
    if (now < next_sweep_) {
        return finish(lock);
    }
    next_sweep_ = now + 1s;
    relay_.tick();
    std::vector<std::string> release;
    for (auto& [token, call] : calls_) {
        if (call.over || !call.reported_at || call.updating) {
            continue;
        }
        const auto elapsed = now - *call.reported_at;
        const auto grant = std::chrono::seconds(call.granted_s);
        if (call.last_units) {
            if (elapsed >= grant) {
                release.push_back(token);
            }
        } else if (elapsed + config_.reauthorise_before >= grant) {
            call.updating = true;
            deferred_.push_back([this, token] { update(token); });
        }
    }
    // 5.3.2.3.2 B: the IMS-GWF ends the call itself, with a Reason for both parties.
    const auto reason = ims_sip::sip_reason(403, "Credit limit reached");
    for (const auto& token : release) {
        auto& call = calls_.at(token);
        for (const auto party : {Party::kCallee, Party::kCaller}) {
            sip_.send(call.dialog.make_bye(party, reason));
        }
        ++counts_.released;
        if (auto work = terminate(token, seconds_since(*call.reported_at))) {
            deferred_.push_back(std::move(work));
        }
    }
    finish(lock);
}

std::optional<std::string> Gateway::take_own_route(resip::SipMessage& m) const {
    if (!m.exists(resip::h_Routes) || m.header(resip::h_Routes).empty()) {
        return std::nullopt;
    }
    const auto port = [](const resip::Uri& uri) { return uri.port() == 0 ? 5060 : uri.port(); };
    const auto& top = m.header(resip::h_Routes).front().uri();
    if (!isEqualNoCase(own_.host(), top.host()) || port(own_) != port(top)) {
        return std::nullopt;
    }
    auto user = text(top.user());
    m.header(resip::h_Routes).pop_front();
    return user;
}

resip::NameAddr Gateway::own_route(const std::string& token) const {
    resip::NameAddr route{own_};
    route.uri().user() = resip::Data(token);
    route.uri().param(resip::p_lr);
    return route;
}

} // namespace imsgwf
