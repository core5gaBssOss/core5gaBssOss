#include "event_charging/event_charging.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

namespace event_charging {

using nlohmann::json;

namespace {

using Request = sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging;

constexpr const char* kChargingData = "/nchf-convergedcharging/v3/chargingdata";

// ".../chargingdata/<ref>" of a 201, at the CHF this NF uses.
std::optional<std::string> resource_of(const sbi_core::http2::ClientResponse& resp,
                                       const std::string& chf_base_url) {
    const auto location = resp.headers.find("location");
    const auto slash =
        location == resp.headers.end() ? std::string::npos : location->second.rfind('/');
    if (slash == std::string::npos || slash + 1 == location->second.size()) {
        return std::nullopt;
    }
    return chf_base_url + kChargingData + location->second.substr(slash);
}

// What a 201 says about the units that were asked for: a session opens although the account is
// empty, and the answer says so for the rating group (TS 32.291 table 6.1.6.3.14-1).
enum class Granted { Yes, Refused, NoVerdict };
Granted granted(const std::string& asked, const std::string& answered) {
    const auto request = json::parse(asked).get<Request>();
    if (!request.multipleUnitUsage || request.multipleUnitUsage->empty()) {
        return Granted::Yes; // no units: the status code is the answer
    }
    sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging response;
    try {
        response =
            json::parse(answered).get<sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging>();
    } catch (const json::exception&) {
        return Granted::NoVerdict;
    }
    if (!response.multipleUnitInformation) {
        return Granted::NoVerdict;
    }
    using Code = sbi_gen::ResultCode_Nchf_ConvergedCharging;
    for (const auto& usage : *request.multipleUnitUsage) {
        const auto info =
            std::ranges::find_if(*response.multipleUnitInformation, [&](const auto& one) {
                return one.ratingGroup == usage.ratingGroup;
            });
        if (info == response.multipleUnitInformation->end()) {
            return Granted::NoVerdict;
        }
        const auto code = info->resultCode ? info->resultCode->value : std::string(Code::SUCCESS);
        if (code == Code::QUOTA_MANAGEMENT_NOT_APPLICABLE) {
            continue;
        }
        if (code != Code::SUCCESS) {
            return code == Code::RATING_FAILED ? Granted::NoVerdict : Granted::Refused;
        }
        if (!info->grantedUnit) {
            return Granted::NoVerdict;
        }
    }
    return Granted::Yes;
}

} // namespace

std::optional<Mode> parse_mode(std::string_view value) {
    if (value == "ECUR") {
        return Mode::Ecur;
    }
    if (value == "IEC") {
        return Mode::Iec;
    }
    if (value == "PEC") {
        return Mode::Pec;
    }
    return std::nullopt;
}

Client::Client(Policy policy, Consumer consumer, sbi_core::http2::TlsConfig tls)
    : policy_(std::move(policy)), consumer_(std::move(consumer)), client_(std::move(tls)) {
    client_.set_timeouts(policy_.timeout, policy_.timeout);
    if (!policy_.spool_dir.empty()) {
        // The entries name subscribers: for the owner only.
        std::filesystem::create_directories(policy_.spool_dir);
        std::filesystem::permissions(policy_.spool_dir, std::filesystem::perms::owner_all);
        spool_lock_ =
            ::open((policy_.spool_dir + "/lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (spool_lock_ < 0 || ::flock(spool_lock_, LOCK_EX | LOCK_NB) != 0) {
            if (spool_lock_ >= 0) {
                ::close(spool_lock_);
            }
            throw std::runtime_error(policy_.spool_dir +
                                     " cannot be written or is used by another process");
        }
        const std::lock_guard<std::mutex> lock(mutex_);
        load_spool_locked();
        if (!queue_.empty()) {
            spdlog::warn("{}: {} {} from before this start are not settled at the CHF yet",
                         policy_.log_name,
                         queue_.size(),
                         policy_.what);
        }
    }
    for (std::size_t i = 0; i < std::max<std::size_t>(1, policy_.workers); ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

Client::~Client() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& worker : workers_) {
        worker.join();
    }
    if (spool_lock_ >= 0) {
        ::close(spool_lock_);
    }
}

void Client::save(const Entry& entry) {
    if (policy_.spool_dir.empty()) {
        return;
    }
    const auto name = policy_.spool_dir + "/" + entry.id;
    {
        std::ofstream out(name + ".tmp", std::ios::trunc);
        out << json{{"state", static_cast<int>(entry.state)},
                    {"url", entry.url},
                    {"body", entry.body},
                    {"idempotencyKey", entry.idempotency_key},
                    {"supi", entry.subscriber},
                    {"releaseBody", entry.release_body},
                    {"releaseKey", entry.release_key}}
                   .dump();
        out.flush();
        if (!out) {
            spdlog::error("{}: the charging of the {} of {} is not in {}: a restart would lose it",
                          policy_.log_name,
                          policy_.what,
                          entry.subscriber,
                          policy_.spool_dir);
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(name + ".tmp", name + ".json", ec); // whole or not at all
    if (ec) {
        spdlog::error("{}: {}: {}", policy_.log_name, name, ec.message());
    }
}

void Client::drop(const std::string& id) {
    if (!policy_.spool_dir.empty()) {
        std::error_code ec;
        std::filesystem::remove(policy_.spool_dir + "/" + id + ".json", ec);
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    known_.erase(id);
}

void Client::load_spool_locked() {
    more_in_spool_ = false;
    std::error_code ec;
    for (const auto& file : std::filesystem::directory_iterator(policy_.spool_dir, ec)) {
        const auto id = file.path().stem().string();
        if (file.path().extension() != ".json" || known_.contains(id)) {
            continue;
        }
        if (queue_.size() >= policy_.max_queued) {
            more_in_spool_ = true;
            return;
        }
        std::ifstream in(file.path());
        const auto j = json::parse(in, nullptr, false);
        if (!j.is_object()) {
            spdlog::error(
                "{}: unreadable charging entry {}", policy_.log_name, file.path().string());

            std::filesystem::rename(file.path(), file.path().string() + ".damaged", ec);
            continue;
        }
        Entry entry;
        entry.id = id;
        entry.state = static_cast<Entry::State>(j.value("state", 2));
        entry.url = j.value("url", "");
        entry.body = j.value("body", "");
        entry.idempotency_key = j.value("idempotencyKey", "");
        entry.subscriber = j.value("supi", "");
        entry.release_body = j.value("releaseBody", "");
        entry.release_key = j.value("releaseKey", "");
        if (entry.state == Entry::State::Held) {
            entry.state = Entry::State::Outcome; // it will not be seen any more
        }
        known_.insert(id);
        queue_.emplace(Clock::now(), std::move(entry));
    }
}

std::string Client::request_body(Mode mode,
                                 const std::string& subscriber,
                                 std::uint32_t sequence,
                                 const json& service) const {
    json body{
        {"subscriberIdentifier", subscriber},
        {"nfConsumerIdentification",
         {{"nodeFunctionality", consumer_.node_functionality}, {"nFName", consumer_.instance_id}}},
        {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
        {"invocationSequenceNumber", sequence}};
    if (!consumer_.plmn_id.is_null()) {
        body["nfConsumerIdentification"]["nFPLMNID"] = consumer_.plmn_id;
    }
    if (mode != Mode::Ecur) {
        body["oneTimeEvent"] = true;
        body["oneTimeEventType"] = mode == Mode::Iec ? "IEC" : "PEC";
    }
    body.update(service);
    // Read back through the generated DTO, so a wrong shape fails here.
    const json checked = body.get<Request>();
    return checked.dump();
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
Client::post(const std::string& url, const std::string& body, const std::string& idempotency_key) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    // TS 29.500 5.2.8: a repeated request is recognised and not charged twice.
    req.headers.emplace(std::string(sbi_core::headers::kRequestInfo),
                        "idempotency-key=" + idempotency_key);
    req.body = body;
    return client_.send(req);
}

tl::expected<Ticket, Refusal> Client::authorize(const Event& event) {
    if (event.mode == Mode::Pec) {
        return Ticket{.mode = event.mode,
                      .subscriber = event.subscriber,
                      .resource = {},
                      .id = {},
                      .release_key = {}};
    }
    const auto unavailable = [&](const std::string& why) -> tl::expected<Ticket, Refusal> {
        spdlog::warn("{}: no charging verdict for the {} of {} ({}): {}",
                     policy_.log_name,
                     policy_.what,
                     event.subscriber,
                     why,
                     policy_.continue_on_chf_failure ? "carried uncharged" : "refused");
        if (policy_.continue_on_chf_failure) {
            return Ticket{};
        }
        return tl::unexpected(Refusal::ChfFailure);
    };
    const bool ecur = event.mode == Mode::Ecur;
    Entry entry;
    entry.id = sbi_core::generate_uuid_v4();
    entry.state = Entry::State::Asking;
    entry.url = policy_.chf_base_url + kChargingData;
    entry.idempotency_key = event.key.empty() ? entry.id : event.key;
    entry.subscriber = event.subscriber;
    try {
        entry.body = request_body(event.mode, event.subscriber, 1, event.asked);
        if (ecur) {
            entry.release_body = request_body(event.mode, event.subscriber, 2, event.unknown);
            entry.release_key = sbi_core::generate_uuid_v4();
        }
    } catch (const json::exception& e) {
        return unavailable(std::string("charging request: ") + e.what());
    }
    if (ecur) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            known_.insert(entry.id);
        }
        save(entry);
    }
    const auto resp = post(entry.url, entry.body, entry.idempotency_key);
    // Without a verdict the CHF may hold the money all the same: asked again, then given back.
    const bool no_verdict = !resp || resp->status >= 500;
    if (ecur && no_verdict) {
        enqueue(std::move(entry), policy_.retry_interval);
    } else if (ecur && resp->status != 201) {
        drop(entry.id);
    }
    if (!resp) {
        return unavailable(resp.error());
    }
    if (resp->status == 201) {
        if (!ecur) {
            return Ticket{};
        }
        const auto resource = resource_of(*resp, policy_.chf_base_url);
        if (!resource) {
            drop(entry.id);
            return unavailable("201 without a Location");
        }
        const auto verdict = granted(entry.body, resp->body);
        entry.state = verdict == Granted::Yes ? Entry::State::Held : Entry::State::Outcome;
        entry.url = *resource + "/release";
        entry.body = entry.release_body;
        entry.idempotency_key = entry.release_key;
        save(entry);
        if (verdict != Granted::Yes) {
            enqueue(std::move(entry), std::chrono::milliseconds(0)); // nothing happens: end it
            if (verdict == Granted::NoVerdict) {
                return unavailable("201 without a grant");
            }
            spdlog::info("{}: the CHF grants nothing for the {} of {}: {}",
                         policy_.log_name,
                         policy_.what,
                         event.subscriber,
                         resp->body);
            return tl::unexpected(Refusal::NotCovered);
        }
        return Ticket{.mode = event.mode,
                      .subscriber = event.subscriber,
                      .resource = *resource,
                      .id = entry.id,
                      .release_key = entry.release_key};
    }
    if (resp->status == 403) {
        const auto problem = json::parse(resp->body, nullptr, false);
        // TS 32.291 table 6.1.7.3-1: "the service can be allowed to the end user without any
        // charging".
        if (problem.is_object() && problem.contains("cause") &&
            problem.at("cause") == "CHARGING_NOT_APPLICABLE") {
            return Ticket{};
        }
        spdlog::info("{}: the CHF refused the {} of {}: {}",
                     policy_.log_name,
                     policy_.what,
                     event.subscriber,
                     resp->body);
        return tl::unexpected(Refusal::NotCovered);
    }
    return unavailable("the CHF answered " + std::to_string(resp->status));
}

void Client::report(const Ticket& ticket, const json& outcome) {
    if (!ticket.mode) {
        return;
    }
    Entry entry;
    entry.id = ticket.id.empty() ? sbi_core::generate_uuid_v4() : ticket.id;
    try {
        entry.body =
            request_body(*ticket.mode, ticket.subscriber, ticket.resource.empty() ? 1 : 2, outcome);
    } catch (const json::exception& e) {
        spdlog::error("{}: {} outcome of {} not charged: {}",
                      policy_.log_name,
                      policy_.what,
                      ticket.subscriber,
                      e.what());
        return;
    }
    entry.url = ticket.resource.empty() ? policy_.chf_base_url + kChargingData
                                        : ticket.resource + "/release";
    // The key it would be ended with after a restart: the CHF takes one of the two.
    entry.idempotency_key =
        ticket.release_key.empty() ? sbi_core::generate_uuid_v4() : ticket.release_key;
    entry.subscriber = ticket.subscriber;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        known_.insert(entry.id);
    }
    save(entry);
    enqueue(std::move(entry), std::chrono::milliseconds(0));
}

void Client::enqueue(Entry entry, std::chrono::milliseconds delay) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        // One that was sent already had its place.
        if (entry.attempts == 0 && queue_.size() >= policy_.max_queued) {
            known_.erase(entry.id);
            if (policy_.spool_dir.empty()) {
                spdlog::error("{}: {} outcome of {} not charged: {} already wait for the CHF "
                              "({})",
                              policy_.log_name,
                              policy_.what,
                              entry.subscriber,
                              queue_.size(),
                              entry.url);
            } else {
                more_in_spool_ = true;
            }
            return;
        }
        queue_.emplace(Clock::now() + delay, std::move(entry));
    }
    cv_.notify_one();
}

bool Client::send(Entry& entry) {
    ++entry.attempts;
    const auto resp = post(entry.url, entry.body, entry.idempotency_key);
    if (resp && resp->status == 201 && entry.state == Entry::State::Asking) {
        // The answer that was lost. The user was told that the event failed, so it is not charged.
        const auto resource = resource_of(*resp, policy_.chf_base_url);
        if (!resource) {
            return true;
        }
        entry.state = Entry::State::Outcome;
        entry.url = *resource + "/release";
        entry.body = entry.release_body;
        entry.idempotency_key = entry.release_key;
        save(entry);
        return send(entry);
    }
    if (resp && (resp->status == 201 || resp->status == 204)) {
        return true;
    }
    const auto why = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
    if (resp && resp->status == 404 && entry.attempts > 1) {
        spdlog::warn("{}: the CHF has ended the charging of the {} of {} already: {}",
                     policy_.log_name,
                     policy_.what,
                     entry.subscriber,
                     entry.url);
        return true;
    }
    // Any other 4xx will not change by asking again.
    if (resp && resp->status >= 400 && resp->status < 500 && resp->status != 401 &&
        resp->status != 408 && resp->status != 429) {
        if (entry.state != Entry::State::Asking) { // a refused Initial holds nothing
            spdlog::error("{}: the CHF refused the {} outcome of {}, {}: {}",
                          policy_.log_name,
                          policy_.what,
                          entry.subscriber,
                          entry.url,
                          why);
        }
        return true;
    }
    spdlog::warn("{}: {} outcome of {} not taken ({}), trying again",
                 policy_.log_name,
                 policy_.what,
                 entry.subscriber,
                 why);
    return false;
}

void Client::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        if (queue_.empty()) {
            if (stopping_) {
                return;
            }
            if (more_in_spool_) {
                load_spool_locked();
                continue;
            }
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty() || more_in_spool_; });
            continue;
        }
        auto next = queue_.begin();
        if (stopping_) {
            // What was tried already stays for the next start.
            Entry tried = next->second;
            if (tried.attempts > 0) {
                if (policy_.spool_dir.empty()) {
                    spdlog::error("{}: the CHF did not take the {} outcome of {}, {}",
                                  policy_.log_name,
                                  policy_.what,
                                  tried.subscriber,
                                  tried.url);
                }
                queue_.erase(next);
                continue;
            }
        } else if (next->first > Clock::now()) {
            const auto due = next->first;
            cv_.wait_until(lock, due);
            continue;
        }
        Entry entry = std::move(next->second);
        queue_.erase(next);
        lock.unlock();
        if (send(entry)) {
            drop(entry.id);
        } else {
            const auto delay = entry.attempts < policy_.report_attempts ? policy_.retry_interval
                                                                        : policy_.retry_later;
            enqueue(std::move(entry), delay);
        }
        lock.lock();
    }
}

} // namespace event_charging
