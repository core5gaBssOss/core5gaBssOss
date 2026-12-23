#include "sms_charging.hpp"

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

namespace smsf {

using nlohmann::json;

namespace {

constexpr const char* kChargingData = "/nchf-convergedcharging/v3/chargingdata";

// The sMSresult of an SMS whose outcome is not known: TS 24.011 table 8.4 #41, Temporary failure.
constexpr std::uint8_t kOutcomeUnknown = 41;

// ".../chargingdata/<ref>" of a 201, at the CHF this SMSF uses.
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

// The digits of an RP address: TON/NPI octet, then semi-octets, 0xF as filler.
std::string rp_address_digits(const sms_core::Bytes& address) {
    static constexpr std::string_view kDigits = "0123456789*#abc";
    std::string out;
    for (std::size_t i = 1; i < address.size(); ++i) {
        for (const int nibble : {address[i] & 0x0F, address[i] >> 4}) {
            if (nibble < 0x0F) {
                out.push_back(kDigits[static_cast<std::size_t>(nibble)]);
            }
        }
    }
    return out;
}

bool international_number(const sms_core::TpAddress& address) {
    return address.type_of_number() == 0b001 && address.digits.size() >= 5 &&
           address.digits.size() <= 15 &&
           std::all_of(address.digits.begin(), address.digits.end(), [](char c) {
               return c >= '0' && c <= '9';
           });
}

// A short code or a national number. (An alphanumeric one has no digits and is left out.)
json other_address(const sms_core::TpAddress& address) {
    return json{{"sMaddressType", "OTHER"}, {"sMaddressData", address.digits}};
}

} // namespace

std::optional<ChargingMode> parse_charging_mode(std::string_view value) {
    if (value == "ECUR") {
        return ChargingMode::Ecur;
    }
    if (value == "IEC") {
        return ChargingMode::Iec;
    }
    if (value == "PEC") {
        return ChargingMode::Pec;
    }
    return std::nullopt;
}

std::optional<std::uint8_t> data_coding_scheme_of(std::span<const std::uint8_t> tpdu, bool submit) {
    // TS 23.040 9.2.2.2 SMS-SUBMIT: first octet, TP-MR, TP-DA, TP-PID, TP-DCS;
    // 9.2.2.1 SMS-DELIVER: first octet, TP-OA, TP-PID, TP-DCS.
    const std::size_t address_at = submit ? 2 : 1;
    if (tpdu.size() <= address_at) {
        return std::nullopt;
    }
    std::size_t consumed = 0;
    if (!sms_core::decode_tp_address(tpdu.subspan(address_at), consumed)) {
        return std::nullopt;
    }
    const std::size_t dcs_at = address_at + consumed + 1;
    return dcs_at < tpdu.size() ? std::optional<std::uint8_t>(tpdu[dcs_at]) : std::nullopt;
}

json sms_charging_information(const ChargedSms& sms, std::optional<std::uint8_t> failure) {
    json info = json::object();
    json served = json::object();
    json other = json::object();
    if (sms.gpsi) {
        served[sms.mobile_originated ? "originatorGPSI" : "recipientGPSI"] = *sms.gpsi;
    }
    if (sms.other_party && !sms.other_party->digits.empty()) {
        if (international_number(*sms.other_party)) {
            other[sms.mobile_originated ? "recipientGPSI" : "originatorGPSI"] =
                "msisdn-" + sms.other_party->digits;
        } else if (sms.mobile_originated) {
            other["recipientOtherAddresses"] =
                json::array({{{"recipientAddressInfo", other_address(*sms.other_party)}}});
        } else {
            other["originatorOtherAddress"] = other_address(*sms.other_party);
        }
    }
    auto& originator = sms.mobile_originated ? served : other;
    auto& recipient = sms.mobile_originated ? other : served;
    if (sms.mobile_originated) {
        originator["sMOriginatorInterface"] = json{{"interfaceType", "MOBILE_ORIGINATING"}};
    } else {
        recipient["sMDestinationInterface"] = json{{"interfaceType", "MOBILE_TERMINATING"}};
    }
    if (!originator.empty()) {
        info["originatorInfo"] = originator;
    }
    if (!recipient.empty()) {
        info["recipientInfo"] = json::array({recipient});
    }
    if (sms.pei) {
        info["userEquipmentInfo"] = *sms.pei;
    }
    if (sms.user_location) {
        info["userLocationinfo"] = *sms.user_location;
    }
    if (sms.ue_time_zone) {
        info["uetimeZone"] = *sms.ue_time_zone;
    }
    if (sms.rat_type) {
        info["rATType"] = *sms.rat_type;
    }
    if (const auto sc = rp_address_digits(sms.service_centre); !sc.empty()) {
        info["sMSCAddress"] = sc;
    }
    if (sms.data_coding_scheme) {
        info["sMDataCodingScheme"] = *sms.data_coding_scheme;
    }
    info["sMMessageType"] = sms.mobile_originated ? "SUBMISSION" : "DELIVERY";
    if (sms.message_reference) {
        info["messageReference"] = std::to_string(*sms.message_reference);
    }
    if (failure) {
        info["sMSresult"] =
            *failure; // "the result of the attempted SM transaction, if unsuccessful"
    }
    return info;
}

SmsCharging::SmsCharging(ChargingPolicy policy,
                         std::string smsf_instance_id,
                         json plmn_id,
                         sbi_core::http2::TlsConfig tls)
    : policy_(std::move(policy)), smsf_instance_id_(std::move(smsf_instance_id)),
      plmn_id_(std::move(plmn_id)), client_(std::move(tls)) {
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
                                     " cannot be written or is used by another SMSF");
        }
        const std::lock_guard<std::mutex> lock(mutex_);
        load_spool_locked();
        if (!queue_.empty()) {
            spdlog::warn("smsf: {} SMS from before this start are not settled at the CHF yet",
                         queue_.size());
        }
    }
    for (std::size_t i = 0; i < std::max<std::size_t>(1, policy_.workers); ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

SmsCharging::~SmsCharging() {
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

void SmsCharging::save(const Entry& entry) {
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
                    {"supi", entry.supi},
                    {"releaseBody", entry.release_body},
                    {"releaseKey", entry.release_key}}
                   .dump();
        out.flush();
        if (!out) {
            spdlog::error(
                "smsf: the charging of an SMS of {} is not in {}: a restart would lose it",
                entry.supi,
                policy_.spool_dir);
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(name + ".tmp", name + ".json", ec); // whole or not at all
    if (ec) {
        spdlog::error("smsf: {}: {}", name, ec.message());
    }
}

void SmsCharging::drop(const std::string& id) {
    if (!policy_.spool_dir.empty()) {
        std::error_code ec;
        std::filesystem::remove(policy_.spool_dir + "/" + id + ".json", ec);
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    known_.erase(id);
}

void SmsCharging::load_spool_locked() {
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
            spdlog::error("smsf: unreadable charging entry {}", file.path().string());
            std::filesystem::rename(file.path(), file.path().string() + ".damaged", ec);
            continue;
        }
        Entry entry;
        entry.id = id;
        entry.state = static_cast<Entry::State>(j.value("state", 2));
        entry.url = j.value("url", "");
        entry.body = j.value("body", "");
        entry.idempotency_key = j.value("idempotencyKey", "");
        entry.supi = j.value("supi", "");
        entry.release_body = j.value("releaseBody", "");
        entry.release_key = j.value("releaseKey", "");
        if (entry.state == Entry::State::Held) {
            entry.state = Entry::State::Outcome; // it will not be seen any more
        }
        known_.insert(id);
        queue_.emplace(Clock::now(), std::move(entry));
    }
}

json SmsCharging::request_body(const ChargedSms& sms,
                               std::uint32_t sequence,
                               std::optional<std::uint8_t> failure) const {
    // TS 32.274 table 6.2a.1.2.1.1. No Multiple Unit Usage: that is for more than one SMS.
    json body{{"subscriberIdentifier", sms.supi},
              {"nfConsumerIdentification",
               {{"nodeFunctionality", "SMSF"}, {"nFName", smsf_instance_id_}}},
              {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
              {"invocationSequenceNumber", sequence},
              {"sMSChargingInformation", sms_charging_information(sms, failure)}};
    if (!plmn_id_.is_null()) {
        body["nfConsumerIdentification"]["nFPLMNID"] = plmn_id_;
    }
    if (policy_.mode != ChargingMode::Ecur) {
        body["oneTimeEvent"] = true;
        body["oneTimeEventType"] = policy_.mode == ChargingMode::Iec ? "IEC" : "PEC";
    }
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

tl::expected<sbi_core::http2::ClientResponse, std::string> SmsCharging::post(
    const std::string& url, const std::string& body, const std::string& idempotency_key) {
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

tl::expected<ChargingTicket, ChargingRefusal> SmsCharging::authorize(const ChargedSms& sms) {
    if (sms.mobile_originated ? !policy_.charge_mo : !policy_.charge_mt) {
        return ChargingTicket{};
    }
    if (policy_.mode == ChargingMode::Pec) {
        return ChargingTicket{.sms = sms, .resource = {}};
    }
    const auto unavailable =
        [&](const std::string& why) -> tl::expected<ChargingTicket, ChargingRefusal> {
        spdlog::warn("smsf: no charging verdict for the SMS of {} ({}): {}",
                     sms.supi,
                     why,
                     policy_.continue_on_chf_failure ? "carried uncharged" : "refused");
        if (policy_.continue_on_chf_failure) {
            return ChargingTicket{};
        }
        return tl::unexpected(ChargingRefusal::ChfFailure);
    };
    const bool ecur = policy_.mode == ChargingMode::Ecur;
    Entry entry;
    entry.id = sbi_core::generate_uuid_v4();
    entry.state = Entry::State::Asking;
    entry.url = policy_.chf_base_url + kChargingData;
    entry.idempotency_key = entry.id;
    entry.supi = sms.supi;
    try {
        entry.body = request_body(sms, 1, std::nullopt).dump();
        if (ecur) {
            entry.release_body = request_body(sms, 2, kOutcomeUnknown).dump();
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
            return ChargingTicket{};
        }
        const auto resource = resource_of(*resp, policy_.chf_base_url);
        if (!resource) {
            drop(entry.id);
            return unavailable("201 without a Location");
        }
        entry.state = Entry::State::Held;
        entry.url = *resource + "/release";
        entry.body = entry.release_body;
        entry.idempotency_key = entry.release_key;
        save(entry);
        return ChargingTicket{
            .sms = sms, .resource = *resource, .id = entry.id, .release_key = entry.release_key};
    }
    if (resp->status == 403) {
        const auto problem = json::parse(resp->body, nullptr, false);
        // TS 32.291 table 6.1.7.3-1: "the service can be allowed to the end user without any
        // charging".
        if (problem.is_object() && problem.contains("cause") &&
            problem.at("cause") == "CHARGING_NOT_APPLICABLE") {
            return ChargingTicket{};
        }
        spdlog::info("smsf: the CHF refused the SMS of {}: {}", sms.supi, resp->body);
        return tl::unexpected(ChargingRefusal::NotCovered);
    }
    return unavailable("the CHF answered " + std::to_string(resp->status));
}

void SmsCharging::report(ChargingTicket ticket, std::optional<std::uint8_t> failure) {
    if (!ticket.sms) {
        return;
    }
    Entry entry;
    entry.id = ticket.id.empty() ? sbi_core::generate_uuid_v4() : ticket.id;
    try {
        entry.body = request_body(*ticket.sms, ticket.resource.empty() ? 1 : 2, failure).dump();
    } catch (const json::exception& e) {
        spdlog::error("smsf: SMS outcome of {} not charged: {}", ticket.sms->supi, e.what());
        return;
    }
    entry.url = ticket.resource.empty() ? policy_.chf_base_url + kChargingData
                                        : ticket.resource + "/release";
    // The key it would be ended with after a restart: the CHF takes one of the two.
    entry.idempotency_key =
        ticket.release_key.empty() ? sbi_core::generate_uuid_v4() : ticket.release_key;
    entry.supi = ticket.sms->supi;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        known_.insert(entry.id);
    }
    save(entry);
    enqueue(std::move(entry), std::chrono::milliseconds(0));
}

void SmsCharging::enqueue(Entry entry, std::chrono::milliseconds delay) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        // One that was sent already had its place.
        if (entry.attempts == 0 && queue_.size() >= policy_.max_queued) {
            known_.erase(entry.id);
            if (policy_.spool_dir.empty()) {
                spdlog::error("smsf: SMS outcome of {} not charged: {} already wait for the CHF "
                              "({})",
                              entry.supi,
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

bool SmsCharging::send(Entry& entry) {
    ++entry.attempts;
    const auto resp = post(entry.url, entry.body, entry.idempotency_key);
    if (resp && resp->status == 201 && entry.state == Entry::State::Asking) {
        // The answer that was lost. The sender was told that the SMS failed, so it is not charged.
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
        spdlog::warn("smsf: the CHF has ended the charging of an SMS of {} already: {}",
                     entry.supi,
                     entry.url);
        return true;
    }
    // Any other 4xx will not change by asking again.
    if (resp && resp->status >= 400 && resp->status < 500 && resp->status != 401 &&
        resp->status != 408 && resp->status != 429) {
        if (entry.state != Entry::State::Asking) { // a refused Initial holds nothing
            spdlog::error(
                "smsf: the CHF refused the SMS outcome of {}, {}: {}", entry.supi, entry.url, why);
        }
        return true;
    }
    spdlog::warn("smsf: SMS outcome of {} not taken ({}), trying again", entry.supi, why);
    return false;
}

void SmsCharging::run() {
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
                    spdlog::error("smsf: the CHF did not take the SMS outcome of {}, {}",
                                  tried.supi,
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

} // namespace smsf
