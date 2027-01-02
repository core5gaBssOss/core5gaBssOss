#include "sip_delivery.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <resip/stack/OctetContents.hxx>

#include "ims_sip/identity.hpp"
#include "ims_sip/relay.hpp"

namespace ipsmgw {

namespace {

const resip::Mime kSms{"application", "vnd.3gpp.sms"};

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

std::unique_ptr<resip::SipMessage> make_message(const User& user,
                                                const std::string& own_uri,
                                                const std::string& call_id,
                                                const sms_core::RpMessage& sms) {
    const resip::NameAddr self{resip::Uri(resip::Data(own_uri))};
    const resip::NameAddr phone{resip::Uri(resip::Data(user.impu))};
    auto m = std::make_unique<resip::SipMessage>();
    m->header(resip::h_RequestLine) = resip::RequestLine(resip::MESSAGE);
    m->header(resip::h_RequestLine).uri() = phone.uri(); // a)
    resip::NameAddr route{user.scscf};
    route.uri().param(resip::p_lr);
    m->header(resip::h_Routes).push_back(route);
    m->header(resip::h_To) = phone;
    m->header(resip::h_From) = self;
    m->header(resip::h_From).param(resip::p_tag) = resip::Data(sbi_core::generate_uuid_v4());
    m->header(resip::h_CallId).value() = resip::Data(call_id);
    m->header(resip::h_CSeq).method() = resip::MESSAGE;
    m->header(resip::h_CSeq).sequence() = 1;
    m->header(resip::h_MaxForwards).value() = 70;
    m->header(resip::h_Vias).push_back(resip::Via());
    // b) and c), RFC 3841
    m->header(resip::h_AcceptContacts)
        .push_back(resip::NameAddr(resip::Data("*;+g.3gpp.smsip;require;explicit")));
    m->header(resip::h_RequestDispositions).push_back(resip::Token(resip::Data("no-fork")));
    m->header(resip::h_PAssertedIdentities).push_back(self); // d)
    const auto octets = sms_core::encode_rp(sms);
    const resip::OctetContents body( // e) and f)
        resip::Data(reinterpret_cast<const char*>(octets.data()),
                    static_cast<resip::Data::size_type>(octets.size())),
        kSms);
    m->setContents(&body);
    return m;
}

} // namespace

tl::expected<sms_core::RpMessage, SipFailure> SipDelivery::deliver(const User& user,
                                                                   const sms_core::RpMessage& sms) {
    const auto call_id = sbi_core::generate_uuid_v4();
    std::unique_ptr<resip::SipMessage> message;
    try {
        message = make_message(user, settings_.own_uri, call_id, sms);
    } catch (const resip::BaseException& e) {
        spdlog::warn("ipsmgw: no MESSAGE for a user: {}", e.getMessage().c_str());
        return tl::unexpected(SipFailure::NotSent);
    }
    std::unique_lock lock(mutex_);
    if (waiting_.size() >= settings_.most) {
        return tl::unexpected(SipFailure::Busy);
    }
    auto& mine = waiting_[call_id];
    mine.impus = user.impus;
    mine.reference = sms.message_reference;
    lock.unlock();
    send_(std::move(message));
    lock.lock();
    changed_.wait_for(
        lock, settings_.report_time, [&mine] { return mine.report.has_value() || mine.refused; });
    const auto done = std::move(mine);
    waiting_.erase(call_id);
    if (done.report) {
        return *done.report;
    }
    return tl::unexpected(done.refused ? SipFailure::NotSent : SipFailure::NoReport);
}

void SipDelivery::response(const resip::SipMessage& message) {
    const int code = message.header(resip::h_StatusLine).responseCode();
    if (code < 200) {
        return;
    }
    const std::scoped_lock lock(mutex_);
    const auto it = waiting_.find(text(message.header(resip::h_CallId).value()));
    if (it == waiting_.end()) {
        return;
    }
    if (code >= 300) {
        spdlog::info("ipsmgw: the IMS answers an SMS with {}", code);
        it->second.refused = true;
        changed_.notify_all();
    }
}

void SipDelivery::request(const resip::SipMessage& message) {
    const auto reply = [&](int code) { send_(ims_sip::make_answer(message, code)); };
    if (message.method() != resip::MESSAGE) {
        return reply(405);
    }
    const auto& raw = message.getRawBody();
    const bool sms = message.exists(resip::h_ContentType) &&
                     isEqualNoCase(message.header(resip::h_ContentType).type(), kSms.type()) &&
                     isEqualNoCase(message.header(resip::h_ContentType).subType(), kSms.subType());
    if (!sms || raw.getLength() == 0) {
        return reply(415);
    }
    const auto* octets = reinterpret_cast<const std::uint8_t*>(raw.getBuffer());
    const auto rp = sms_core::decode_rp({octets, raw.getLength()});
    if (!rp) {
        return reply(400);
    }
    if (rp->mti != sms_core::RpMti::AckMsToNetwork &&
        rp->mti != sms_core::RpMti::ErrorMsToNetwork) {
        return reply(501); // an SMS from the phone, or "memory available": not done here
    }
    std::string sender;
    if (message.exists(resip::h_PAssertedIdentities) &&
        !message.header(resip::h_PAssertedIdentities).empty()) {
        sender =
            ims_sip::public_identity(message.header(resip::h_PAssertedIdentities).front().uri());
    }
    const std::scoped_lock lock(mutex_);
    auto it = waiting_.end();
    if (message.exists(resip::h_InReplyTo)) {
        it = waiting_.find(text(message.header(resip::h_InReplyTo).value()));
    } else {
        it = std::ranges::find_if(waiting_, [&](const auto& one) {
            return one.second.reference == rp->message_reference &&
                   std::ranges::find(one.second.impus, sender) != one.second.impus.end();
        });
    }
    // Only the phone that got the SMS can report it.
    if (it == waiting_.end() || it->second.reference != rp->message_reference ||
        std::ranges::find(it->second.impus, sender) == it->second.impus.end()) {
        return reply(488);
    }
    reply(202);
    it->second.report = *rp;
    changed_.notify_all();
}

} // namespace ipsmgw
