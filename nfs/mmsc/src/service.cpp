#include "service.hpp"

#include "sbi_core/uuid.hpp"

#include <openssl/evp.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

namespace mmsc {
namespace {

using event_charging::Mode;
using event_charging::Refusal;

std::uint64_t seconds_of(Service::Clock::time_point t) {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count());
}

// Names one submission: the originator and every octet of it, the client's Transaction-ID included.
std::string hash_of(const std::string& supi, const Bytes& octets) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                      EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1 ||
        EVP_DigestUpdate(ctx.get(), supi.c_str(), supi.size() + 1) != 1 ||
        EVP_DigestUpdate(ctx.get(), octets.data(), octets.size()) != 1 ||
        EVP_DigestFinal_ex(ctx.get(), digest.data(), &size) != 1) {
        throw std::runtime_error("SHA-256 failed");
    }
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (unsigned int i = 0; i < size; ++i) {
        out.push_back(kDigits[digest[i] >> 4U]);
        out.push_back(kDigits[digest[i] & 0x0FU]);
    }
    return out;
}

Pdu send_conf(const std::string& transaction, std::uint8_t status) {
    Pdu pdu(MessageType::kSendConf);
    pdu.set_text(FieldName::kTransactionId, transaction);
    pdu.set_octet(FieldName::kResponseStatus, status);
    return pdu;
}

Answer no_message(std::uint8_t status) {
    Pdu pdu(MessageType::kRetrieveConf);
    pdu.set_octet(FieldName::kRetrieveStatus, status);
    return {.status = 200, .pdu = pdu.encode(), .after = {}};
}

} // namespace

Service::Service(Rules rules,
                 Store& store,
                 Directory& directory,
                 event_charging::Client& charging,
                 Counted counted)
    : rules_(std::move(rules)), store_(store), directory_(directory), charging_(charging),
      counted_(std::move(counted)) {}

Answer Service::post(const std::string& address, const Bytes& octets) {
    const auto pdu = Pdu::decode(octets);
    if (!pdu) {
        return {.status = 400, .pdu = {}, .after = {}};
    }
    const auto type = static_cast<MessageType>(pdu->type());
    if (type != MessageType::kSendReq && type != MessageType::kAcknowledgeInd) {
        return {.status = 400, .pdu = {}, .after = {}};
    }
    const auto transaction = pdu->text(FieldName::kTransactionId);
    if (!transaction || transaction->empty()) { // mandatory, and an answer would need it
        return {.status = 400, .pdu = {}, .after = {}};
    }
    const auto who = directory_.by_address(address);
    if (!who) {
        spdlog::warn("mmsc: {} cannot be told: {}", address, who.error());
    }
    if (type == MessageType::kAcknowledgeInd) {
        return who && *who ? acknowledge(**who, *pdu)
                           : Answer{.status = who ? 403 : 503, .pdu = {}, .after = {}};
    }
    if (!who || !*who) {
        counted_("submission", who ? "unknown_phone" : "failed");
        return {.status = 200,
                .pdu = send_conf(*transaction,
                                 who ? ResponseStatus::kServiceDenied
                                     : ResponseStatus::kTransientNetworkProblem)
                           .encode(),
                .after = {}};
    }
    return submit(**who, *pdu, octets);
}

