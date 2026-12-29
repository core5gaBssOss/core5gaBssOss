#include "uuaa.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace smf {

using nlohmann::json;

namespace {

constexpr std::uint8_t kIei = 0x72;
// TS 24.501 table 9.7.2.
constexpr std::uint8_t kEstablishmentRequest = 0xC1;
constexpr std::uint8_t kModificationRequest = 0xC9;
constexpr std::uint8_t kModificationReject = 0xCA;
constexpr std::uint8_t kModificationCommand = 0xCB;
constexpr std::uint8_t kAuthenticationCommand = 0xD8;
constexpr std::uint8_t kAuthenticationComplete = 0xD9;

constexpr std::uint8_t kNoPti = 0;

Bytes header(std::uint8_t pdu_session_id, std::uint8_t pti, std::uint8_t type) {
    return {0x2E, pdu_session_id, pti, type};
}
void append_lv_e(Bytes& out, const Bytes& contents) {
    out.push_back(static_cast<std::uint8_t>(contents.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(contents.size() & 0xFF));
    out.insert(out.end(), contents.begin(), contents.end());
}

} // namespace

tl::expected<UuaaSettings, std::string> parse_uuaa(const json& setting) {
    UuaaSettings out;
    try {
        out.enabled = setting.value("enabled", false);
        const auto in_range = [&](const char* name, std::int64_t fallback, std::int64_t most) {
            const auto value = setting.value(name, fallback);
            if (value < 1 || value > most) {
                throw std::out_of_range(std::string(name) + " must be 1 to " +
                                        std::to_string(most));
            }
            return std::chrono::milliseconds(value);
        };
        out.timeout = in_range("timeout_ms", 10000, 60000);
        out.t3594 = in_range("t3594_ms", 15000, 600000);
        for (const auto& one : setting.value("services", json::array())) {
            UuaaSettings::Service service{one.at("dnn").get<std::string>(), json()};
            if (one.contains("snssai")) {
                service.snssai = one.at("snssai");
                if (!service.snssai.is_object() || !service.snssai.contains("sst")) {
                    throw std::invalid_argument("services: a malformed snssai");
                }
            }
            out.services.push_back(std::move(service));
        }
        if (out.enabled && out.services.empty()) {
            throw std::invalid_argument("services must name the DNNs for UAS services");
        }
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

bool is_aerial_service(const UuaaSettings& settings, const std::string& dnn, const json& snssai) {
    const auto lower = [](std::string text) {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
        return text;
    };
    return std::ranges::any_of(settings.services, [&](const auto& service) {
        return lower(service.dnn) == lower(dnn) &&
               (service.snssai.is_null() ||
                (service.snssai.value("sst", -1) == snssai.value("sst", 0) &&
                 lower(service.snssai.value("sd", "")) == lower(snssai.value("sd", ""))));
    });
}

namespace {

// The container among the optional IEs of tables 8.3.1.1.1 and 8.3.7.1.1, from `at` on.
std::optional<Bytes> find_container(const Bytes& p, std::size_t at) {
    while (at < p.size()) {
        const auto iei = p[at];
        if ((iei & 0x80) != 0) {
            at += 1; // type 1 and 2
            continue;
        }
        if (iei == 0x59) {
            at += 2; // 5GSM cause, TV
            continue;
        }
        if (iei == 0x55 || iei == 0x13) {
            at += 3; // maximum number of packet filters, integrity protection data rate, TV
            continue;
        }
        const bool long_length = (iei & 0xF0) == 0x70; // TLV-E
        const std::size_t head = long_length ? 3 : 2;
        if (p.size() - at < head) {
            return std::nullopt;
        }
        const std::size_t length =
            long_length ? (static_cast<std::size_t>(p[at + 1]) << 8) | p[at + 2] : p[at + 1];
        at += head;
        if (length > p.size() - at) {
            return std::nullopt;
        }
        const auto from = p.begin() + static_cast<std::ptrdiff_t>(at);
        if (iei == kIei) {
            return Bytes(from, from + static_cast<std::ptrdiff_t>(length));
        }
        at += length;
    }
    return std::nullopt;
}

} // namespace

std::optional<Bytes> service_level_aa_of_request(const Bytes& p) {
    // The integrity protection maximum data rate is mandatory here, without IEI.
    return p.size() < 6 || p[3] != kEstablishmentRequest ? std::nullopt : find_container(p, 6);
}

std::optional<Bytes> service_level_aa_of_modification(const Bytes& p) {
    return p.size() < 4 || p[0] != 0x2E || p[3] != kModificationRequest ? std::nullopt
                                                                        : find_container(p, 4);
}

std::optional<Bytes> service_level_aa_of_complete(const Bytes& p) {
    if (p.size() < 6 || p[0] != 0x2E || p[3] != kAuthenticationComplete) {
        return std::nullopt;
    }
    const std::size_t length = (static_cast<std::size_t>(p[4]) << 8) | p[5];
    if (length > p.size() - 6) {
        return std::nullopt;
    }
    return Bytes(p.begin() + 6, p.begin() + 6 + static_cast<std::ptrdiff_t>(length));
}

Bytes service_level_authentication_command(std::uint8_t pdu_session_id, const Bytes& contents) {
    auto out = header(pdu_session_id, kNoPti, kAuthenticationCommand);
    append_lv_e(out, contents);
    return out;
}

Bytes service_level_aa_modification(std::uint8_t pdu_session_id,
                                    std::uint8_t pti,
                                    const Bytes& contents) {
    auto out = header(pdu_session_id, pti, kModificationCommand);
    append_service_level_aa(out, contents);
    return out;
}

Bytes modification_reject(std::uint8_t pdu_session_id, std::uint8_t pti, std::uint8_t cause) {
    auto out = header(pdu_session_id, pti, kModificationReject);
    out.push_back(cause);
    return out;
}

uas::ServiceLevelAa result_for_ue(const uas::UavLoginStep& result, bool only_c2) {
    const bool success = result.result == uas::UavLoginResult::Success;
    const auto overall = success ? uas::AaResult::Successful : uas::AaResult::Failed;
    uas::ServiceLevelAa out;
    out.payloads = result.payloads;
    if (success) {
        out.device_id = result.authorized_id;
    }
    if (only_c2) {
        out.c2_result = overall;
    } else {
        out.result = overall;
        out.c2_result = result.c2_result;
    }
    return out;
}

void append_service_level_aa(Bytes& message, const Bytes& contents) {
    message.push_back(kIei);
    append_lv_e(message, contents);
}

SessionUuaa::SessionUuaa(std::unique_ptr<uas::UavAuthentication> nef,
                         std::chrono::milliseconds t3594,
                         Send send,
                         Ended ended)
    : nef_(std::move(nef)), t3594_(t3594), send_(std::move(send)), ended_(std::move(ended)) {}

SessionUuaa::~SessionUuaa() {
    {
        const std::lock_guard lock(mutex_);
        runs_.clear(); // what is still to come finds nothing to do
    }
    threads_.stop(); // the timers too
    threads_.join();
}

void SessionUuaa::ask_uss(Session session, std::vector<uas::AaPayload> payloads) {
    auto run = std::make_shared<Run>();
    run->session = std::move(session);
    {
        const std::lock_guard lock(mutex_);
        runs_[run->session.ref] = run;
    }
    boost::asio::post(threads_,
                      [this, run, payloads = std::move(payloads)] { next(run, 0, payloads); });
}

void SessionUuaa::ask_ue(Session session, std::vector<uas::AaPayload> payloads) {
    auto run = std::make_shared<Run>();
    run->session = std::move(session);
    {
        const std::lock_guard lock(mutex_);
        runs_[run->session.ref] = run;
    }
    boost::asio::post(threads_,
                      [this, run, payloads = std::move(payloads)] { tell_ue(run, 0, payloads); });
}

bool SessionUuaa::answered(const std::string& ref, const Bytes& contents) {
    const auto aa = uas::decode_service_level_aa(contents);
    if (!aa.has_value() || aa->payloads.empty()) {
        spdlog::warn("smf: smContextRef {}: the UE sent no payload for its USS", ref);
        return false;
    }
    const std::lock_guard lock(mutex_);
    const auto it = runs_.find(ref);
    if (it == runs_.end() || it->second->message.empty()) {
        return false;
    }
    const auto run = it->second;
    run->message.clear();
    boost::asio::post(threads_, [this, run, step = ++run->step, payloads = aa->payloads] {
        next(run, step, payloads);
    });
    return true;
}

void SessionUuaa::forget(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    runs_.erase(ref);
}

bool SessionUuaa::busy_with(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    return runs_.contains(ref);
}

bool SessionUuaa::current(const RunPtr& run, std::uint64_t step) {
    const auto it = runs_.find(run->session.ref);
    return it != runs_.end() && it->second == run && run->step == step;
}

void SessionUuaa::next(const RunPtr& run,
                       std::uint64_t step,
                       const std::vector<uas::AaPayload>& payloads) {
    // Only this step uses the login, and the next one comes after it.
    const auto result = nef_->next(run->session.login, payloads);
    if (result.result == uas::UavLoginResult::GoesOn) {
        tell_ue(run, step, result.payloads);
    } else {
        end(run, step, result);
    }
}

void SessionUuaa::tell_ue(const RunPtr& run,
                          std::uint64_t step,
                          const std::vector<uas::AaPayload>& payloads) {
    uas::ServiceLevelAa aa;
    aa.payloads = payloads;
    {
        const std::lock_guard lock(mutex_);
        if (!current(run, step)) {
            return;
        }
        run->message = service_level_authentication_command(run->session.pdu_session_id,
                                                            uas::encode_service_level_aa(aa));
        run->sent = 0;
        step = ++run->step;
    }
    send(run, step);
}

void SessionUuaa::send(const RunPtr& run, std::uint64_t step) {
    constexpr int kMostSent = 5; // TS 24.501 6.3.1A.4 a)
    Bytes message;
    {
        const std::lock_guard lock(mutex_);
        if (!current(run, step)) {
            return;
        }
        if (run->sent < kMostSent) {
            message = run->message;
            ++run->sent;
        }
    }
    if (message.empty() || !send_(run->session.ref, message)) {
        spdlog::warn("smf: smContextRef {}: the UE does not answer its USS", run->session.ref);
        uas::UavLoginStep none;
        end(run, step, none);
        return;
    }
    const auto timer = std::make_shared<boost::asio::steady_timer>(threads_, t3594_);
    timer->async_wait([this, timer, run, step](const auto& error) {
        if (!error) {
            send(run, step);
        }
    });
}

void SessionUuaa::end(const RunPtr& run, std::uint64_t step, const uas::UavLoginStep& result) {
    {
        const std::lock_guard lock(mutex_);
        if (!current(run, step)) {
            return;
        }
        runs_.erase(run->session.ref);
    }
    try {
        ended_(run->session, result);
    } catch (const std::exception& e) {
        spdlog::error("smf: smContextRef {}: after its UUAA: {}", run->session.ref, e.what());
    }
}

} // namespace smf
