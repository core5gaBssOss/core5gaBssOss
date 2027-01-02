#include "ims_sip/dialog.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ims_sip {
namespace {

resip::Data tag_of(const resip::NameAddr& address) {
    return address.exists(resip::p_tag) ? address.param(resip::p_tag) : resip::Data();
}

bool has_contact(const resip::SipMessage& message) {
    return message.exists(resip::h_Contacts) && message.header(resip::h_Contacts).size() == 1 &&
           !message.header(resip::h_Contacts).front().isAllContacts();
}

} // namespace

Dialog::Dialog(const resip::SipMessage& request)
    : call_id_(request.header(resip::h_CallId)), invite_id_(request.getTransactionId()) {
    caller_.address = request.header(resip::h_From);
    callee_.address = request.header(resip::h_To);
    caller_.cseq = request.header(resip::h_CSeq).sequence();
    if (has_contact(request)) {
        caller_.contact = request.header(resip::h_Contacts).front().uri();
    }
    callee_.contact = request.header(resip::h_RequestLine).uri();
    const auto& record = request.header(resip::h_RecordRoutes);
    routes_ = record.size();
    for (auto hop = std::next(record.begin()); hop != record.end(); ++hop) {
        caller_.route.push_back(*hop);
    }
}

void Dialog::answered(const resip::SipMessage& response) {
    const int code = response.header(resip::h_StatusLine).statusCode();
    if (code <= 100 || code >= 300 || (confirmed_ && code < 200)) {
        return;
    }
    confirmed_ = confirmed_ || code >= 200;
    if (!tag_of(response.header(resip::h_To)).empty()) {
        callee_.address = response.header(resip::h_To);
    }
    if (has_contact(response)) {
        callee_.contact = response.header(resip::h_Contacts).front().uri();
    }
    if (!response.exists(resip::h_RecordRoutes)) {
        return;
    }
    const auto& record = response.header(resip::h_RecordRoutes);
    if (record.size() < routes_) {
        return;
    }
    callee_.route.clear();
    auto after_us = record.size() - routes_;
    for (auto hop = record.begin(); after_us > 0; ++hop, --after_us) {
        callee_.route.push_front(*hop);
    }
}

Dialog::Party Dialog::sender_of(const resip::SipMessage& request) const {
    return tag_of(request.header(resip::h_From)) == tag_of(caller_.address) ? Party::kCaller
                                                                            : Party::kCallee;
}

void Dialog::requested(const resip::SipMessage& request) {
    auto& sender = side(sender_of(request));
    if (request.method() != resip::ACK && request.method() != resip::CANCEL) {
        sender.cseq = std::max(sender.cseq, request.header(resip::h_CSeq).sequence());
    }
    if ((request.method() == resip::INVITE || request.method() == resip::UPDATE) &&
        has_contact(request)) {
        sender.contact = request.header(resip::h_Contacts).front().uri();
    }
}

void set_own_route(resip::SipMessage& response, std::size_t routes, const resip::NameAddr& own) {
    if (!response.exists(resip::h_RecordRoutes)) {
        return;
    }
    auto& record = response.header(resip::h_RecordRoutes);
    if (routes > 0 && record.size() >= routes) {
        *std::next(record.begin(), static_cast<std::ptrdiff_t>(record.size() - routes)) = own;
    }
}

std::unique_ptr<resip::SipMessage> Dialog::make_request(resip::MethodTypes method, Party to) {
    const auto& receiver = side(to);
    auto& sender = side(to == Party::kCaller ? Party::kCallee : Party::kCaller);
    auto out = std::make_unique<resip::SipMessage>();
    out->header(resip::h_RequestLine) = resip::RequestLine(method);
    out->header(resip::h_RequestLine).uri() = receiver.contact;
    if (!receiver.route.empty()) {
        out->header(resip::h_Routes) = receiver.route;
    }
    out->header(resip::h_To) = receiver.address;
    out->header(resip::h_From) = sender.address;
    out->header(resip::h_CallId) = call_id_;
    out->header(resip::h_CSeq).method() = method;
    out->header(resip::h_CSeq).sequence() = ++sender.cseq;
    out->header(resip::h_MaxForwards).value() = 70;
    out->header(resip::h_Vias).push_back(resip::Via());
    if (method == resip::INVITE || method == resip::UPDATE) {
        out->header(resip::h_Contacts).push_back(resip::NameAddr(sender.contact));
    }
    return out;
}

std::unique_ptr<resip::SipMessage> Dialog::make_ack(const resip::SipMessage& invite,
                                                    Party to) const {
    const auto& receiver = side(to);
    auto out = std::make_unique<resip::SipMessage>();
    out->header(resip::h_RequestLine) = resip::RequestLine(resip::ACK);
    out->header(resip::h_RequestLine).uri() = receiver.contact;
    if (!receiver.route.empty()) {
        out->header(resip::h_Routes) = receiver.route;
    }
    out->header(resip::h_To) = receiver.address;
    out->header(resip::h_From) = invite.header(resip::h_From);
    out->header(resip::h_CallId) = call_id_;
    out->header(resip::h_CSeq).method() = resip::ACK;
    out->header(resip::h_CSeq).sequence() = invite.header(resip::h_CSeq).sequence();
    out->header(resip::h_MaxForwards).value() = 70;
    out->header(resip::h_Vias).push_back(resip::Via());
    return out;
}

void Dialog::refreshed(const resip::SipMessage& response, Party by) {
    if (has_contact(response)) {
        side(by).contact = response.header(resip::h_Contacts).front().uri();
    }
}

std::unique_ptr<resip::SipMessage> Dialog::make_bye(Party to, const resip::Token& reason) {
    auto bye = make_request(resip::BYE, to);
    bye->header(resip::h_Reasons).push_back(reason);
    return bye;
}

resip::Token sip_reason(int code, const std::string& text) {
    resip::Token reason("SIP");
    reason.param(resip::p_cause) = code;
    reason.param(resip::p_text) = resip::Data(text);
    return reason;
}

} // namespace ims_sip
