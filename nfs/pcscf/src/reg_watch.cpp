#include "reg_watch.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <resip/stack/Contents.hxx>
#include <resip/stack/Helper.hxx>
#include <rutil/BaseException.hxx>
#include <string_view>
#include <utility>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace pcscf {
namespace {

using namespace std::chrono_literals;

constexpr auto kMargin = 600s; // 5.2.3: refreshed this long before the end
constexpr auto kRetry = 30s;
constexpr std::string_view kNamespace = "urn:ietf:params:xml:ns:reginfo";

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool is(const xmlNode* node, const char* name) {
    return node->type == XML_ELEMENT_NODE && node->ns != nullptr &&
           reinterpret_cast<const char*>(node->ns->href) == kNamespace &&
           xmlStrEqual(node->name, reinterpret_cast<const xmlChar*>(name)) != 0;
}

std::string taken(xmlChar* value) {
    std::string out = value == nullptr ? "" : reinterpret_cast<const char*>(value);
    xmlFree(value);
    return out;
}

std::string attribute(const xmlNode* node, const char* name) {
    return taken(xmlGetNoNsProp(node, reinterpret_cast<const xmlChar*>(name)));
}

std::string trimmed(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    return first == std::string::npos
               ? ""
               : value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

// As RegisterProxy writes a contact. Empty if it is not a URI.
std::string normal_uri(const std::string& uri) {
    try {
        return text(resip::Uri(resip::Data(uri)).toString());
    } catch (const resip::BaseException&) {
        return "";
    }
}

std::string identity(const std::string& uri) {
    try {
        return ims_sip::public_identity(resip::Uri(resip::Data(uri)));
    } catch (const resip::BaseException&) {
        return "";
    }
}

} // namespace

std::optional<std::vector<EndedIdentity>> parse_reginfo(const std::string& document) {
    const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
        xmlReadMemory(document.data(),
                      static_cast<int>(document.size()),
                      nullptr,
                      nullptr,
                      XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING),
        &xmlFreeDoc);
    const auto* root = doc ? xmlDocGetRootElement(doc.get()) : nullptr;
    if (root == nullptr || !is(root, "reginfo")) {
        return std::nullopt;
    }
    std::vector<EndedIdentity> out;
    for (const auto* registration = root->children; registration != nullptr;
         registration = registration->next) {
        if (!is(registration, "registration")) {
            continue;
        }
        const auto impu = identity(attribute(registration, "aor"));
        if (impu.empty()) {
            continue;
        }
        if (attribute(registration, "state") == "terminated") {
            out.push_back({.impu = impu, .contact = std::nullopt});
            continue;
        }
        for (const auto* contact = registration->children; contact != nullptr;
             contact = contact->next) {
            const auto event = is(contact, "contact") ? attribute(contact, "event") : "";
            if ((event != "unregistered" && event != "rejected" && event != "deactivated") ||
                attribute(contact, "state") != "terminated") {
                continue;
            }
            for (const auto* uri = contact->children; uri != nullptr; uri = uri->next) {
                if (is(uri, "uri")) {
                    out.push_back({.impu = impu,
                                   .contact = normal_uri(trimmed(taken(xmlNodeGetContent(uri))))});
                }
            }
        }
    }
    return out;
}

RegWatch::RegWatch(RegWatchConfig config, RegisterProxy& registers, Sip& sip, Now now)
    : config_(std::move(config)), registers_(registers), sip_(sip), now_(std::move(now)) {}

std::size_t RegWatch::subscriptions() const {
    const std::scoped_lock lock(mutex_);
    return subscriptions_.size();
}

