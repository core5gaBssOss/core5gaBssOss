#include "ims_sip/relay.hpp"

#include <resip/stack/Helper.hxx>
#include <utility>

namespace ims_sip {
namespace {
using namespace std::chrono_literals;
constexpr auto kTransactionLife = 32s; // 64*T1
} // namespace

struct Relay::Transaction {
    Message request; // as sent on, without our Via
    Way way;
    resip::Data server_id;
    resip::Data branch;
    bool cancelled = false;
    bool done = false;
    bool heard = false;       // any answer, 100 Trying too, on this attempt
    bool provisional = false; // a 1xx above 100 on this attempt
    Clock::time_point deadline;
    std::optional<Clock::time_point> answer_by; // of the way's answer_within
};

Relay::Relay(Config config, Now now) : config_(config), now_(std::move(now)) {}

bool Relay::forward(Message request, Way way) {
    if (by_server_id_.size() >= config_.max_transactions) {
        return false;
    }
    const auto t = std::make_shared<Transaction>();
    t->server_id = request->getTransactionId();
    auto out = std::make_unique<resip::SipMessage>(*request);
    t->request = std::move(request);
    way.via.param(resip::p_branch).reset();
    out->header(resip::h_Vias).push_front(way.via);
    t->branch = way.via.param(resip::p_branch).getTransactionId();
    t->way = std::move(way);
    // The stack itself ends any other transaction after 32 s without a final answer.
    t->deadline =
        now_() + (t->request->method() == resip::INVITE ? config_.timer_c : kTransactionLife + 4s);
    if (t->way.answer_within && t->request->method() == resip::INVITE) {
        t->answer_by = now_() + *t->way.answer_within;
    }
    by_server_id_[t->server_id] = t;
    by_branch_[t->branch] = t;
    t->way.send(std::move(out));
    return true;
}

// The same request, from here, to where the way's fail_over sends it: a new branch.
bool Relay::try_fail_over(const Ref& t) {
    if (!t->way.fail_over || t->cancelled || t->provisional) {
        return false;
    }
    auto next = t->way.fail_over(*t->request);
    if (!next) {
        return false;
    }
    by_branch_.erase(t->branch);
    auto out = std::make_unique<resip::SipMessage>(*t->request);
    next->via.param(resip::p_branch).reset();
    out->header(resip::h_Vias).push_front(next->via);
    t->branch = next->via.param(resip::p_branch).getTransactionId();
    t->way = std::move(*next);
    t->heard = false;
    t->answer_by.reset();
    if (t->way.answer_within && t->request->method() == resip::INVITE) {
        t->answer_by = now_() + *t->way.answer_within;
    }
    t->deadline =
        now_() + (t->request->method() == resip::INVITE ? config_.timer_c : kTransactionLife + 4s);
    by_branch_[t->branch] = t;
    t->way.send(std::move(out));
    return true;
}

void Relay::forward_ack(Message ack, const Way& way) {
    auto via = way.via;
    via.param(resip::p_branch).reset();
    ack->header(resip::h_Vias).push_front(via);
    way.send(std::move(ack));
}

bool Relay::response(const resip::SipMessage& message) {
    const auto found = by_branch_.find(
        message.header(resip::h_Vias).front().param(resip::p_branch).getTransactionId());
    if (found == by_branch_.end()) {
        return false;
    }
    const Ref t = found->second;
    const int code = message.header(resip::h_StatusLine).statusCode();
    const bool invite = t->request->method() == resip::INVITE;
    if (message.method() == resip::CANCEL) {
        return true; // hop by hop
    }
    t->heard = true;
    if (code == 100) {
        return true; // hop by hop
    }
    if (code / 100 == 2 && invite) { // RFC 3261 16.7: always passed on, repeated ones too
        pass_back(t, std::make_unique<resip::SipMessage>(message));
        return true;
    }
    if (t->done) {
        return true;
    }
    if (code < 200) {
        t->provisional = true;
        if (invite && !t->cancelled) {
            t->deadline = now_() + config_.timer_c;
        }
        pass_back(t, std::make_unique<resip::SipMessage>(message));
        return true;
    }
    if ((code == 408 || code / 100 == 5) && try_fail_over(t)) {
        return true; // the ACK to it is the stack's
    }
    auto out = std::make_unique<resip::SipMessage>(message);
    if (code == 503) { // 16.7 step 6: to the sender, a 503 would be about this proxy
        out->header(resip::h_StatusLine).statusCode() = 500;
        out->header(resip::h_StatusLine).reason() = "Server Internal Error";
        out->remove(resip::h_RetryAfter);
    }
    pass_back(t, std::move(out));
    return true;
}

void Relay::pass_back(const Ref& t, Message message) {
    // The Via list is the one received in the request, whatever the answer says (TS 24.229
    // 5.2.6.4.4 step 2b).
    message->header(resip::h_Vias) = t->request->header(resip::h_Vias);
    if (t->way.edit) {
        t->way.edit(*message);
    }
    const int code = message->header(resip::h_StatusLine).statusCode();
    const bool last = code >= 200 && !t->done;
    if (last) {
        t->done = true;
        t->deadline = now_() + kTransactionLife; // stays for repeated answers and a late CANCEL
    }
    t->way.respond(std::move(message));
    if (last && t->way.answered) {
        t->way.answered(code);
    }
}

void Relay::answer(const Ref& t, int code) {
    if (t->done) {
        return;
    }
    t->done = true;
    t->deadline = now_() + kTransactionLife;
    auto response = make_answer(*t->request, code);
    if (t->way.edit) {
        t->way.edit(*response);
    }
    const int final_code = response->header(resip::h_StatusLine).statusCode();
    t->way.respond(std::move(response));
    if (t->way.answered) {
        t->way.answered(final_code);
    }
}

bool Relay::cancel(const resip::SipMessage& message) {
    const auto found = by_server_id_.find(message.getTransactionId());
    if (found == by_server_id_.end()) {
        return false;
    }
    const Ref t = found->second;
    if (!t->done && !t->cancelled && t->request->method() == resip::INVITE) {
        t->cancelled = true;
        t->deadline = now_() + kTransactionLife; // for the 487
        t->way.cancel(t->branch,
                      message.exists(resip::h_Reasons) ? &message.header(resip::h_Reasons)
                                                       : nullptr);
    }
    return true;
}

bool Relay::abort(const resip::Data& server_id, int code, const resip::Tokens& reasons) {
    const auto found = by_server_id_.find(server_id);
    if (found == by_server_id_.end() || found->second->done) {
        return false;
    }
    const Ref t = found->second;
    if (!t->cancelled && t->request->method() == resip::INVITE) {
        t->cancelled = true;
        t->way.cancel(t->branch, &reasons);
    }
    answer(t, code);
    return true;
}

void Relay::tick() {
    const auto now = now_();
    std::vector<Ref> silent;
    for (const auto& [id, t] : by_server_id_) {
        if (!t->done && !t->heard && t->answer_by && *t->answer_by <= now) {
            silent.push_back(t);
        }
    }
    for (const auto& t : silent) {
        const auto branch = t->branch;
        const auto way = t->way;
        if (try_fail_over(t)) {
            if (t->request->method() == resip::INVITE) {
                way.cancel(branch, nullptr); // the stack ends the silent attempt
            }
        } else { // the default handling says the session ends here
            if (t->request->method() == resip::INVITE && !t->cancelled) {
                t->cancelled = true;
                t->way.cancel(t->branch, nullptr);
            }
            answer(t, 408);
        }
    }
    std::vector<Ref> over;
    for (const auto& [id, t] : by_server_id_) {
        if (t->deadline <= now) {
            over.push_back(t);
        }
    }
    for (const auto& t : over) {
        if (t->done) {
            by_server_id_.erase(t->server_id);
            by_branch_.erase(t->branch);
            continue;
        }
        if (t->request->method() == resip::INVITE && !t->cancelled) {
            t->cancelled = true;
            t->way.cancel(t->branch, nullptr);
            answer(t, 408); // timer C
        } else {
            answer(t, t->cancelled ? 487 : 408);
        }
    }
}

int check_hop(resip::SipMessage& request) {
    if (request.exists(resip::h_ProxyRequires) && !request.header(resip::h_ProxyRequires).empty()) {
        return 420;
    }
    if (!request.exists(resip::h_MaxForwards)) {
        request.header(resip::h_MaxForwards).value() = 70;
    } else if (request.header(resip::h_MaxForwards).value() == 0) {
        return 483;
    } else {
        --request.header(resip::h_MaxForwards).value();
    }
    return 0;
}

std::unique_ptr<resip::SipMessage> make_answer(const resip::SipMessage& request, int code) {
    std::unique_ptr<resip::SipMessage> response(resip::Helper::makeResponse(request, code));
    response->remove(resip::h_Contacts);
    if (code == 420) {
        response->header(resip::h_Unsupporteds) = request.header(resip::h_ProxyRequires);
    }
    return response;
}

} // namespace ims_sip
