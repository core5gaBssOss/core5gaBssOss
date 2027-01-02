#include "non3gpp_gateway/gateway.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace non3gpp {
namespace {

using ike::Payload;
using ike::View;
namespace eap = ike::eap;

constexpr std::size_t kMaxNasWaiting = 16;

Bytes be32(std::uint32_t v) {
    Bytes out;
    ike::put32(out, v);
    return out;
}
Payload up_address(std::uint32_t address) {
    return ike::notify(ike::kUpIp4Address, be32(address));
}

// TS 33.501 A.22: K_TIPSec (usage 1) and K_TNAP (usage 2) from K_TNGF, with the KDF of TS 33.220.
ike::Secret trusted_key(View key, std::uint8_t usage) {
    const std::array<std::uint8_t, 4> s{0x84, usage, 0x00, 0x01};
    return ike::Secret(ike::prf(ike::kPrfSha256, key, s));
}

// Six octets out of a Called-Station-Id such as "AA-BB-CC-DD-EE-FF:name" (RFC 3580 3.20).
Bytes hardware_address(const std::string& text) {
    Bytes out;
    std::string digits;
    for (const char c : text) {
        if (std::isxdigit(static_cast<unsigned char>(c)) != 0) {
            digits += c;
            if (digits.size() == 12) {
                break;
            }
        } else if (c != '-' && c != ':') {
            return {};
        }
    }
    for (std::size_t i = 0; digits.size() == 12 && i < 12; i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoul(digits.substr(i, 2), nullptr, 16)));
    }
    return out;
}

// The value of the AN parameter "UE identity" without the IEI and the length, if they are there.
View bare_identity(const Bytes& value) {
    const View v(value);
    return v.size() > 3 && v[0] == 0x77 && ike::get16(v, 1) == v.size() - 3 ? v.subspan(3) : v;
}

bool same_name(const std::string& a, std::string_view b) {
    return a.size() == b.size() && std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

} // namespace

std::string identity_nai(View id) {
    const auto hex = [](View v) {
        std::string out;
        for (const auto b : v) {
            char text[3];
            std::snprintf(text, sizeof(text), "%02X", b);
            out += text;
        }
        return out;
    };
    const auto digits = [](View v) { // BCD, the low half first
        std::string out;
        for (const auto b : v) {
            for (const auto half : {b & 0x0F, b >> 4}) {
                if (half < 10) {
                    out += static_cast<char>('0' + half);
                }
            }
        }
        return out;
    };
    const auto kind = id.empty() ? 0 : id[0] & 0x07;
    char text[128];
    if (kind == 2 && id.size() == 11) { // 5G-GUTI
        std::snprintf(text,
                      sizeof(text),
                      "tmsi%08X.pt%02X.set%03X.region%02X",
                      ike::get32(id, 7),
                      id[6] & 0x3FU,
                      (id[5] << 2 | id[6] >> 6) & 0x3FFU,
                      static_cast<unsigned>(id[4]));
        return text;
    }
    if (kind != 1 || id.size() < 2) {
        return {};
    }
    if ((id[0] >> 4 & 7) != 0) { // a network specific identifier and the like is a NAI already
        return {id.begin() + 1, id.end()};
    }
    if (id.size() < 9) {
        return {};
    }
    const std::string mcc = digits(id.subspan(1, 1)) + digits({&id[2], 1}).substr(0, 1);
    std::string mnc = digits(id.subspan(3, 1));
    mnc = (id[2] >> 4) == 0x0F ? "0" + mnc : mnc + static_cast<char>('0' + (id[2] >> 4));
    const unsigned scheme = id[6] & 0x0FU;
    const View out = id.subspan(8);
    std::string name = "type0.rid" + digits(id.subspan(4, 2)) + ".schid" + std::to_string(scheme);
    const std::size_t point = scheme == 1 ? 32 : 33;
    if (scheme == 0) {
        name += ".userid" + digits(out);
    } else if (scheme <= 2 && out.size() > point + 8) {
        name += ".hnkey" + std::to_string(id[7]) + ".ecckey" + hex(out.first(point)) + ".cip" +
                hex(out.subspan(point, out.size() - point - 8)) + ".mac" + hex(out.last(8));
    } else {
        name += ".hnkey" + std::to_string(id[7]) + ".out" + hex(out);
    }
    return name + "@5gc.mnc" + mnc + ".mcc" + mcc + ".3gppnetwork.org";
}

struct Gateway::Session {
    std::uint8_t id = 0;
    std::uint32_t teid = 0;
    Tunnel uplink;
    std::map<std::uint8_t, eap::QosInfo::Characteristics> flows;
    std::optional<ChildSa> sa;
};

// An N2 request about sessions that is answered when each of them has a result.
struct Gateway::Job {
    enum class Kind { Context, SetUp, Modify } kind = Kind::SetUp;
    Ids ids;
    std::size_t open = 0;
    std::vector<SessionResult> results;
};

struct Gateway::Phone {
    std::uint32_t ran_id = 0;
    std::optional<std::uint64_t> amf_id;
    std::uint64_t sa = 0; // our SPI of its IKE SA, 0 before there is one
    ike::Secret key;      // K_N3IWF or K_TNGF
    bool initial_sent = false, connected = false, releasing = false;
    std::uint8_t eap_id = 0;
    bool eap_open = false; // the phone waits for our next EAP packet
    Clock::time_point deadline;

    std::uint32_t inner = 0;
    std::optional<ChildSa> signalling;
    int connection = -1;
    Bytes input;
    std::deque<Bytes> waiting; // NAS until the TCP connection is there
    std::map<std::uint8_t, Session> sessions;
    std::shared_ptr<Job> context; // the Initial Context Setup, not answered
    std::vector<SessionRequest> first_sessions;

    // Trusted access
    Bytes radius_state, identity, access_point;
    std::uint32_t radius_ip = 0;
    std::uint16_t radius_port = 0;
    std::optional<radius::Request> radius;
    Bytes radius_answer; // of radius->identifier, for a request that comes again
    bool notified = false;

    Ids ids() const { return {.amf = amf_id.value_or(0), .ran = ran_id}; }
    std::vector<std::uint8_t> session_ids() const {
        std::vector<std::uint8_t> out;
        for (const auto& [id, session] : sessions) {
            out.push_back(id);
        }
        return out;
    }
};

struct Gateway::IkeSa {
    std::uint64_t spi_i = 0, spi_r = 0;
    Peer peer;
    ike::IkeKeys keys;
    Bytes init_request, init_response, nonce_i, nonce_r;
    bool sha2 = false, nat = false, established = false, closing = false;
    std::uint32_t phone = 0;
    std::uint32_t expected = 1;
    Bytes last_response;
    std::optional<std::uint32_t> waiting; // an IKE_AUTH request that the AMF has to answer
    Bytes id_i;
    std::vector<ike::Proposal> offer;
    bool configuration_asked = false;
    Clock::time_point created, heard;
    std::uint64_t packets = 0; // of ESP, when they were counted last

    struct Request {
        std::uint8_t exchange = 0;
        std::vector<Payload> payloads;
        Answer done;
    };
    std::deque<Request> requests; // the first one is on its way when `sent` is not empty
    Bytes sent;
    std::uint32_t next_id = 0;
    unsigned tries = 0;
    Clock::time_point again;
};

Gateway::Gateway(Settings settings,
                 const ike::Identity* identity,
                 Network& network,
                 Ipsec& ipsec,
                 UserPlane& user_plane)
    : settings_(std::move(settings)), identity_(identity), network_(network), ipsec_(ipsec),
      user_plane_(user_plane), cookie_secret_(ike::random(32)) {}
Gateway::~Gateway() = default;

// ---- N2 ----

void Gateway::n2_connected() {
    network_.send_n2(ng_setup_request(settings_.node));
}