Answer Service::submit(const Subscriber& from, const Pdu& request, const Bytes& octets) {
    const auto transaction = *request.text(FieldName::kTransactionId);
    const auto answer = [&](std::uint8_t status, const char* result, const std::string& id = "") {
        counted_("submission", result);
        auto conf = send_conf(transaction, status);
        if (!id.empty()) {
            conf.set_text(FieldName::kMessageId, id);
        }
        return Answer{.status = 200, .pdu = conf.encode(), .after = {}};
    };
    if (request.version_major() != 1) { // MMS_ENC 6.14.1
        return answer(ResponseStatus::kUnsupportedMessage, "refused");
    }
    if (request.has(FieldName::kReplyCharging)) { // MMS_ENC table 1: SHALL reject
        return answer(ResponseStatus::kReplyChargingNotSupported, "refused");
    }
    if (request.content_type().empty() || !request.from()) {
        return answer(ResponseStatus::kFormatCorrupt, "refused");
    }
    if (request.content().size() > rules_.now()->max_content_octets) {
        return answer(ResponseStatus::kContentNotAccepted, "refused");
    }
    std::set<std::string> numbers;
    for (const auto field : {FieldName::kTo, FieldName::kCc, FieldName::kBcc}) {
        for (const auto& address : request.strings(field)) {
            const auto number = phone_number(address);
            if (!number || !number->starts_with('+')) {
                return answer(ResponseStatus::kAddressUnresolved, "unknown_recipient");
            }
            numbers.insert("msisdn-" + number->substr(1));
        }
    }
    if (numbers.empty()) {
        return answer(ResponseStatus::kFormatCorrupt, "refused");
    }
    if (numbers.size() > rules_.now()->max_recipients) {
        return answer(ResponseStatus::kServiceDenied, "refused");
    }

    const auto now = Clock::now();
    const auto now_seconds = seconds_of(now);
    const auto limit = now_seconds + static_cast<std::uint64_t>(rules_.now()->max_validity.count());
    const auto expiry = request.time(FieldName::kExpiry, now_seconds)
                            .value_or(now_seconds + static_cast<std::uint64_t>(
                                                        rules_.now()->default_validity.count()));
    const auto available =
        request.time(FieldName::kDeliveryTime, now_seconds).value_or(now_seconds);
    const auto expires = std::min(expiry, limit);
    if (expires <= now_seconds || available >= expires) {
        return answer(ResponseStatus::kFormatCorrupt, "refused");
    }

    Message message{.id = sbi_core::generate_uuid_v4() + "@" + rules_.now()->message_id_domain,
                    .originator = from,
                    .recipients = {},
                    .submission = request,
                    .submitted_at = now,
                    .available_at = Clock::time_point(std::chrono::seconds(available)),
                    .expires_at = Clock::time_point(std::chrono::seconds(expires))};
    for (const auto& number : numbers) {
        const auto who = directory_.by_number(number);
        if (!who) {
            spdlog::warn("mmsc: {} cannot be told: {}", number, who.error());
            return answer(ResponseStatus::kTransientNetworkProblem, "failed");
        }
        if (!*who) {
            return answer(ResponseStatus::kAddressUnresolved, "unknown_recipient");
        }
        if (std::ranges::none_of(message.recipients,
                                 [&](const auto& r) { return r.supi == (*who)->supi; })) {
            message.recipients.push_back(**who);
        }
    }

    const auto hash = hash_of(from.supi, octets);
    try {
        Stored earlier;
        if (!store_.add(message, hash, &earlier)) {
            return earlier.accepted
                       ? answer(ResponseStatus::kOk, "repeated", earlier.message.id)
                       : answer(ResponseStatus::kTransientFailure, "failed"); // still asking
        }
    } catch (const std::exception& e) {
        spdlog::error("mmsc: a message of {} is not stored: {}", from.supi, e.what());
        return answer(ResponseStatus::kTransientFailure, "failed");
    }
    const auto verdict =
        charging_.authorize({.mode = Mode::Iec,
                             .subscriber = from.supi,
                             .asked = submission_charging(message, rules_.now()->rating_group),
                             .unknown = {},
                             .key = hash});
    try {
        if (!verdict) {
            store_.remove(message.id);
            return verdict.error() == Refusal::NotCovered
                       ? answer(ResponseStatus::kLackOfPrepaid, "not_covered")
                       : answer(ResponseStatus::kTransientFailure, "failed");
        }
        store_.accept(message.id);
    } catch (const std::exception& e) {
        spdlog::error("mmsc: message {} is not settled: {}", message.id, e.what());
        return answer(ResponseStatus::kTransientFailure, "failed");
    }
    spdlog::info("mmsc: message {} of {} for {} recipient(s)",
                 message.id,
                 from.supi,
                 message.recipients.size());
    return answer(ResponseStatus::kOk, "ok", message.id);
}

