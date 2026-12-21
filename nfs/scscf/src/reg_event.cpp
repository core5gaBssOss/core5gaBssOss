#include "reg_event.hpp"

#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <format>
#include <resip/stack/GenericContents.hxx>
#include <resip/stack/Helper.hxx>
#include <rutil/DataStream.hxx>
#include <string_view>
#include <utility>
#include <vector>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/identity.hpp"

namespace scscf {
namespace {

using std::chrono::seconds;

constexpr seconds kDefaultExpires{3761}; // RFC 3680 4.4

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

std::string key_of(const resip::CallID& call_id, const std::string& our_tag) {
    return text(call_id.value()) + " " + our_tag;
}

std::string tag_of(const resip::NameAddr& party) {
    return party.exists(resip::p_tag) ? text(party.param(resip::p_tag)) : "";
}

// As XML character data or an attribute's value. What the UE sent need not be UTF-8.
std::string escaped(const std::string& raw) {
    const auto valid =
        nlohmann::json::parse(
            nlohmann::json(raw).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace))
            .get<std::string>();
    std::string out;
    for (const char c : valid) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            default:
                if (static_cast<unsigned char>(c) >=
                    0x20) { // XML 1.0 has no other control characters
                    out += c;
                }
        }
    }
    return out;
}

// The Contact's parameters that RFC 3261 does not define, as RFC 3680 5.1 wants them.
std::string unknown_params(const resip::NameAddr& contact) {
    resip::Data encoded;
    {
        resip::DataStream stream(encoded);
        stream << contact;
    }
    const auto whole = text(encoded);
    std::vector<std::string> parts(1);
    bool quoted = false;
    bool in_uri = false;
    for (std::size_t i = 0; i < whole.size(); ++i) {
        const char c = whole[i];
        if (quoted && c == '\\' && i + 1 < whole.size()) {
            parts.back() += c;
            parts.back() += whole[++i];
            continue;
        }
        if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && (c == '<' || c == '>')) {
            in_uri = c == '<';
        }
        if (c == ';' && !quoted && !in_uri) {
            parts.emplace_back();
        } else {
            parts.back() += c;
        }
    }
    std::string out;
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const auto equals = parts[i].find('=');
        const auto name = parts[i].substr(0, equals);
        if (name.empty() || resip::Data(name).lowercase() == "q" ||
            resip::Data(name).lowercase() == "expires") {
            continue;
        }
        const auto value = equals == std::string::npos ? "" : parts[i].substr(equals + 1);
        out += std::format(
            "<unknown-param name=\"{}\">{}</unknown-param>", escaped(name), escaped(value));
    }
    return out;
}

const char* name_of(End end) {
    switch (end) {
        case End::kUnregistered:
            return "unregistered";
        case End::kExpired:
            return "expired";
        case End::kRejected:
            return "rejected";
        case End::kDeactivated:
            break;
    }
    return "deactivated";
}

// An id for an identity, and for one contact of it: the same in every document.
std::string id_of(const std::string& impu) {
    return std::format("{:x}", std::hash<std::string>{}(impu));
}

struct Row { // one contact of one identity
    const Binding* binding = nullptr;
    const char* event = "";
    bool active = false;
};

std::string contact_element(const std::string& impu, const Row& row) {
    const Binding& b = *row.binding;
    std::string out = std::format("<contact id=\"{}-{}\" state=\"{}\" event=\"{}\" callid=\"{}\" "
                                  "cseq=\"{}\"><uri>{}</uri>",
                                  b.contact_id,
                                  id_of(impu),
                                  row.active ? "active" : "terminated",
                                  row.event,
                                  escaped(b.call_id),
                                  b.cseq,
                                  escaped(text(resip::Data::from(b.contact.uri()))));
    if (!b.contact.displayName().empty()) {
        out += "<display-name>" + escaped(text(b.contact.displayName())) + "</display-name>";
    }
    return out + unknown_params(b.contact) + "</contact>";
}

} // namespace

RegEvents::RegEvents(RegEventConfig config,
                     const Registrar& registrar,
                     Send send,
                     Registrar::Now now)
    : config_(std::move(config)), registrar_(registrar), send_(std::move(send)),
      now_(std::move(now)) {}