void Gateway::n2_lost() {
    ready_ = false;
    std::vector<std::uint32_t> ids;
    for (const auto& [id, phone] : phones_) {
        ids.push_back(id);
    }
    for (const auto id : ids) {
        if (auto* phone = find(id); phone != nullptr) {
            phone->amf_id.reset(); // nobody to tell
            lost(*phone, Cause::kUnspecified);
        }
    }
}

void Gateway::stop() {
    for (auto& [id, phone] : phones_) {
        if (phone->amf_id) {
            network_.send_n2(context_release_request(
                phone->ids(), phone->session_ids(), Cause::kReleaseByGateway));
        }
    }
    for (auto& [spi, sa] : sas_) {
        if (sa->established && !sa->closing) {
            sa->requests.clear();
            sa->sent.clear();
            request(*sa, ike::kInformational, {ike::delete_ike()}, {});
        }
    }
}

void Gateway::n2_message(const Bytes& data) {
    auto message = decode_downlink(data);
    if (!message) {
        spdlog::warn("n2: a message that cannot be read");
        network_.send_n2(error_indication(std::nullopt, std::nullopt, Cause::kUnspecified));
        return;
    }
    using Kind = Downlink::Kind;
    switch (message->kind) {
        case Kind::SetupAccepted:
            amf_ = std::move(message->amf);
            ready_ = true;
            spdlog::info(
                "n2: AMF \"{}\" took the NG Setup, {} GUAMI", amf_.name, amf_.guamis.size());
            return;
        case Kind::SetupRefused:
            spdlog::error("n2: the AMF refused the NG Setup: {}", message->cause);
            return;
        case Kind::ErrorIndication:
            spdlog::warn("n2: the AMF reports an error: {}", message->cause);
            return;
        case Kind::Other:
            spdlog::warn("n2: procedure {} is not one of this gateway's", message->procedure);
            network_.send_n2(error_indication(std::nullopt, std::nullopt, Cause::kUnspecified));
            return;
        default:
            break;
    }
    Phone* phone = message->ran_ue_id ? find(*message->ran_ue_id) : nullptr;
    if (phone == nullptr && message->kind == Kind::ContextRelease) { // only the AMF's ID
        for (const auto& [id, candidate] : phones_) {
            if (candidate->amf_id == message->amf_ue_id) {
                phone = candidate.get();
            }
        }
    }
    if (phone == nullptr || (phone->amf_id && *phone->amf_id != message->amf_ue_id)) {
        if (message->kind == Kind::ContextRelease && message->ran_ue_id) {
            network_.send_n2(context_release_complete(
                {.amf = message->amf_ue_id, .ran = *message->ran_ue_id}, {}));
            return;
        }
        network_.send_n2(
            error_indication(message->amf_ue_id, message->ran_ue_id, Cause::kUnspecified));
        return;
    }
    phone->amf_id = message->amf_ue_id;
    if (phone->releasing && message->kind != Kind::ContextRelease) {
        return; // the release that is on its way ends it
    }
    switch (message->kind) {
        case Kind::Nas:
            nas_to_phone(*phone, message->nas);
            break;
        case Kind::ContextSetup:
            context_setup(*phone, *message);
            break;
        case Kind::SessionSetup:
        case Kind::SessionModify: {
            const bool modify_it = message->kind == Kind::SessionModify;
            auto job = std::make_shared<Job>();
            job->kind = modify_it ? Job::Kind::Modify : Job::Kind::SetUp;
            job->ids = phone->ids();
            job->open = message->sessions.size();
            if (!message->nas.empty()) {
                nas_to_phone(*phone, message->nas);
            }
            const auto id = phone->ran_id;
            for (const auto& session : message->sessions) {
                if (phone = find(id); phone == nullptr) {
                    break;
                }
                if (modify_it) {
                    modify(*phone, session, job);
                } else {
                    set_up(*phone, session, job);
                }
            }
            break;
        }
        case Kind::SessionRelease: {
            if (!message->nas.empty()) {
                nas_to_phone(*phone, message->nas);
            }
            release_sessions(*phone, message->released_sessions);
            break;
        }
        case Kind::ContextRelease:
            spdlog::info("phone {}: the AMF releases it ({})", phone->ran_id, message->cause);
            finish_release(*phone);
            break;
        default:
            break;
    }
}

// The AMF lets the phone go: it is told, and the AMF gets its answer when the phone has answered or
// did not answer.
void Gateway::finish_release(Phone& phone) {
    const auto ids = phone.ids();
    const auto sessions = phone.session_ids();
    const auto complete = [this, ids, sessions] {
        network_.send_n2(context_release_complete(ids, sessions));
    };
    if (phone.eap_open) { // still registering: the NAS message before this one said why
        send_eap(phone, eap::result(eap::kFailure, phone.eap_id));
    }
    const auto ran_id = phone.ran_id;
    for (const auto id : sessions) {
        remove_session(phone, id);
    }
    const auto sa = sas_.find(std::exchange(phone.sa, 0));
    if (sa == sas_.end() || !sa->second->established || sa->second->closing) {
        if (sa != sas_.end()) {
            sa->second->phone = 0; // its last answer can still be asked for; tick() ends it
            sa->second->closing = true;
        }
        remove(phone);
        complete();
        return;
    }
    // The signalling SA stays until the phone has answered: the last NAS message can be on its way.
    phone.releasing = true;
    phone.deadline = Clock::time_point::max();
    sa->second->phone = 0;
    delete_sa(*sa->second, [this, complete, ran_id] {
        complete();
        if (auto* left = find(ran_id); left != nullptr) {
            remove(*left);
        }
    });
}

void Gateway::context_setup(Phone& phone, Downlink& message) {
    phone.context = std::make_shared<Job>();
    phone.context->kind = Job::Kind::Context;
    phone.context->ids = phone.ids();
    if (message.key.empty() || !phone.eap_open || phone.connected) {
        // Without the phone's EAP exchange the key has no use. Not seen from an AMF.
        network_.send_n2(context_setup_failure(phone.ids(), Cause::kAccessProcedureFailed));
        phone.context.reset();
        return;
    }
    phone.key = ike::Secret(std::move(message.key));
    phone.first_sessions = std::move(message.sessions);
    if (!message.nas.empty()) {
        phone.waiting.push_back(std::move(message.nas)); // over TCP, when it is there
    }
    if (settings_.node.trusted) {
        phone.notified = true;
        send_eap(phone, eap::notification(++phone.eap_id, settings_.outer_address));
    } else {
        send_eap(phone, eap::result(eap::kSuccess, phone.eap_id));
    }
}

void Gateway::answer(const Job& job) {
    switch (job.kind) {
        case Job::Kind::Context:
            network_.send_n2(context_setup_response(job.ids, job.results));
            break;
        case Job::Kind::SetUp:
            network_.send_n2(session_setup_response(job.ids, job.results));
            break;
        case Job::Kind::Modify:
            network_.send_n2(session_modify_response(job.ids, job.results));
            break;
    }
}