Answer Service::get(const std::string& address, const std::string& target) {
    const auto slash = target.rfind('/');
    const auto id = slash == std::string::npos ? target : target.substr(slash + 1);
    const auto who = directory_.by_address(address);
    if (!who || !*who) {
        if (!who) {
            spdlog::warn("mmsc: {} cannot be told: {}", address, who.error());
        }
        counted_("retrieval", who ? "unknown_phone" : "failed");
        return no_message(who ? RetrieveStatus::kServiceDenied
                              : RetrieveStatus::kTransientNetworkProblem);
    }
    const auto& recipient = **who;
    const Key key{id, recipient.supi};
    std::optional<std::pair<Message, RecipientState>> found;
    try {
        found = store_.find(id, recipient.supi);
    } catch (const std::exception& e) {
        spdlog::error("mmsc: message {} cannot be read: {}", id, e.what());
        counted_("retrieval", "failed");
        return no_message(RetrieveStatus::kTransientFailure);
    }
    // Somebody else's message is as unknown as one that does not exist.
    if (!found || found->second == RecipientState::Retrieved ||
        found->first.available_at > Clock::now()) {
        counted_("retrieval", "not_found");
        return no_message(RetrieveStatus::kMessageNotFound);
    }
    const auto& message = found->first;
    const auto transaction = sbi_core::generate_uuid_v4();
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto [open, first] = open_.try_emplace(key);
        if (!first) {
            if (open->second.asking) {
                counted_("retrieval", "failed");
                return no_message(RetrieveStatus::kTransientFailure);
            }
            ++open->second.sending; // asked for again before it was acknowledged
            counted_("retrieval", "repeated");
            return deliver(key, message, open->second.transaction);
        }
        open->second.message = message;
        open->second.transaction = transaction;
        open->second.since = Clock::now();
    }
    event_charging::Ticket ticket; // already paid: nothing to ask and nothing to report
    if (found->second != RecipientState::Paid) {
        const auto part = [&](Delivery delivery) {
            return retrieval_charging(message, recipient, rules_.now()->rating_group, delivery);
        };
        const bool ecur = rules_.now()->retrieval_mode == Mode::Ecur;
        auto verdict = charging_.authorize({.mode = rules_.now()->retrieval_mode,
                                            .subscriber = recipient.supi,
                                            .asked = part(ecur ? Delivery::Asked : Delivery::Done),
                                            .unknown = part(Delivery::NotDone),
                                            .key = {}});
        bool noted = true;
        if (verdict && rules_.now()->retrieval_mode == Mode::Iec) {
            try {
                store_.set_state(id, recipient.supi, RecipientState::Paid);
            } catch (const std::exception& e) {
                spdlog::error("mmsc: message {} is paid by {} and that is not stored: {}",
                              id,
                              recipient.supi,
                              e.what());
                noted = false;
            }
        }
        if (!verdict || !noted) {
            const std::lock_guard<std::mutex> lock(mutex_);
            open_.erase(key);
            const bool refused = !verdict && verdict.error() == Refusal::NotCovered;
            counted_("retrieval", refused ? "not_covered" : "failed");
            return no_message(refused ? RetrieveStatus::kServiceDenied
                                      : RetrieveStatus::kTransientFailure);
        }
        ticket = std::move(*verdict);
    }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        auto& open = open_.at(key);
        open.ticket = std::move(ticket);
        open.asking = false;
        ++open.sending;
    }
    counted_("retrieval", "ok");
    return deliver(key, message, transaction);
}