void RegWatch::registered(const std::string& impi,
                          const Registration& registration,
                          std::chrono::seconds life) {
    const std::scoped_lock lock(mutex_);
    auto& call_id = call_id_of_[impi];
    if (call_id.empty()) {
        call_id = sbi_core::generate_uuid_v4();
    }
    auto& s = subscriptions_[call_id];
    s.wanted = life + kMargin;
    resip::Uri path{resip::Data(config_.core_uri)};
    path.user() = resip::Data(registration.flow_token);
    path.param(resip::p_lr);
    path.param(resip::p_ob);
    s.path = text(resip::Data::from(path));
    if (!s.tag.empty()) {
        return; // "once per private user identity"
    }
    // The default public user identity, as a SIP URI.
    for (const auto& [impu, known] : registration.identities) {
        s.resource = resip::Uri(resip::Data(impu));
        for (const auto& candidate : known.associated) {
            if (candidate.uri().scheme() == "sip") {
                s.resource = candidate.uri();
                break;
            }
        }
        break;
    }
    s.impi = impi;
    s.tag = sbi_core::generate_uuid_v4();
    s.icid = sbi_core::generate_uuid_v4();
    subscribe(call_id, s);
}

void RegWatch::subscribe(const std::string& call_id, Subscription& s) {
    auto m = std::make_unique<resip::SipMessage>();
    m->header(resip::h_RequestLine) = resip::RequestLine(resip::SUBSCRIBE);
    m->header(resip::h_RequestLine).uri() = s.remote ? s.target : s.resource;
    const resip::Uri own{resip::Data(config_.core_uri)};
    m->header(resip::h_From) = resip::NameAddr(own);
    m->header(resip::h_From).param(resip::p_tag) = resip::Data(s.tag);
    m->header(resip::h_To) = s.remote ? *s.remote : resip::NameAddr(s.resource);
    m->header(resip::h_CallId).value() = resip::Data(call_id);
    m->header(resip::h_CSeq).method() = resip::SUBSCRIBE;
    m->header(resip::h_CSeq).sequence() = ++s.cseq;
    m->header(resip::h_MaxForwards).value() = 70;
    m->header(resip::h_Vias).push_back(resip::Via());
    m->header(resip::h_Contacts).push_back(resip::NameAddr(own));
    m->header(resip::h_Event).value() = "reg";
    m->header(resip::h_Expires).value() = static_cast<std::uint32_t>(s.wanted.count());
    m->header(resip::h_PAssertedIdentities)
        .push_back(resip::NameAddr(resip::Data("<" + s.path + ">")));
    if (const auto vector = ims_sip::make_charging_vector(s.icid, "", config_.network)) {
        m->header(resip::h_PChargingVector) = *vector;
    }
    s.refresh_at = now_() + 64s; // if nothing comes back at all
    if (s.remote) {
        if (!s.routes.empty()) {
            m->header(resip::h_Routes) = s.routes;
        }
        return sip_.route_to_core(std::move(m));
    }
    const auto& icscf = config_.icscfs[next_icscf_ % config_.icscfs.size()];
    sip_.to_core(std::move(m), resip::Uri(resip::Data(icscf)));
}

void RegWatch::start_over(Subscription& s) {
    s.remote.reset();
    s.routes.clear();
    s.notified = 0;
}

void RegWatch::lasts(Subscription& s, std::chrono::seconds expires) const {
    s.expires_at = now_() + expires;
    s.refresh_at = s.expires_at - (expires > 2 * kMargin ? kMargin : expires / 2);
}

bool RegWatch::response(const resip::SipMessage& response) {
    if (response.method() != resip::SUBSCRIBE) {
        return false;
    }
    const std::scoped_lock lock(mutex_);
    const auto found = subscriptions_.find(text(response.header(resip::h_CallId).value()));
    if (found == subscriptions_.end()) {
        return false;
    }
    auto& s = found->second;
    const int code = response.header(resip::h_StatusLine).statusCode();
    if (code < 200 || response.header(resip::h_CSeq).sequence() != s.cseq) {
        return true;
    }
    if (code >= 300) {
        spdlog::warn("pcscf: a subscription to registration state was refused ({})", code);
        if (!response.isFromWire()) {
            ++next_icscf_;
        }
        if (code == 481 || s.expires_at <= now_()) { // otherwise the old one goes on
            start_over(s);
        }
        s.refresh_at = now_() + kRetry;
        return true;
    }
    s.remote = response.header(resip::h_To);
    if (response.exists(resip::h_Contacts) && !response.header(resip::h_Contacts).empty()) {
        s.target = response.header(resip::h_Contacts).front().uri();
    }
    if (response.exists(resip::h_RecordRoutes) && s.routes.empty()) {
        for (const auto& hop : response.header(resip::h_RecordRoutes)) {
            s.routes.push_front(hop);
        }
    }
    lasts(s,
          response.exists(resip::h_Expires)
              ? std::chrono::seconds(response.header(resip::h_Expires).value())
              : s.wanted);
    return true;
}