// TS 23.502 4.12.5 steps 4 to 6: a child SA for the session, then its NAS message.
void Gateway::set_up(Phone& phone, const SessionRequest& asked, std::shared_ptr<Job> job) {
    const auto finish = [this, job, id = asked.id](std::optional<Tunnel> tunnel,
                                                   std::vector<std::uint8_t> flows,
                                                   long cause) {
        if (!tunnel) {
            ++counters_.sessions_failed;
        }
        job->results.push_back({.id = id,
                                .downlink = tunnel,
                                .flows = std::move(flows),
                                .failed_flows = {},
                                .cause = cause});
        if (--job->open == 0) {
            answer(*job);
        }
    };
    const auto sa = sas_.find(phone.sa);
    if (sa == sas_.end() || !phone.connected || !asked.uplink || asked.id < 1 || asked.id > 15 ||
        phone.sessions.contains(asked.id)) {
        spdlog::warn("phone {}: session {} is refused", phone.ran_id, asked.id);
        finish(std::nullopt, {}, Cause::kUnspecified);
        return;
    }
    auto& session = phone.sessions[asked.id];
    session.id = asked.id;
    session.uplink = *asked.uplink;
    for (const auto& flow : asked.flows) {
        session.flows[flow.qfi] = flow.qos;
    }
    do {
        session.teid = ike::get32(ike::random(4), 0);
    } while (session.teid == 0 || !teids_.insert(session.teid).second);

    const auto spi = new_spi();
    const auto nonce = ike::random(32);
    Payload nonce_payload{.type = ike::kNonce, .body = nonce};
    ike::TrafficSelector ours, phones; // everything
    if (settings_.narrow_selectors) {
        ours.from = ours.to = settings_.inner.user_plane(asked.id);
        phones.from = phones.to = phone.inner;
    }
    request(
        *sa->second,
        ike::kCreateChildSa,
        {ike::sa(ike::child_offer(settings_.esp, spi)),
         std::move(nonce_payload),
         ike::traffic_selectors(ike::kTsI, {ours}),
         ike::traffic_selectors(ike::kTsR, {phones}),
         qos(session, true),
         up_address(settings_.inner.user_plane(asked.id))},
        [this, finish, spi, nonce, ran_id = phone.ran_id, id = asked.id, nas = asked.nas](
            const std::vector<Payload>* payloads) {
            auto* phone = find(ran_id);
            const auto it = phone ? phone->sessions.find(id) : decltype(phone->sessions.end()){};
            if (phone == nullptr || it == phone->sessions.end() || payloads == nullptr) {
                spis_.erase(spi); // released in between, or the phone is gone
                finish(std::nullopt, {}, Cause::kConnectionLost);
                return;
            }
            auto& session = it->second;
            const auto error = ike::error_in(*payloads);
            const auto* sa_body = ike::find(*payloads, ike::kSa);
            const auto* nonce_r = ike::find(*payloads, ike::kNonce);
            const auto proposals = sa_body ? ike::parse_sa(sa_body->body) : std::nullopt;
            const auto choice = proposals && proposals->size() == 1
                                    ? ike::choose_child(*proposals, settings_.esp)
                                    : std::nullopt;
            const auto& own = *sas_.at(phone->sa);
            bool ok = !error && choice && nonce_r != nullptr;
            if (ok) {
                const auto keys = ike::derive_child(own.keys, choice->cipher, nonce, nonce_r->body);
                ChildSa child{.outer_gateway = settings_.outer_address,
                              .outer_phone = own.peer.ip,
                              .nat_port_gateway = own.nat ? settings_.nat_port : std::uint16_t{0},
                              .nat_port_phone = own.nat ? own.peer.port : std::uint16_t{0},
                              .inner_gateway = settings_.inner.user_plane(id),
                              .inner_phone = phone->inner,
                              .spi_in = spi,
                              .spi_out = choice->peer_spi,
                              .reqid = next_reqid_++,
                              .cipher = choice->cipher};
                ok = ipsec_.add(child,
                                {.encr_in = keys.encr_r,
                                 .integ_in = keys.integ_r,
                                 .encr_out = keys.encr_i,
                                 .integ_out = keys.integ_i});
                if (ok) {
                    session.sa = child;
                } else { // the phone has it, we do not
                    request(*sas_.at(phone->sa), ike::kInformational, {ike::delete_esp({spi})}, {});
                }
            }
            if (!ok) {
                spdlog::warn("phone {}: no SA for session {} (notification {})",
                             ran_id,
                             id,
                             error.value_or(0));
                spis_.erase(spi);
                remove_session(*phone, id);
                finish(std::nullopt,
                       {},
                       error == ike::kNoResourcesOverN3gpp ? Cause::kResourcesNotAvailable
                                                           : Cause::kAccessProcedureFailed);
                return;
            }
            Path path{.pdu_session = id, .phone = phone->inner, .uplink = session.uplink};
            std::vector<std::uint8_t> flows;
            for (const auto& [qfi, characteristics] : session.flows) {
                path.flows |= std::uint64_t{1} << qfi;
                flows.push_back(qfi);
            }
            user_plane_.set(session.teid, path);
            spdlog::info(
                "phone {}: session {} up, {}", ran_id, id, ike::describe(session.sa->cipher));
            finish(Tunnel{.ip = settings_.n3_address, .teid = session.teid}, std::move(flows), 0);
            if (!nas.empty()) {
                nas_to_phone(*phone, nas);
            }
        });
}

Payload Gateway::qos(const Session& session, bool default_sa) const {
    eap::QosInfo info{
        .pdu_session = session.id, .qfis = {}, .default_sa = default_sa, .additional = {}};
    for (const auto& [qfi, characteristics] : session.flows) {
        info.qfis.push_back(qfi);
        // One SA takes all the flows of a session, so the phone gets the demands of the one with
        // the highest priority (the lowest value).
        if (settings_.node.trusted &&
            (!info.additional || characteristics.priority < info.additional->priority)) {
            info.additional = characteristics;
        }
    }
    return ike::notify(ike::k5gQosInfo, eap::qos_info(info));
}

// TS 23.502 4.12.6a, TS 24.502 7.6.
void Gateway::modify(Phone& phone, const SessionRequest& asked, std::shared_ptr<Job> job) {
    const auto finish = [this, job](SessionResult result) {
        job->results.push_back(std::move(result));
        if (--job->open == 0) {
            answer(*job);
        }
    };
    const auto it = phone.sessions.find(asked.id);
    if (it == phone.sessions.end() || !it->second.sa) {
        finish({.id = asked.id,
                .downlink = {},
                .flows = {},
                .failed_flows = {},
                .cause = Cause::kUnknownSession});
        return;
    }
    Session wanted = it->second;
    if (asked.uplink) {
        wanted.uplink = *asked.uplink;
    }
    SessionResult result{.id = asked.id,
                         .downlink = Tunnel{.ip = settings_.n3_address, .teid = wanted.teid},
                         .flows = {},
                         .failed_flows = {},
                         .cause = Cause::kAccessProcedureFailed};
    for (const auto& flow : asked.flows) {
        wanted.flows[flow.qfi] = flow.qos;
        result.flows.push_back(flow.qfi);
    }
    for (const auto qfi : asked.flows_to_release) {
        wanted.flows.erase(qfi);
    }
    const auto apply = [this, ran_id = phone.ran_id, wanted] {
        auto* phone = find(ran_id);
        const auto it = phone ? phone->sessions.find(wanted.id) : decltype(phone->sessions.end()){};
        if (phone == nullptr || it == phone->sessions.end()) {
            return;
        }
        it->second.uplink = wanted.uplink;
        it->second.flows = wanted.flows;
        Path path{.pdu_session = wanted.id, .phone = phone->inner, .uplink = wanted.uplink};
        for (const auto& [qfi, characteristics] : wanted.flows) {
            path.flows |= std::uint64_t{1} << qfi;
        }
        user_plane_.set(wanted.teid, path);
    };
    if (asked.flows.empty() && asked.flows_to_release.empty()) {
        apply();
        finish(std::move(result));
        if (!asked.nas.empty()) {
            nas_to_phone(phone, asked.nas);
        }
        return;
    }
    request(*sas_.at(phone.sa),
            ike::kInformational,
            {ike::notify(ike::kUpSaInfo, {}, ike::kProtocolEsp, be32(wanted.sa->spi_in)),
             qos(wanted, true)},
            [this, apply, finish, result, nas = asked.nas, ran_id = phone.ran_id](
                const std::vector<Payload>* payloads) mutable {
                if (payloads == nullptr) {
                    result.downlink.reset();
                    result.cause = Cause::kConnectionLost;
                } else if (ike::error_in(*payloads)) {
                    result.failed_flows = std::move(result.flows);
                    result.flows.clear();
                } else {
                    apply();
                }
                finish(std::move(result));
                if (auto* phone = find(ran_id); phone != nullptr && !nas.empty()) {
                    nas_to_phone(*phone, nas);
                }
            });
}