int RegEvents::subscribe(const resip::SipMessage& request) {
    if (!request.exists(resip::h_Event) || request.header(resip::h_Event).value() != "reg") {
        return answer(request, 489);
    }
    if (!request.exists(resip::h_Contacts) || request.header(resip::h_Contacts).size() != 1 ||
        request.header(resip::h_Contacts).front().isAllContacts()) {
        return answer(request, 400);
    }
    const auto asked = request.exists(resip::h_Expires)
                           ? seconds(request.header(resip::h_Expires).value())
                           : kDefaultExpires;
    const auto expires = std::min(asked, config_.max_expires);
    const auto cseq = request.header(resip::h_CSeq).sequence();
    const auto tag = tag_of(request.header(resip::h_To));

    if (!tag.empty()) { // a refresh: accepted whether or not the user is still registered
        const std::scoped_lock lock(mutex_);
        const auto it = subscriptions_.find(key_of(request.header(resip::h_CallId), tag));
        if (it == subscriptions_.end() ||
            tag_of(it->second.remote) != tag_of(request.header(resip::h_From))) {
            return answer(request, 481);
        }
        auto& known = it->second;
        if (cseq <= known.remote_cseq) {
            return answer(request, 500); // RFC 3261 12.2.2
        }
        known.remote_cseq = cseq;
        known.target = request.header(resip::h_Contacts).front().uri();
        known.expires_at = now_() + expires;
        answer(request, 200, tag, expires, &known.contact);
        notify(known, nullptr, expires == seconds(0) ? "timeout" : "");
        return 200;
    }

    const auto impu = ims_sip::public_identity(request.header(resip::h_RequestLine).uri());
    if (impu.empty() || !registrar_.find(impu)) {
        return answer(request, 480); // step 0
    }
    const auto impi = subject(request);
    if (!impi) {
        return answer(request, 403); // step 1
    }

    Subscription next;
    const auto our_tag = sbi_core::generate_uuid_v4();
    next.key = key_of(request.header(resip::h_CallId), our_tag);
    next.impi = *impi;
    next.local = request.header(resip::h_To);
    next.local.param(resip::p_tag) = resip::Data(our_tag);
    next.remote = request.header(resip::h_From);
    next.call_id = request.header(resip::h_CallId);
    next.target = request.header(resip::h_Contacts).front().uri();
    if (request.exists(resip::h_RecordRoutes)) { // RFC 3261 12.1.1: in this order
        next.routes = request.header(resip::h_RecordRoutes);
    }
    next.contact = resip::NameAddr(resip::Uri(resip::Data(config_.route_uri)));
    next.contact.uri().user() = resip::Data("reg-" + our_tag); // step 3: unique for each
    next.event = request.header(resip::h_Event);
    if (request.exists(resip::h_PChargingVector)) {
        next.icid =
            ims_sip::icid_value(request.header(resip::h_PChargingVector)).value_or(""); // 1B
    }
    next.remote_cseq = cseq;
    next.expires_at = now_() + expires;

    const std::scoped_lock lock(mutex_);
    if (registrar_.sets_of(next.impi).empty()) { // it ended meanwhile, and changed() has passed
        return answer(request, 480);
    }
    auto& keys = keys_of_[next.impi];
    if (keys.size() >= config_.max_per_user) {
        return answer(request, 503);
    }
    answer(request, 200, our_tag, expires, &next.contact);
    const auto key = next.key;
    keys.insert(key);
    auto& stored = subscriptions_.emplace(key, std::move(next)).first->second;
    notify(stored, nullptr, expires == seconds(0) ? "timeout" : "");
    return 200;
}

// Steps 1 and 4: the private identity whose registrations the subscriber may see. nullopt if it is
// not authorised.
std::optional<std::string> RegEvents::subject(const resip::SipMessage& request) const {
    if (!request.exists(resip::h_PAssertedIdentities)) {
        return std::nullopt;
    }
    const auto impu = ims_sip::public_identity(request.header(resip::h_RequestLine).uri());
    std::vector<Binding> sets; // those with this identity, of every user who shares it
    for (const auto& impi : registrar_.impis_of(impu)) {
        for (auto& set : registrar_.sets_of(impi)) {
            if (std::ranges::find(set.profile.identities, impu, &PublicIdentity::uri) !=
                set.profile.identities.end()) {
                sets.push_back(std::move(set));
            }
        }
    }
    const std::string route_user =
        request.exists(resip::h_Routes) && !request.header(resip::h_Routes).empty()
            ? text(request.header(resip::h_Routes).front().uri().user())
            : "";
    std::optional<std::string> found;
    for (const auto& asserted : request.header(resip::h_PAssertedIdentities)) {
        const auto identity = ims_sip::public_identity(asserted.uri());
        for (const auto& set : sets) {
            const bool owner =
                std::ranges::any_of(set.profile.identities, [&](const PublicIdentity& id) {
                    return !id.barred && id.uri == identity;
                });
            const bool on_path = std::ranges::any_of(
                set.path, [&](const resip::NameAddr& hop) { return hop.uri() == asserted.uri(); });
            // Of several users with this identity, the one the request came from or through.
            if (on_path || (owner && route_user == set.service_route_user)) {
                return set.impi;
            }
            if (owner && !found) {
                found = set.impi;
            }
        }
    }
    return found;
}