bool RegWatch::notify(const resip::SipMessage& request) {
    std::vector<EndedIdentity> ended;
    std::string impi;
    {
        const std::scoped_lock lock(mutex_);
        const auto call_id = text(request.header(resip::h_CallId).value());
        const auto found = subscriptions_.find(call_id);
        if (found == subscriptions_.end() || !request.header(resip::h_To).exists(resip::p_tag) ||
            text(request.header(resip::h_To).param(resip::p_tag)) != found->second.tag) {
            return false;
        }
        impi = found->second.impi;
        const int code = handle(request, ended);
        auto response =
            std::unique_ptr<resip::SipMessage>(resip::Helper::makeResponse(request, code));
        response->remove(resip::h_Contacts);
        if (request.exists(resip::h_PChargingVector)) {
            const auto& received = request.header(resip::h_PChargingVector);
            if (auto vector = ims_sip::make_charging_vector(
                    ims_sip::icid_value(received).value_or(""),
                    "",
                    received.exists(resip::p_origIoi) ? text(received.param(resip::p_origIoi))
                                                      : "")) {
                vector->param(resip::p_termIoi) = resip::Data(config_.network);
                response->header(resip::h_PChargingVector) = *vector;
            }
        }
        sip_.to_core(std::move(response));
        if (code == 200 && request.exists(resip::h_SubscriptionState) &&
            isEqualNoCase(request.header(resip::h_SubscriptionState).value(), "terminated")) {
            call_id_of_.erase(impi);
            subscriptions_.erase(found);
        }
    }
    if (!ended.empty()) {
        registers_.ended_by_network(impi, ended);
    }
    return true;
}

int RegWatch::handle(const resip::SipMessage& request, std::vector<EndedIdentity>& ended) {
    auto& s = subscriptions_.at(text(request.header(resip::h_CallId).value()));
    const auto cseq = request.header(resip::h_CSeq).sequence();
    if (cseq <= s.notified) {
        return 500; // RFC 3261 12.2.2
    }
    if (!request.exists(resip::h_Event) || request.header(resip::h_Event).value() != "reg") {
        return 489;
    }
    const auto* contents = request.getContents();
    if (contents != nullptr) {
        auto parsed = parse_reginfo(text(contents->getBodyData()));
        if (!parsed) {
            return 400;
        }
        ended = std::move(*parsed);
    }
    s.notified = cseq;
    if (request.exists(resip::h_SubscriptionState) &&
        request.header(resip::h_SubscriptionState).exists(resip::p_expires)) {
        lasts(s,
              std::chrono::seconds(
                  request.header(resip::h_SubscriptionState).param(resip::p_expires)));
    }
    return 200;
}

void RegWatch::tick() {
    std::vector<std::pair<std::string, std::string>> due; // Call-ID, private identity
    {
        const std::scoped_lock lock(mutex_);
        for (const auto& [call_id, s] : subscriptions_) {
            if (s.refresh_at <= now_()) {
                due.emplace_back(call_id, s.impi);
            }
        }
    }
    for (const auto& [call_id, impi] : due) {
        const bool wanted = registers_.registered(impi);
        const std::scoped_lock lock(mutex_);
        const auto found = subscriptions_.find(call_id);
        if (found == subscriptions_.end()) {
            continue;
        }
        if (wanted) {
            if (found->second.expires_at <= now_()) {
                start_over(found->second);
            }
            subscribe(call_id, found->second);
        } else if (found->second.expires_at <= now_()) {
            call_id_of_.erase(impi);
            subscriptions_.erase(found);
        }
    }
}

} // namespace pcscf