Answer Service::deliver(const Key& key, const Message& message, const std::string& transaction) {
    const auto& mm = message.submission;
    Pdu pdu(MessageType::kRetrieveConf);
    pdu.set_text(FieldName::kTransactionId, transaction)
        .set_text(FieldName::kMessageId, message.id)
        .set_octet(FieldName::kRetrieveStatus, RetrieveStatus::kOk)
        .set_long_integer(FieldName::kDate, seconds_of(message.submitted_at));
    if (mm.octet(FieldName::kSenderVisibility) != 128) { // Hide
        pdu.set_from("+" + message.originator.gpsi.substr(sizeof("msisdn-") - 1) + "/TYPE=PLMN");
    }
    // Not Bcc: the others are not told of it.
    for (const auto field : {FieldName::kTo,
                             FieldName::kCc,
                             FieldName::kSubject,
                             FieldName::kMessageClass,
                             FieldName::kPriority,
                             FieldName::kApplicId,
                             FieldName::kReplyApplicId,
                             FieldName::kAuxApplicInfo,
                             FieldName::kContentClass,
                             FieldName::kDrmContent}) {
        pdu.copy(mm, field);
    }
    pdu.set_content_of(mm);
    return {.status = 200, .pdu = pdu.encode(), .after = [this, key](bool sent) {
                after_sending(key, sent);
            }};
}

void Service::after_sending(const Key& key, bool sent) {
    std::optional<Retrieval> failed;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto it = open_.find(key);
        if (it == open_.end()) {
            return; // acknowledged already
        }
        auto& open = it->second;
        --open.sending;
        if (sent) {
            open.sent = true;
            open.since = Clock::now();
        } else if (!open.sent && open.sending == 0) {
            failed = std::move(open);
            open_.erase(it);
        }
    }
    if (failed) {
        spdlog::info("mmsc: message {} did not reach {}", key.first, key.second);
        close(std::move(*failed), Delivery::NotDone);
    }
}

Answer Service::acknowledge(const Subscriber& from, const Pdu& indication) {
    const auto transaction = *indication.text(FieldName::kTransactionId);
    std::optional<Retrieval> done;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto it = std::ranges::find_if(open_, [&](const auto& entry) {
            return entry.first.second == from.supi && entry.second.transaction == transaction &&
                   !entry.second.asking;
        });
        if (it != open_.end()) {
            done = std::move(it->second);
            open_.erase(it);
        }
    }
    if (done) { // an unknown one is late or repeated: nothing to do, and no PDU answers this one
        const auto id = done->message.id;
        close(std::move(*done), Delivery::Done);
        try {
            store_.set_state(id, from.supi, RecipientState::Retrieved);
        } catch (const std::exception& e) {
            spdlog::error(
                "mmsc: that {} has message {} is not stored: {}", from.supi, id, e.what());
        }
    }
    return {.status = 200, .pdu = {}, .after = {}};
}

void Service::close(Retrieval retrieval, Delivery delivery) {
    const auto& recipient = retrieval.message.recipients.front();
    if (delivery == Delivery::Done) {
        try { // before the charge, so that a restart does not charge it twice
            store_.set_state(retrieval.message.id, recipient.supi, RecipientState::Paid);
        } catch (const std::exception& e) {
            spdlog::error("mmsc: message {} is charged to {} and that is not stored: {}",
                          retrieval.message.id,
                          recipient.supi,
                          e.what());
        }
    } else if (rules_.now()->retrieval_mode == Mode::Pec) {
        return; // nothing was delivered, and the CHF knows nothing of it
    }
    charging_.report(
        retrieval.ticket,
        retrieval_charging(retrieval.message, recipient, rules_.now()->rating_group, delivery));
}

void Service::sweep(Clock::time_point now) {
    std::vector<Retrieval> late;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = open_.begin(); it != open_.end();) {
            const auto& open = it->second;
            if (open.sent && open.sending == 0 &&
                now - open.since >= rules_.now()->acknowledge_time) {
                late.push_back(std::move(it->second));
                it = open_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& retrieval : late) {
        spdlog::info("mmsc: message {} was not acknowledged by {}",
                     retrieval.message.id,
                     retrieval.message.recipients.front().supi);
        close(std::move(retrieval), Delivery::Done);
    }
}

} // namespace mmsc