void RegEvents::changed(const Change& change) {
    const std::scoped_lock lock(mutex_);
    // Also those who watch another user with one of the same public identities.
    std::vector<std::string> impis{change.impi};
    const auto add = [&](const Binding& binding) {
        for (const auto& id : binding.profile.identities) {
            for (auto& impi : registrar_.impis_of(id.uri)) {
                if (!id.barred && std::ranges::find(impis, impi) == impis.end()) {
                    impis.push_back(std::move(impi));
                }
            }
        }
    };
    for (const auto& set : registrar_.sets_of(change.impi)) {
        add(set);
    }
    for (const auto& [set, why] : change.ended) {
        add(set);
    }
    for (const auto& impi : impis) {
        const auto it = keys_of_.find(impi);
        if (it == keys_of_.end()) {
            continue;
        }
        const bool gone = registrar_.sets_of(impi).empty();
        const auto keys = it->second; // a final notification changes the index
        for (const auto& key : keys) {
            notify(subscriptions_.at(key), &change, gone ? "noresource" : "");
        }
    }
}

// `ended` is the reason the subscription ends with this notification, or empty.
void RegEvents::notify(Subscription& s, const Change* change, const std::string& ended) {
    auto m = std::make_unique<resip::SipMessage>();
    m->header(resip::h_RequestLine) = resip::RequestLine(resip::NOTIFY);
    m->header(resip::h_RequestLine).uri() = s.target;
    if (!s.routes.empty()) {
        m->header(resip::h_Routes) = s.routes;
    }
    m->header(resip::h_To) = s.remote;
    m->header(resip::h_From) = s.local;
    m->header(resip::h_CallId) = s.call_id;
    m->header(resip::h_CSeq).method() = resip::NOTIFY;
    m->header(resip::h_CSeq).sequence() = ++s.local_cseq;
    m->header(resip::h_MaxForwards).value() = 70;
    m->header(resip::h_Vias).push_back(resip::Via());
    m->header(resip::h_Contacts).push_back(s.contact);
    m->header(resip::h_Event) = s.event;
    auto& state = m->header(resip::h_SubscriptionState);
    if (ended.empty()) {
        state.value() = "active";
        const auto left = std::chrono::ceil<seconds>(s.expires_at - now_());
        state.param(resip::p_expires) =
            static_cast<std::uint32_t>(std::max(left, seconds(0)).count());
    } else {
        state.value() = "terminated";
        state.param(resip::p_reason) = resip::Data(ended);
    }
    if (const auto vector = ims_sip::make_charging_vector(s.icid, "", config_.home_network)) {
        m->header(resip::h_PChargingVector) = *vector;
    }
    const resip::GenericContents body(resip::Data(document(s, change)),
                                      resip::Mime("application", "reginfo+xml"));
    m->setContents(&body);
    ++s.version;
    send_(std::move(m));
    if (!ended.empty()) {
        erase(std::string(s.key)); // `s` is gone after this
    }
}