void Gateway::release_sessions(Phone& phone, const std::vector<std::uint8_t>& ids) {
    std::vector<std::uint32_t> spis;
    for (const auto id : ids) {
        if (const auto it = phone.sessions.find(id); it != phone.sessions.end() && it->second.sa) {
            spis.push_back(it->second.sa->spi_in);
        }
        remove_session(phone, id);
    }
    const auto done = [this, all = phone.ids(), ids](const std::vector<Payload>*) {
        network_.send_n2(session_release_response(all, ids));
    };
    if (const auto sa = sas_.find(phone.sa); !spis.empty() && sa != sas_.end()) {
        request(*sa->second, ike::kInformational, {ike::delete_esp(spis)}, done);
    } else {
        done(nullptr);
    }
}

void Gateway::remove_session(Phone& phone, std::uint8_t id) {
    const auto it = phone.sessions.find(id);
    if (it == phone.sessions.end()) {
        return;
    }
    user_plane_.remove(it->second.teid);
    teids_.erase(it->second.teid);
    if (it->second.sa) {
        ipsec_.remove(*it->second.sa);
        spis_.erase(it->second.sa->spi_in);
    }
    phone.sessions.erase(it);
}

// ---- Phones ----

Gateway::Phone* Gateway::find(std::uint32_t ran_id) {
    const auto it = phones_.find(ran_id);
    return it == phones_.end() ? nullptr : it->second.get();
}

Gateway::Phone* Gateway::new_phone() {
    if (!ready_ || phones_.size() >= settings_.max_phones ||
        phones_.size() >= settings_.inner.phones()) {
        ++counters_.refused;
        return nullptr;
    }
    while (phones_.contains(next_ran_id_)) {
        ++next_ran_id_;
    }
    auto phone = std::make_unique<Phone>();
    phone->ran_id = next_ran_id_++;
    phone->deadline = clock_() + settings_.establishment;
    do {
        phone->inner = settings_.inner.base + InnerNetwork::kFirstPhone +
                       next_inner_++ % settings_.inner.phones();
    } while (inner_.contains(phone->inner));
    inner_[phone->inner] = phone->ran_id;
    ++counters_.registrations_started;
    return (phones_[phone->ran_id] = std::move(phone)).get();
}

// Everything that belongs to the phone, but not its IKE SA.
void Gateway::remove(Phone& phone) {
    for (const auto id : phone.session_ids()) {
        remove_session(phone, id);
    }
    if (phone.signalling) {
        ipsec_.remove(*phone.signalling);
        spis_.erase(phone.signalling->spi_in);
    }
    if (phone.connection >= 0) {
        connections_.erase(phone.connection);
        network_.close_nas(phone.connection);
    }
    inner_.erase(phone.inner);
    radius_states_.erase(phone.radius_state);
    const auto ran_id = phone.ran_id;
    phones_.erase(ran_id);
}

// The phone is gone, or has to go: the AMF is asked for the release, which removes the rest.
void Gateway::lost(Phone& phone, long cause) {
    if (phone.releasing) {
        return;
    }
    phone.releasing = true;
    if (phone.connected) {
        ++counters_.lost;
    }
    if (phone.context) { // it never got its answer
        network_.send_n2(context_setup_failure(phone.ids(), cause));
        phone.context.reset();
    }
    const auto ran_id = phone.ran_id;
    for (const auto id : phone.session_ids()) { // no traffic from now on
        user_plane_.remove(phone.sessions.at(id).teid);
    }
    if (phone.amf_id && ready_) {
        phone.deadline = clock_() + settings_.establishment;
        network_.send_n2(context_release_request(phone.ids(), phone.session_ids(), cause));
        return;
    }
    // The AMF does not know it, or is not there.
    phone.amf_id.reset();
    if (phone.eap_open) {
        send_eap(phone, eap::result(eap::kFailure, phone.eap_id));
    }
    if (const auto sa = sas_.find(phone.sa); sa != sas_.end()) {
        sa->second->phone = 0;
        if (sa->second->established) {
            delete_sa(*sa->second, {});
        } else {
            sa->second->closing = true;
        }
    }
    if (auto* left = find(ran_id); left != nullptr) {
        remove(*left);
    }
}

Location Gateway::location(const Phone& phone) const {
    Location out;
    if (const auto sa = sas_.find(phone.sa); sa != sas_.end()) {
        out.ip = sa->second->peer.ip;
        out.port = sa->second->peer.port;
    }
    out.tnap_id = phone.access_point;
    return out;
}

void Gateway::nas_to_phone(Phone& phone, const Bytes& nas) {
    if (phone.connection >= 0) {
        Bytes framed; // the envelope of TS 24.502 9.4
        ike::put16(framed, static_cast<std::uint16_t>(nas.size()));
        framed.insert(framed.end(), nas.begin(), nas.end());
        network_.send_nas(phone.connection, framed);
    } else if (phone.eap_open && !phone.notified && phone.key.size() == 0) {
        send_eap(phone, eap::nas(++phone.eap_id, nas));
    } else if (phone.waiting.size() < kMaxNasWaiting) {
        phone.waiting.push_back(nas);
    } else {
        spdlog::warn("phone {}: too many NAS messages are waiting", phone.ran_id);
    }
}

bool Gateway::nas_opened(int connection, std::uint32_t address) {
    const auto it = inner_.find(address);
    auto* phone = it == inner_.end() ? nullptr : find(it->second);
    if (phone == nullptr || !phone->signalling || phone->releasing) {
        return false;
    }
    if (phone->connection >= 0) { // the phone started a new one
        connections_.erase(phone->connection);
        network_.close_nas(phone->connection);
    }
    phone->connection = connection;
    phone->input.clear();
    connections_[connection] = phone->ran_id;
    const auto waiting = std::exchange(phone->waiting, {});
    for (const auto& nas : waiting) {
        nas_to_phone(*phone, nas);
    }
    return true;
}

void Gateway::nas_data(int connection, View data) {
    const auto it = connections_.find(connection);
    auto* phone = it == connections_.end() ? nullptr : find(it->second);
    if (phone == nullptr || !phone->amf_id || phone->releasing) {
        return;
    }
    auto& input = phone->input;
    input.insert(input.end(), data.begin(), data.end());
    std::size_t at = 0;
    while (input.size() - at >= 2) {
        const std::size_t size = ike::get16(input, at);
        if (input.size() - at - 2 < size) {
            break;
        }
        const auto start = input.begin() + static_cast<std::ptrdiff_t>(at + 2);
        if (size > 0) {
            network_.send_n2(
                uplink_nas_transport(settings_.node,
                                     phone->ids(),
                                     {start, start + static_cast<std::ptrdiff_t>(size)},
                                     location(*phone)));
        }
        at += 2 + size;
    }
    input.erase(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(at));
}

void Gateway::nas_closed(int connection) {
    if (const auto it = connections_.find(connection); it != connections_.end()) {
        if (auto* phone = find(it->second); phone != nullptr) {
            phone->connection = -1;
        }
        connections_.erase(it);
    }
}

// ---- EAP-5G ----

