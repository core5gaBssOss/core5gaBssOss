#include "control.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <exception>
#include <regex>
#include <resip/stack/Contents.hxx>
#include <rutil/BaseException.hxx>
#include <utility>

#include "ims_sip/identity.hpp"
#include "ims_sip/relay.hpp"

namespace imsas {
namespace {

using nlohmann::json;

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

std::string upper(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

bool sctp_in_multipart(const resip::SipMessage& m) {
    const auto* body = m.getContents();
    return body != nullptr && isEqualNoCase(body->getType().type(), "multipart") &&
           upper(text(body->getBodyData())).find("SCTP") != std::string::npos;
}

// DcEndpoint of TS29571_CommonData.yaml. A value that does not fit its pattern is left out.
json endpoint_of(const DataMedia& media) {
    static const std::regex kFingerprint(
        R"(^(SHA-1|SHA-224|SHA-256|SHA-384|SHA-512|MD5|MD2)\s[0-9A-F]{2}(:[0-9A-F]{2})+$)");
    static const std::regex kTlsId("^[A-Za-z0-9+/_-]{20,255}$");
    auto out = json::object();
    if (media.sctp_port && *media.sctp_port <= 65535) {
        out["sctpPort"] = *media.sctp_port;
    }
    for (const auto& fingerprint : media.fingerprints) {
        if (fingerprint.size() < 256 && std::regex_match(fingerprint, kFingerprint)) {
            out["fingerprints"].push_back(fingerprint);
        }
    }
    if (media.tls_id.size() < 256 && std::regex_match(media.tls_id, kTlsId)) {
        out["tlsId"] = media.tls_id;
    }
    if (const auto setup = upper(media.setup);
        setup == "ACTIVE" || setup == "PASSIVE" || setup == "ACTPASS") {
        out["securitySetup"] = setup;
    }
    return out;
}

// MediaInfo of TS29175_Nimsas_SessionEventControl.yaml. Its `streams` map has a DcEndpoint for each
// stream ID, though its description says DcStream: the YAML is followed, with an empty one.
json media_info(const DataMedia& media) {
    json spec{{"streams", json::object()}, {"receivedDcEndpoint", endpoint_of(media)}};
    std::map<std::string, json> applications; // their streams
    for (const auto& channel : media.channels) {
        spec["streams"][std::to_string(channel.stream)] = json::object();
        if (!channel.application.empty()) {
            applications[channel.application].push_back({{"streamId", channel.stream}});
        }
        if (const auto used_by = upper(channel.used_by);
            used_by == "SENDER" || used_by == "RECEIVER") {
            spec["bdcUsedBy"] = used_by;
        }
    }
    auto bindings = json::array();
    for (auto& [id, streams] : applications) {
        bindings.push_back({{"applicationId", id}, {"appDcInfoList", std::move(streams)}});
    }
    if (bindings.size() == 1) {
        spec["appBindingInfo"] = bindings.front();
    } else if (!bindings.empty()) {
        spec["multiAppBindingInfo"] = std::move(bindings);
    }
    return {{"mediaId", std::to_string(media.index)},
            {"mediaType", "DC"},
            {"dcMediaSpec", std::move(spec)}};
}

// Whose call it is and with whom.
Calls::Known start_of(const resip::SipMessage& m, const ims_sip::ServedUser& served) {
    Calls::Known out;
    out.about.user = served.user;
    out.originating = served.originating;
    if (m.exists(resip::h_PAssertedIdentities) && !m.header(resip::h_PAssertedIdentities).empty()) {
        out.about.calling =
            ims_sip::public_identity(m.header(resip::h_PAssertedIdentities).front().uri());
    }
    out.about.called = ims_sip::public_identity(m.header(resip::h_RequestLine).uri());
    return out;
}

// The served user is the calling or the called one; the DCSF looks its rights up by that identity.
json session_info(const Calls::Known& call) {
    const auto& calling = call.originating ? call.about.user : call.about.calling;
    const auto& called = call.originating ? call.about.called : call.about.user;
    json out{
        {"sessionCase", call.originating ? "ORIGINATING_IMS_SESSION" : "TERMINATING_IMS_SESSION"}};
    if (!calling.empty()) {
        out["callingIdentity"] = calling;
    }
    if (!called.empty()) {
        out["calledIdentity"] = called;
    }
    return out;
}

} // namespace

Control::Control(Calls& calls, Sip& sip, Ask ask, Later later)
    : calls_(calls), sip_(sip), ask_(std::move(ask)), later_(std::move(later)) {}

void Control::request(Message message) {
    try {
        const auto& m = *message;
        if (m.method() == resip::CANCEL && cancel(m)) {
            return;
        }
        if (m.method() != resip::ACK && m.method() != resip::CANCEL) {
            if (sctp_in_multipart(m)) {
                return sip_.send(ims_sip::make_answer(m, 415));
            }
            if (const auto sdp = sdp_of(m)) {
                return offer(std::move(message), *sdp);
            }
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("imsas: SIP request not understood: {}", error.getMessage().c_str());
        if (message && message->method() != resip::ACK) {
            sip_.send(ims_sip::make_answer(*message, 400));
        }
        return;
    }
    calls_.request(std::move(message));
}

// A CANCEL of an offer that waits: nothing was sent on yet.
bool Control::cancel(const resip::SipMessage& message) {
    std::shared_ptr<resip::SipMessage> request;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = std::ranges::find_if(waiting_, [&](const auto& entry) {
            return entry.second.request->method() == resip::INVITE &&
                   entry.second.request->getTransactionId() == message.getTransactionId();
        });
        if (it == waiting_.end()) {
            return false;
        }
        request = std::move(it->second.request);
        waiting_.erase(it);
    }
    sip_.send(ims_sip::make_answer(message, 200));
    sip_.send(ims_sip::make_answer(*request, 487));
    return true;
}

void Control::offer(Message message, const std::string& sdp) {
    const auto& m = *message;
    const auto data = data_media(sdp);
    if (data.empty()) {
        return calls_.request(std::move(message));
    }
    const bool initial = !m.header(resip::h_To).exists(resip::p_tag);
    std::optional<Calls::Known> call;
    if (!initial) {
        call = calls_.call_of(m);
    } else if (const auto served = ims_sip::served_user(m); served && !served->user.empty()) {
        call = start_of(m, *served);
    }

    Waiting waiting;
    auto media = json::object();
    for (const auto& one : data) {
        if (!call || !one.understood) {
            waiting.refused.insert(one.index);
        } else if (!std::ranges::includes(call->open, one.channels)) { // else: open already
            waiting.asked.insert(one.index);
            media[std::to_string(one.index)] = media_info(one);
        }
    }
    if (waiting.asked.empty()) {
        if (!waiting.refused.empty()) {
            set_sdp(*message, without_media(sdp, waiting.refused));
        }
        return calls_.request(std::move(message));
    }

    const auto session = initial ? sbi_core::generate_uuid_v4() : call->about.session;
    json notification{
        {"notificationEvent",
         {{"eventType", initial ? "SESSION_ESTABLISHMENT_REQUEST" : "MEDIA_CHANGE_REQUEST"}}},
        {"sessionId", session},
        {"sessionInfo", session_info(*call)},
        {"mediaInfoList", std::move(media)}};
    waiting.request = std::move(message);
    const auto request = waiting.request;
    const auto transaction = text(request->getTransactionId());
    {
        const std::scoped_lock lock(mutex_);
        if (!waiting_.emplace(session, std::move(waiting)).second) {
            // RFC 3261 14.2, RFC 3311 5.2: another offer of this call is still open.
            return sip_.send(ims_sip::make_answer(*request, 491));
        }
    }
    if (request->method() == resip::INVITE) {
        sip_.send(ims_sip::make_answer(*request, 100));
    }
    const bool taken =
        later_([this, session, transaction, user = call->about.user, note = notification] {
            decide(session, transaction, user, note);
        });
    if (!taken) {
        decide(session, transaction, {}, nullptr);
    }
}

// Asks the DCSF, unless there is no notification, and sends the request on.
void Control::decide(const std::string& session,
                     const std::string& transaction,
                     const std::string& user,
                     const json& notification) {
    bool taken = false;
    try {
        taken = !notification.is_null() && ask_(user, notification);
    } catch (const std::exception& error) {
        spdlog::warn("imsas: the DCSF could not be asked: {}", error.what());
    }
    // Held until the request is with Calls, so that a CANCEL finds it here or there.
    const std::scoped_lock lock(mutex_);
    const auto it = waiting_.find(session);
    if (it == waiting_.end() || text(it->second.request->getTransactionId()) != transaction) {
        return; // cancelled
    }
    auto waiting = std::move(it->second);
    waiting_.erase(it);
    if (!taken) {
        waiting.refused.merge(waiting.asked);
    }
    auto message = std::make_unique<resip::SipMessage>(*waiting.request);
    if (!waiting.refused.empty()) {
        spdlog::info("imsas: session {} goes on without {} of its data channel media",
                     session,
                     waiting.refused.size());
        set_sdp(*message, without_media(sdp_of(*message).value_or(""), waiting.refused));
    }
    calls_.request(std::move(message), session);
}

std::optional<Refusal> Control::instruct(const std::string& session, const json& data) {
    const std::scoped_lock lock(mutex_);
    const auto it = waiting_.find(session);
    if (it == waiting_.end()) {
        return Refusal{.status = 404,
                       .cause = {},
                       .detail = "no offer of this session waits for an instruction",
                       .pointer = {}};
    }
    if (data.at("sessionId") != session) {
        return Refusal{.status = 400,
                       .cause = "MANDATORY_IE_INCORRECT",
                       .detail = "not the session of the URI",
                       .pointer = "/sessionId"};
    }
    std::set<std::size_t> refused;
    for (const auto& [id, one] : data.at("mediaInstructionSet").items()) {
        const auto pointer = json::json_pointer("/mediaInstructionSet") / id;
        const auto& asked = it->second.asked;
        const auto media = std::ranges::find_if(
            asked, [&](std::size_t index) { return one.at("mediaId") == std::to_string(index); });
        if (media == asked.end()) {
            return Refusal{.status = 400,
                           .cause = "MEDIA_ID_NOT_FOUND",
                           .detail = "no data channel media of this offer",
                           .pointer = (pointer / "mediaId").to_string()};
        }
        const auto what = one.value("mediaInstruction", "");
        if (what != "REJECT_MEDIA") {
            return Refusal{.status = 501,
                           .cause = {},
                           .detail = "only REJECT_MEDIA is built: there is no media function",
                           .pointer = (pointer / "mediaInstruction").to_string()};
        }
        refused.insert(*media);
    }
    it->second.refused.merge(refused);
    return std::nullopt;
}

} // namespace imsas