// The full state of 5.4.2.1.2, with what `change` ended.
std::string RegEvents::document(const Subscription& s, const Change* change) const {
    std::vector<Binding> sets = registrar_.sets_of(s.impi);
    std::vector<std::string> identities;
    const auto add = [&](const Binding& binding) {
        for (const auto& id : binding.profile.identities) {
            if (!id.barred && std::ranges::find(identities, id.uri) == identities.end()) {
                identities.push_back(id.uri);
            }
        }
    };
    std::ranges::for_each(sets, add);
    if (change != nullptr && change->impi == s.impi) {
        for (const auto& [set, why] : change->ended) {
            add(set);
        }
    }
    // Step 3: also the contacts of others who share an identity.
    std::vector<std::string> impis{s.impi};
    for (const auto& impu : identities) {
        for (auto& impi : registrar_.impis_of(impu)) {
            if (std::ranges::find(impis, impi) == impis.end()) {
                std::ranges::move(registrar_.sets_of(impi), std::back_inserter(sets));
                impis.push_back(std::move(impi));
            }
        }
    }

    std::string out = std::format("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                  "<reginfo xmlns=\"urn:ietf:params:xml:ns:reginfo\" "
                                  "version=\"{}\" state=\"full\">",
                                  s.version);
    for (const auto& impu : identities) {
        const auto has = [&](const Binding& binding) {
            return std::ranges::any_of(binding.profile.identities, [&](const PublicIdentity& id) {
                return !id.barred && id.uri == impu;
            });
        };
        std::vector<Row> rows;
        for (const auto& set : sets) {
            if (has(set)) {
                rows.push_back({.binding = &set,
                                .event = set.refreshed            ? "refreshed"
                                         : set.registered == impu ? "registered"
                                                                  : "created",
                                .active = true});
            }
        }
        const bool active = !rows.empty();
        if (change != nullptr) {
            for (const auto& [set, why] : change->ended) {
                const bool still_bound = std::ranges::any_of(rows, [&set = set](const Row& row) {
                    return row.binding->contact_id == set.contact_id;
                });
                if (has(set) && !still_bound) {
                    rows.push_back({.binding = &set, .event = name_of(why), .active = false});
                }
            }
        }
        if (rows.empty()) {
            continue;
        }
        out += std::format("<registration aor=\"{}\" id=\"{}\" state=\"{}\">",
                           escaped(impu),
                           id_of(impu),
                           active ? "active" : "terminated");
        for (const auto& row : rows) {
            out += contact_element(impu, row);
        }
        out += "</registration>";
    }
    return out + "</reginfo>\n";
}

void RegEvents::answered(const resip::SipMessage& response) {
    // RFC 6665 4.2.2; 408 is also what the stack makes of a timeout.
    constexpr std::array kEnds{
        404, 405, 408, 410, 416, 480, 481, 482, 483, 484, 485, 489, 501, 604};
    const int code = response.header(resip::h_StatusLine).statusCode();
    if (std::ranges::find(kEnds, code) == kEnds.end()) {
        return;
    }
    const std::scoped_lock lock(mutex_);
    const auto key =
        key_of(response.header(resip::h_CallId), tag_of(response.header(resip::h_From)));
    if (subscriptions_.contains(key)) {
        spdlog::info("scscf: a subscription to registration state ended: NOTIFY got {}", code);
        erase(key);
    }
}

std::size_t RegEvents::expire() {
    const std::scoped_lock lock(mutex_);
    std::vector<std::string> over;
    for (const auto& [key, subscription] : subscriptions_) {
        if (subscription.expires_at <= now_()) {
            over.push_back(key);
        }
    }
    for (const auto& key : over) {
        notify(subscriptions_.at(key), nullptr, "timeout");
    }
    return over.size();
}

std::size_t RegEvents::subscriptions() const {
    const std::scoped_lock lock(mutex_);
    return subscriptions_.size();
}

void RegEvents::erase(const std::string& key) {
    const auto it = subscriptions_.find(key);
    if (const auto keys = keys_of_.find(it->second.impi); keys != keys_of_.end()) {
        keys->second.erase(key);
        if (keys->second.empty()) {
            keys_of_.erase(keys);
        }
    }
    subscriptions_.erase(it);
}

int RegEvents::answer(const resip::SipMessage& request,
                      int code,
                      const std::string& tag,
                      std::optional<seconds> expires,
                      const resip::NameAddr* contact) const {
    std::unique_ptr<resip::SipMessage> response(resip::Helper::makeResponse(request, code));
    response->remove(resip::h_Contacts);
    if (!tag.empty()) {
        response->header(resip::h_To).param(resip::p_tag) = resip::Data(tag);
    }
    if (contact != nullptr) {
        response->header(resip::h_Contacts).push_back(*contact);
    }
    if (expires) {
        response->header(resip::h_Expires).value() = static_cast<std::uint32_t>(expires->count());
    }
    if (code == 489) {
        response->header(resip::h_AllowEvents).push_back(resip::Token("reg"));
    }
    if (request.exists(resip::h_PChargingVector)) {
        const auto& received = request.header(resip::h_PChargingVector);
        const auto orig_ioi =
            received.exists(resip::p_origIoi) ? text(received.param(resip::p_origIoi)) : "";
        if (auto vector = ims_sip::make_charging_vector(
                ims_sip::icid_value(received).value_or(""), "", orig_ioi)) {
            vector->param(resip::p_termIoi) = resip::Data(config_.home_network);
            response->header(resip::h_PChargingVector) = *vector;
        }
    }
    send_(std::move(response));
    return code;
}

} // namespace scscf