void Gateway::eap_5g(Phone& phone, const eap::FiveG& message) {
    phone.eap_open = true;
    if (message.id == eap::kStop) { // TS 24.502 7.3.3.3
        send_eap(phone, eap::result(eap::kFailure, phone.eap_id));
        lost(phone, Cause::kUnspecified);
        return;
    }
    if (message.id == eap::kNotification && phone.notified) {
        send_eap(phone, eap::result(eap::kSuccess, phone.eap_id));
        return;
    }
    if (message.id != eap::kNas || message.nas.empty() || phone.releasing) {
        send_eap(phone, eap::result(eap::kFailure, phone.eap_id));
        lost(phone, Cause::kAccessProcedureFailed);
        return;
    }
    if (phone.initial_sent) {
        if (!phone.amf_id) {
            return; // the AMF has not said anything yet; it will
        }
        network_.send_n2(
            uplink_nas_transport(settings_.node, phone.ids(), message.nas, location(phone)));
        if (!phone.waiting.empty() &&
            phone.key.size() == 0) { // the AMF had said more than one thing
            const auto nas = std::move(phone.waiting.front());
            phone.waiting.pop_front();
            nas_to_phone(phone, nas);
        }
        return;
    }
    phone.initial_sent = true;
    if (message.an.ue_identity) {
        phone.identity = *message.an.ue_identity;
    }
    network_.send_n2(initial_ue_message(settings_.node,
                                        phone.ran_id,
                                        message.nas,
                                        location(phone),
                                        message.an.cause.value_or(4),
                                        message.an.plmn,
                                        message.an.guami));
}

void Gateway::send_eap(Phone& phone, const Bytes& packet) {
    phone.eap_open = false;
    const bool success = packet[0] == eap::kSuccess, failure = packet[0] == eap::kFailure;
    if (!settings_.node.trusted) {
        const auto sa = sas_.find(phone.sa);
        if (sa == sas_.end() || !sa->second->waiting) {
            return;
        }
        const auto id = *std::exchange(sa->second->waiting, std::nullopt);
        respond(*sa->second, ike::kIkeAuth, id, {{.type = ike::kEap, .body = packet}});
        return;
    }
    if (!phone.radius) {
        return;
    }
    radius::Answer answer{.code = success   ? radius::kAccessAccept
                                  : failure ? radius::kAccessReject
                                            : radius::kAccessChallenge,
                          .eap = packet,
                          .state = success || failure ? Bytes{} : phone.radius_state,
                          .recv_key = {},
                          .send_key = {}};
    ike::Secret key; // K_TNAP is the PMK (TS 33.501 7A.2.1)
    const Bytes zeros(32, 0);
    if (success) {
        key = trusted_key(phone.key, 0x02);
        answer.recv_key = key;
        answer.send_key = zeros;
    }
    const auto client = settings_.access_points.find(phone.radius_ip);
    if (client == settings_.access_points.end()) { // taken out during the login
        return;
    }
    const auto& secret = client->second;
    phone.radius_answer =
        radius::answer(*phone.radius,
                       answer,
                       View(reinterpret_cast<const std::uint8_t*>(secret.data()), secret.size()));
    network_.send_radius(phone.radius_ip, phone.radius_port, phone.radius_answer);
}

void Gateway::follow(const Settings& next) {
    settings_.narrow_selectors = next.narrow_selectors;
    settings_.max_phones = next.max_phones;
    settings_.cookie_threshold = next.cookie_threshold;
    settings_.retransmit = next.retransmit;
    settings_.retransmissions = next.retransmissions;
    settings_.establishment = next.establishment;
    settings_.liveness = next.liveness;
    settings_.access_points = next.access_points;
}

void Gateway::radius_message(std::uint32_t ip, std::uint16_t port, View datagram) {
    const auto client = settings_.access_points.find(ip);
    if (!settings_.node.trusted || client == settings_.access_points.end()) {
        ++counters_.radius_dropped;
        return;
    }
    const View secret(reinterpret_cast<const std::uint8_t*>(client->second.data()),
                      client->second.size());
    auto request = radius::parse_request(datagram, secret);
    const auto packet = request ? eap::parse(request->eap) : std::nullopt;
    if (!packet || packet->code != eap::kResponse) {
        ++counters_.radius_dropped;
        return;
    }
    const auto refuse = [&] {
        const auto failure = eap::result(eap::kFailure, packet->identifier);
        network_.send_radius(ip,
                             port,
                             radius::answer(*request,
                                            {.code = radius::kAccessReject,
                                             .eap = failure,
                                             .state = {},
                                             .recv_key = {},
                                             .send_key = {}},
                                            secret));
    };
    if (packet->type == eap::kTypeIdentity) {
        for (const auto& [state, id] : radius_states_) { // the same request once more
            const auto* old = find(id);
            if (old != nullptr && old->radius && old->radius_ip == ip &&
                old->radius->authenticator == request->authenticator) {
                network_.send_radius(ip, port, old->radius_answer);
                return;
            }
        }
        auto* phone = new_phone();
        if (phone == nullptr) {
            refuse();
            return;
        }
        phone->radius_state = ike::random(16);
        radius_states_[phone->radius_state] = phone->ran_id;
        phone->radius_ip = ip;
        phone->radius_port = port;
        phone->access_point = hardware_address(request->called_station);
        if (phone->access_point.empty()) {
            phone->access_point = be32(ip); // the access point did not give its own
        }
        phone->eap_id = static_cast<std::uint8_t>(packet->identifier + 1);
        phone->radius = std::move(request);
        send_eap(*phone, eap::start(phone->eap_id));
        return;
    }
    const auto it = radius_states_.find(request->state);
    auto* phone = it == radius_states_.end() ? nullptr : find(it->second);
    if (phone == nullptr || phone->radius_ip != ip) {
        refuse();
        return;
    }
    if (phone->radius->authenticator == request->authenticator) {
        if (!phone->eap_open) {
            network_.send_radius(ip, port, phone->radius_answer);
        }
        return;
    }
    const auto message = eap::parse_5g(*packet);
    if (packet->identifier != phone->eap_id || phone->eap_open) {
        ++counters_.radius_dropped;
        return;
    }
    phone->radius = std::move(request);
    phone->radius_port = port;
    eap_5g(*phone, message.value_or(eap::FiveG{})); // an unknown one ends it
}

// ---- IKE ----

Bytes Gateway::cookie(const Peer& from, std::uint64_t spi, View nonce) const {
    Bytes data(nonce.begin(), nonce.end());
    ike::put32(data, from.ip);
    ike::put64(data, spi);
    return ike::prf(ike::kPrfSha256, cookie_secret_, data);
}

void Gateway::ike_message(const Peer& from, View datagram) {
    ike::Message message;
    const auto parsed = ike::parse(datagram, message);
    if (parsed != ike::Parse::Ok) {
        ++counters_.ike_dropped;
        return;
    }
    if (message.header.exchange == ike::kIkeSaInit) {
        sa_init(from, message, datagram);
        return;
    }
    const auto it = sas_.find(message.header.spi_r);
    if (it == sas_.end() || it->second->spi_i != message.header.spi_i ||
        !message.header.from_initiator()) {
        ++counters_.ike_dropped;
        return;
    }
    auto& sa = *it->second;
    const auto payloads = ike::open(sa.keys, datagram, message, true);
    if (!payloads) { // not from the phone: nothing changes
        ++counters_.ike_dropped;
        return;
    }
    sa.heard = clock_();
    if (!sa.established) {
        sa.peer = from; // the phone goes to port 4500 when it sees a NAT
    }
    const auto id = message.header.id;
    if (message.header.response()) {
        if (sa.sent.empty() || id != sa.next_id) {
            return;
        }
        sa.sent.clear();
        ++sa.next_id;
        const auto spi = sa.spi_r;
        const auto done = std::move(sa.requests.front().done);
        sa.requests.pop_front();
        if (done) {
            done(&*payloads);
        }
        if (const auto still = sas_.find(spi); still != sas_.end()) {
            send_next(*still->second);
        }
        return;
    }
    if (id + 1 == sa.expected && !sa.last_response.empty()) {
        network_.send_ike(from, sa.last_response); // it did not get there
        return;
    }
    if (id != sa.expected) {
        return;
    }
    ++sa.expected;
    sa.last_response.clear();
    for (const auto& payload : *payloads) {
        if (payload.critical && (payload.type < ike::kSa || payload.type > ike::kEap)) {
            respond(sa,
                    message.header.exchange,
                    id,
                    {ike::notify(ike::kUnsupportedCriticalPayload, Bytes{payload.type})});
            return;
        }
    }
    switch (message.header.exchange) {
        case ike::kIkeAuth:
            auth_request(sa, id, *payloads);
            break;
        case ike::kInformational:
            informational(sa, id, *payloads);
            break;
        default: // the phone does not rekey here; see the ADR
            respond(sa, message.header.exchange, id, {ike::notify(ike::kNoAdditionalSas)});
            break;
    }
}

void Gateway::sa_init(const Peer& from, const ike::Message& message, View datagram) {
    const auto& header = message.header;
    if (header.response() || !header.from_initiator() || header.id != 0 || header.spi_r != 0 ||
        header.spi_i == 0) {
        ++counters_.ike_dropped;
        return;
    }
    const std::pair start{header.spi_i, std::uint64_t{from.ip} << 16 | from.port};
    // RFC 7296 2.1: the same message is a repetition; another one from the same address with the
    // same SPI is a new attempt, for example of a phone that was switched off in between.
    if (const auto it = starts_.find(start); it != starts_.end()) {
        if (const auto& sa = *sas_.at(it->second); std::ranges::equal(sa.init_request, datagram)) {
            network_.send_ike(from, sa.init_response);
            return;
        }
    }
    const auto* sa_body = message.find(ike::kSa);
    const auto* ke_body = message.find(ike::kKe);
    const auto* nonce = message.find(ike::kNonce);
    const auto offer = sa_body ? ike::parse_sa(sa_body->body) : std::nullopt;
    const auto ke = ke_body ? ike::parse_ke(ke_body->body) : std::nullopt;
    const auto say = [&](const Payload& payload) {
        ike::Header out{.spi_i = header.spi_i,
                        .spi_r = 0,
                        .next = 0,
                        .exchange = ike::kIkeSaInit,
                        .flags = ike::kFlagResponse,
                        .id = 0};
        network_.send_ike(from, ike::encode(out, {payload}));
    };
    if (!offer || !ke || nonce == nullptr || nonce->body.size() < 16 || nonce->body.size() > 256) {
        say(ike::notify(ike::kInvalidSyntax));
        return;
    }
    std::size_t half_open = 0;
    for (const auto& [spi, sa] : sas_) {
        half_open += !sa->established;
    }
    if (half_open >= settings_.cookie_threshold) { // RFC 7296 2.6
        const auto expected = cookie(from, header.spi_i, nonce->body);
        const auto got = ike::find_notify(message.payloads, ike::kCookie);
        if (!got || !ike::equal(got->data, expected)) {
            say(ike::notify(ike::kCookie, expected));
            return;
        }
    }
    if (sas_.size() >= settings_.max_phones * 2) {
        ++counters_.refused;
        return;
    }
    const auto choice = ike::choose_ike(*offer, settings_.ike);
    if (!choice) {
        spdlog::warn("ike: {} offers no algorithms that are allowed here", ipv4_text(from.ip));
        ++counters_.refused;
        say(ike::notify(ike::kNoProposalChosen));
        return;
    }
    if (ke->first != choice->group) {
        Bytes group;
        ike::put16(group, choice->group);
        say(ike::notify(ike::kInvalidKePayload, group));
        return;
    }
    const ike::KeyExchange exchange(choice->group);
    const auto shared = exchange.shared(ke->second);
    if (!shared) {
        say(ike::notify(ike::kInvalidSyntax));
        return;
    }

    auto sa = std::make_unique<IkeSa>();
    sa->spi_i = header.spi_i;
    do {
        sa->spi_r = ike::get64(ike::random(8), 0);
    } while (sa->spi_r == 0 || sas_.contains(sa->spi_r));
    sa->peer = from;
    sa->init_request.assign(datagram.begin(), datagram.end());
    sa->nonce_i = nonce->body;
    sa->nonce_r = ike::random(32);
    sa->created = sa->heard = clock_();
    sa->keys = ike::derive_ike(*choice, *shared, sa->nonce_i, sa->nonce_r, sa->spi_i, sa->spi_r);

    const auto place = [](std::uint64_t spi_i,
                          std::uint64_t spi_r,
                          std::uint32_t ip,
                          std::uint16_t port) { // RFC 7296 2.23
        Bytes data;
        ike::put64(data, spi_i);
        ike::put64(data, spi_r);
        ike::put32(data, ip);
        ike::put16(data, port);
        return ike::sha1({data});
    };
    Payload nonce_payload{.type = ike::kNonce, .body = sa->nonce_r};
    std::vector<Payload> answer{ike::sa({choice->answer}),
                                ike::ke(choice->group, exchange.public_value()),
                                std::move(nonce_payload)};
    if (const auto to = ike::find_notify(message.payloads, ike::kNatDetectionDestinationIp)) {
        bool source_ok = false; // a phone with more than one address sends more than one
        for (const auto& payload : message.payloads) {
            const auto n =
                payload.type == ike::kNotify ? ike::parse_notify(payload.body) : std::nullopt;
            source_ok = source_ok || (n && n->type == ike::kNatDetectionSourceIp &&
                                      n->data == place(sa->spi_i, 0, from.ip, from.port));
        }
        sa->nat =
            !source_ok || to->data != place(sa->spi_i, 0, settings_.outer_address, from.local_port);
        answer.push_back(
            ike::notify(ike::kNatDetectionSourceIp,
                        place(sa->spi_i, sa->spi_r, settings_.outer_address, from.local_port)));
        answer.push_back(ike::notify(ike::kNatDetectionDestinationIp,
                                     place(sa->spi_i, sa->spi_r, from.ip, from.port)));
    }
    if (const auto hashes = ike::find_notify(message.payloads, ike::kSignatureHashAlgorithms)) {
        for (std::size_t i = 0; i + 1 < hashes->data.size(); i += 2) {
            sa->sha2 = sa->sha2 || ike::get16(hashes->data, i) == 2; // SHA2-256, RFC 7427 7
        }
        answer.push_back(ike::notify(ike::kSignatureHashAlgorithms, Bytes{0, 2}));
    }
    ike::Header out{.spi_i = sa->spi_i,
                    .spi_r = sa->spi_r,
                    .next = 0,
                    .exchange = ike::kIkeSaInit,
                    .flags = ike::kFlagResponse,
                    .id = 0};
    sa->init_response = ike::encode(out, answer);
    network_.send_ike(from, sa->init_response);
    starts_[start] = sa->spi_r;
    sas_[sa->spi_r] = std::move(sa);
}

void Gateway::respond(IkeSa& sa,
                      std::uint8_t exchange,
                      std::uint32_t id,
                      const std::vector<Payload>& payloads) {
    const ike::Header header{.spi_i = sa.spi_i,
                             .spi_r = sa.spi_r,
                             .next = 0,
                             .exchange = exchange,
                             .flags = ike::kFlagResponse,
                             .id = id};
    sa.last_response = ike::seal(sa.keys, header, payloads, false);
    network_.send_ike(sa.peer, sa.last_response);
}

void Gateway::refuse(IkeSa& sa, std::uint32_t id, std::uint16_t type) {
    ++counters_.refused;
    respond(sa, ike::kIkeAuth, id, {ike::notify(type)});
    sa.closing = true; // tick() ends it; until then its answer can be asked for again
    auto* phone = find(std::exchange(sa.phone, 0));
    if (phone != nullptr) {
        phone->sa = 0;
        lost(*phone, Cause::kAccessProcedureFailed);
    }
}

Payload Gateway::identity_payload() const {
    Bytes body;
    try {
        const auto ip = be32(parse_ipv4(settings_.identity));
        body = ike::id_body(ike::kIdIpv4, {reinterpret_cast<const char*>(ip.data()), ip.size()});
    } catch (const std::invalid_argument&) {
        body = ike::id_body(ike::kIdFqdn, settings_.identity);
    }
    return {.type = ike::kIdR, .body = std::move(body)};
}

void Gateway::take_offers(IkeSa& sa, const std::vector<Payload>& payloads) {
    if (const auto* body = ike::find(payloads, ike::kSa)) {
        sa.offer = ike::parse_sa(body->body).value_or(std::vector<ike::Proposal>{});
    }
    if (const auto* body = ike::find(payloads, ike::kConfig)) {
        const auto config = ike::parse_config(body->body);
        sa.configuration_asked = config && config->type == ike::kCfgRequest;
    }
}

void Gateway::auth_request(IkeSa& sa, std::uint32_t id, const std::vector<Payload>& payloads) {
    if (sa.established || sa.closing) {
        respond(sa, ike::kIkeAuth, id, {ike::notify(ike::kInvalidSyntax)});
        return;
    }
    take_offers(sa, payloads);
    const auto* auth_body = ike::find(payloads, ike::kAuth);
    const auto auth = auth_body ? ike::parse_auth(auth_body->body) : std::nullopt;
    if (sa.id_i.empty()) {
        const auto* identity = ike::find(payloads, ike::kIdI);
        if (identity == nullptr || identity->body.size() < 4) {
            refuse(sa, id, ike::kInvalidSyntax);
            return;
        }
        sa.id_i = identity->body;
        if (!settings_.node.trusted && !auth) {
            first_auth(sa, id, payloads);
            return;
        }
    }
    if (auth) {
        final_auth(sa, id, payloads, auth->first, auth->second);
        return;
    }
    const auto* body = ike::find(payloads, ike::kEap);
    const auto packet = body ? eap::parse(body->body) : std::nullopt;
    auto* phone = find(sa.phone);
    if (phone == nullptr || !packet || packet->code != eap::kResponse ||
        packet->identifier != phone->eap_id) {
        refuse(sa, id, ike::kAuthenticationFailed);
        return;
    }
    sa.waiting = id;
    eap_5g(*phone, eap::parse_5g(*packet).value_or(eap::FiveG{}));
}

// TS 24.502 7.3.2.1: no AUTH, so the phone wants EAP. The gateway shows who it is.
void Gateway::first_auth(IkeSa& sa, std::uint32_t id, const std::vector<Payload>& payloads) {
    auto* phone = new_phone();
    if (phone == nullptr) {
        // The timer of TS 24.502 9.3.1.7 is left out: the phone uses its own.
        refuse(sa, id, ike::kCongestion);
        return;
    }
    phone->sa = sa.spi_r;
    sa.phone = phone->ran_id;
    const auto idr = identity_payload();
    std::vector<Payload> answer{idr};
    if (ike::find(payloads, ike::kCertReq) != nullptr) {
        Bytes body{4}; // X.509 Certificate - Signature
        body.insert(body.end(), identity_->certificate().begin(), identity_->certificate().end());
        answer.push_back({.type = ike::kCert, .body = std::move(body)});
    }
    const auto [method, signature] = identity_->sign(
        ike::signed_octets(sa.keys.prf, sa.init_response, sa.nonce_i, sa.keys.pr, idr.body),
        sa.sha2);
    answer.push_back(ike::auth(method, signature));
    phone->eap_id = 1;
    answer.push_back({.type = ike::kEap, .body = eap::start(phone->eap_id)});
    respond(sa, ike::kIkeAuth, id, answer);
}

// The phone has the key of the AMF: TS 24.502 7.3.2.2 and 7.3A.3.2.
void Gateway::final_auth(IkeSa& sa,
                         std::uint32_t id,
                         const std::vector<Payload>& payloads,
                         std::uint8_t method,
                         const Bytes& value) {
    auto* phone = find(sa.phone);
    ike::Secret trusted;
    const auto octets =
        ike::signed_octets(sa.keys.prf, sa.init_request, sa.nonce_r, sa.keys.pi, sa.id_i);
    if (settings_.node.trusted) { // whose key it is, IDi says
        const View name = View(sa.id_i).subspan(4);
        for (const auto& [ran_id, candidate] : phones_) {
            if (candidate->sa != 0 || candidate->key.size() == 0 || candidate->releasing) {
                continue;
            }
            const auto bare = bare_identity(candidate->identity);
            auto nai = identity_nai(bare);
            const std::string_view text(reinterpret_cast<const char*>(name.data()), name.size());
            const bool same =
                std::ranges::equal(bare, name) ||
                (!nai.empty() &&
                 same_name(nai, nai.contains('@') ? text : text.substr(0, text.find('@'))));
            if (!same) {
                continue;
            }
            auto key = trusted_key(candidate->key, 0x01);
            // Two phones can have given the same identity: the key says which one it is.
            if (ike::equal(ike::shared_key_mic(sa.keys.prf, key, octets), value)) {
                phone = candidate.get();
                trusted = std::move(key);
                break;
            }
        }
    }
    const View key = settings_.node.trusted ? View(trusted) : phone ? View(phone->key) : View{};
    if (phone == nullptr || key.empty() || method != ike::kAuthSharedKey ||
        !ike::equal(ike::shared_key_mic(sa.keys.prf, key, octets), value)) {
        spdlog::warn("ike: {} has a wrong AUTH", ipv4_text(sa.peer.ip));
        refuse(sa, id, ike::kAuthenticationFailed);
        return;
    }
    phone->sa = sa.spi_r;
    sa.phone = phone->ran_id;

    auto choice = ike::choose_child(sa.offer, settings_.esp);
    if (!choice) {
        spdlog::warn("phone {}: it offers no ESP algorithms that are allowed", phone->ran_id);
        refuse(sa, id, ike::kNoProposalChosen);
        return;
    }
    const auto* tsi = ike::find(payloads, ike::kTsI);
    const auto* tsr = ike::find(payloads, ike::kTsR);
    if ((tsi && !ike::parse_traffic_selectors(tsi->body)) ||
        (tsr && !ike::parse_traffic_selectors(tsr->body))) {
        refuse(sa, id, ike::kTsUnacceptable);
        return;
    }
    const auto spi = new_spi();
    choice->answer.spi = be32(spi);
    const auto keys = ike::derive_child(sa.keys, choice->cipher, sa.nonce_i, sa.nonce_r);
    const ChildSa child{.outer_gateway = settings_.outer_address,
                        .outer_phone = sa.peer.ip,
                        .nat_port_gateway = sa.nat ? settings_.nat_port : std::uint16_t{0},
                        .nat_port_phone = sa.nat ? sa.peer.port : std::uint16_t{0},
                        .inner_gateway = settings_.inner.nas(),
                        .inner_phone = phone->inner,
                        .spi_in = spi,
                        .spi_out = choice->peer_spi,
                        .reqid = next_reqid_++,
                        .cipher = choice->cipher};
    // The kernel knows an SA to the phone by address and SPI. A phone that comes back can take the
    // SPI that it had, while its released connection still waits for the answer to its end.
    for (const auto& [ran_id, old] : phones_) {
        if (old->releasing && old->signalling &&
            old->signalling->outer_phone == child.outer_phone &&
            old->signalling->spi_out == child.spi_out) {
            ipsec_.remove(*old->signalling);
            spis_.erase(old->signalling->spi_in);
            old->signalling.reset();
        }
    }
    if (!ipsec_.add(child,
                    {.encr_in = keys.encr_i,
                     .integ_in = keys.integ_i,
                     .encr_out = keys.encr_r,
                     .integ_out = keys.integ_r})) {
        spis_.erase(spi);
        refuse(sa, id, ike::kTemporaryFailure);
        return;
    }
    phone->signalling = child;

    if (!sa.configuration_asked) {
        spdlog::warn("phone {}: it did not ask for an address, it gets one", phone->ran_id);
    }
    const auto idr = identity_payload();
    std::vector<Payload> answer;
    if (settings_.node.trusted) {
        answer.push_back(idr);
    }
    answer.push_back(ike::auth(
        ike::kAuthSharedKey,
        ike::shared_key_mic(
            sa.keys.prf,
            key,
            ike::signed_octets(sa.keys.prf, sa.init_response, sa.nonce_i, sa.keys.pr, idr.body))));
    answer.push_back(
        ike::config({.type = ike::kCfgReply,
                     .attributes = {{ike::kInternalIp4Address, be32(phone->inner)},
                                    {ike::kInternalIp4Netmask, be32(settings_.inner.mask())}}}));
    answer.push_back(ike::sa({choice->answer}));
    answer.push_back(
        ike::traffic_selectors(ike::kTsI, {{.from = phone->inner, .to = phone->inner}}));
    answer.push_back(ike::traffic_selectors(
        ike::kTsR, {{.from = settings_.inner.nas(), .to = settings_.inner.nas()}}));
    Bytes port;
    ike::put16(port, settings_.nas_port);
    answer.push_back(ike::notify(ike::kNasIp4Address, be32(settings_.inner.nas())));
    answer.push_back(ike::notify(ike::kNasTcpPort, port));
    sa.established = true;
    respond(sa, ike::kIkeAuth, id, answer);
    signalling_ready(*phone);
}

void Gateway::signalling_ready(Phone& phone) {
    phone.connected = true;
    ++counters_.connected;
    spdlog::info("phone {}: connected from {}, inner address {}, {}",
                 phone.ran_id,
                 ipv4_text(sas_.at(phone.sa)->peer.ip),
                 ipv4_text(phone.inner),
                 ike::describe(phone.signalling->cipher));
    const auto job = std::exchange(phone.context, nullptr);
    if (!job) {
        return;
    }
    const auto sessions = std::exchange(phone.first_sessions, {});
    job->open = sessions.size();
    if (sessions.empty()) {
        answer(*job);
    }
    const auto id = phone.ran_id;
    for (const auto& session : sessions) {
        if (auto* still = find(id); still != nullptr) {
            set_up(*still, session, job);
        }
    }
}

void Gateway::informational(IkeSa& sa, std::uint32_t id, const std::vector<Payload>& payloads) {
    std::vector<Payload> answer;
    bool all = false;
    auto* phone = find(sa.phone);
    for (const auto& payload : payloads) {
        const auto what =
            payload.type == ike::kDelete ? ike::parse_delete(payload.body) : std::nullopt;
        if (!what) {
            continue;
        }
        if (what->protocol == ike::kProtocolIke) {
            all = true;
            continue;
        }
        std::vector<std::uint32_t> ours; // RFC 7296 1.4.1: the other half of each pair
        for (const auto spi : what->spis) {
            for (const auto session : phone ? phone->session_ids() : std::vector<std::uint8_t>{}) {
                if (const auto& child = phone->sessions.at(session).sa;
                    child && child->spi_out == spi) {
                    ours.push_back(child->spi_in);
                    remove_session(*phone, session);
                    break;
                }
            }
            all = all || (phone && phone->signalling && phone->signalling->spi_out == spi);
        }
        if (!ours.empty()) {
            answer.push_back(ike::delete_esp(ours));
        }
    }
    respond(sa, ike::kInformational, id, answer);
    if (all) { // TS 24.502 7.4.3.2
        sa.closing = true;
        sa.phone = 0;
        if (phone != nullptr) {
            phone->sa = 0;
            lost(*phone, Cause::kConnectionLost);
        }
    }
}

void Gateway::request(IkeSa& sa,
                      std::uint8_t exchange,
                      std::vector<Payload> payloads,
                      Answer done) {
    sa.requests.push_back(
        {.exchange = exchange, .payloads = std::move(payloads), .done = std::move(done)});
    if (sa.sent.empty()) {
        send_next(sa);
    }
}

void Gateway::send_next(IkeSa& sa) {
    if (sa.requests.empty() || !sa.sent.empty()) {
        return;
    }
    const auto& next = sa.requests.front();
    const ike::Header header{.spi_i = sa.spi_i,
                             .spi_r = sa.spi_r,
                             .next = 0,
                             .exchange = next.exchange,
                             .flags = 0,
                             .id = sa.next_id};
    sa.sent = ike::seal(sa.keys, header, next.payloads, false);
    sa.tries = 0;
    sa.again = clock_() + settings_.retransmit;
    network_.send_ike(sa.peer, sa.sent);
}

void Gateway::delete_sa(IkeSa& sa, std::function<void()> done) {
    sa.closing = true;
    const auto spi = sa.spi_r;
    request(sa,
            ike::kInformational,
            {ike::delete_ike()},
            [this, spi, done = std::move(done)](const std::vector<Payload>*) {
                if (done) {
                    done();
                }
                if (const auto it = sas_.find(spi); it != sas_.end()) {
                    drop(*it->second);
                }
            });
}

void Gateway::drop(IkeSa& sa) {
    // What still waits for an answer hears that there is none, after the SA is gone.
    const auto requests = std::exchange(sa.requests, {});
    const auto phone = sa.phone;
    const auto spi = sa.spi_r;
    std::erase_if(starts_, [&](const auto& entry) { return entry.second == spi; });
    sas_.erase(spi);
    if (auto* left = find(phone); left != nullptr) {
        left->sa = 0;
    }
    for (const auto& waiting : requests) {
        if (waiting.done) {
            waiting.done(nullptr);
        }
    }
    if (auto* left = find(phone); left != nullptr) {
        lost(*left, Cause::kConnectionLost);
    }
}

std::uint32_t Gateway::new_spi() {
    std::uint32_t spi = 0;
    do {
        spi = ike::get32(ike::random(4), 0);
    } while (spi < 256 || !spis_.insert(spi).second); // RFC 4303 2.1: 1 to 255 are reserved
    return spi;
}

void Gateway::tick() {
    const auto now = clock_();
    std::vector<std::uint64_t> all;
    all.reserve(sas_.size());
    for (const auto& [spi, sa] : sas_) {
        all.push_back(spi);
    }
    for (const auto spi : all) {
        const auto it = sas_.find(spi);
        if (it == sas_.end()) {
            continue;
        }
        auto& sa = *it->second;
        if (!sa.sent.empty()) {
            if (now < sa.again) {
                continue;
            }
            if (++sa.tries > settings_.retransmissions) {
                spdlog::info("ike: {} does not answer", ipv4_text(sa.peer.ip));
                drop(sa);
                continue;
            }
            sa.again = now + settings_.retransmit * (1U << std::min(sa.tries, 6U));
            network_.send_ike(sa.peer, sa.sent);
            continue;
        }
        if (!sa.established || sa.closing) {
            if (now - (sa.closing ? sa.heard : sa.created) >= settings_.establishment) {
                drop(sa);
            }
            continue;
        }
        if (now - sa.heard < settings_.liveness) {
            continue;
        }
        const auto* phone = find(sa.phone); // ESP packets are a sign of life too
        std::uint64_t packets = 0;
        if (phone != nullptr && phone->signalling) {
            packets = ipsec_.received(*phone->signalling);
            for (const auto& [id, session] : phone->sessions) {
                packets += session.sa ? ipsec_.received(*session.sa) : 0;
            }
        }
        if (std::exchange(sa.packets, packets) != packets) {
            sa.heard = now;
            continue;
        }
        request(sa, ike::kInformational, {}, {});
    }
    std::vector<std::uint32_t> late;
    for (const auto& [id, phone] : phones_) {
        if ((!phone->connected || phone->releasing) && now >= phone->deadline) {
            late.push_back(id);
        }
    }
    for (const auto id : late) {
        auto* phone = find(id);
        if (phone == nullptr) {
            continue;
        }
        if (!phone->releasing) {
            spdlog::info("phone {}: not connected in time", id);
            lost(*phone, Cause::kAccessProcedureFailed);
        } else { // the AMF did not answer the request for a release
            phone->releasing = false;
            phone->amf_id.reset();
            lost(*phone, Cause::kUnspecified);
        }
    }
}

} // namespace non3gpp
