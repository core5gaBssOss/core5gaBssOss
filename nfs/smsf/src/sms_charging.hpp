#pragma once

// ADR-0848: SMS charging on N46, Nchf_ConvergedCharging towards the CHF (TS 32.274 clause 5.4).
//
//   ECUR  Charging Data Request [Initial] before the SMS is accepted, [Termination] with the
//         outcome (5.4.2.4, 5.4.2.4a): an SMS that was not delivered costs nothing.
//   IEC   Charging Data Request [Event] before the SMS is accepted (5.4.2.2, 5.4.2.3): charged
//         whatever becomes of it, there is no refund in clause 5.4.
//   PEC   Charging Data Request [Event] with the outcome (5.4.2.5, 5.4.2.6): never refused.
//
// Simplifications, disclosed: the CHF is the configured one (5.4.1.3 "locally provisioned"), not
// one chosen by charging characteristics; the outcome is sent by a worker, so the UE's report does
// not wait for the CHF as figures 5.4.2.4.1 and 5.4.2.4a.1 draw it.
//
// ADR-0862, what happens when the CHF or the SMSF fails:
//   - An outcome is repeated until the CHF takes it, with the same idempotency key.
//   - An Initial whose answer was lost is repeated with its key; the CHF answers as the first time,
//     and the session is ended as not delivered: the sender was told that the SMS failed.
//   - With `spool_dir` all of this is on disk first and a restarted SMSF goes on with it. An SMS
//     whose outcome the SMSF did not live to see is ended as not delivered, so it is not charged.
//   - IEC: a lost answer may have been charged. Clause 5.4 has no refund.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "sms_core/sms.hpp"

namespace smsf {

enum class ChargingMode { Ecur, Iec, Pec };
std::optional<ChargingMode> parse_charging_mode(std::string_view value);

struct ChargingPolicy {
    ChargingMode mode = ChargingMode::Ecur;
    std::string chf_base_url;
    bool charge_mo = true;
    bool charge_mt = true;
    // The CHF gave no verdict (no answer, 5xx, ...): true carries the SMS uncharged.
    bool continue_on_chf_failure = false;
    // RP-ERROR causes for the sender (TS 24.011 table 8.4). No 3GPP text assigns them to a
    // charging outcome, so they are configuration.
    std::uint8_t refused_rp_cause = 50;     // Requested facility not subscribed
    std::uint8_t chf_failure_rp_cause = 38; // Network out of order
    std::chrono::milliseconds timeout{3000};
    // After report_attempts, retry_interval apart, the outcome is repeated every retry_later.
    std::size_t report_attempts = 5;
    std::chrono::milliseconds retry_interval{2000};
    std::chrono::milliseconds retry_later{30000};
    std::string spool_dir; // empty: in memory only
    std::size_t workers = 2;
    std::size_t max_queued = 1000; // in memory; past that an outcome waits in spool_dir only
};

struct ChargedSms {
    bool mobile_originated = true;
    std::string supi;
    std::optional<std::string> gpsi;
    std::optional<std::string> pei;
    sms_core::Bytes service_centre; // RP-DA / RP-OA contents: TON/NPI octet + BCD digits
    std::optional<sms_core::TpAddress> other_party; // TP-DA (MO) or TP-OA (MT)
    std::optional<std::uint8_t> data_coding_scheme;
    std::optional<std::uint8_t> message_reference; // TP-MR (MO)
    std::optional<nlohmann::json> user_location;
    std::optional<std::string> ue_time_zone;
    std::optional<std::string> rat_type;
};

// TP-DCS: the octet after the address and TP-PID, in an SMS-SUBMIT and an SMS-DELIVER.
std::optional<std::uint8_t> data_coding_scheme_of(std::span<const std::uint8_t> tpdu, bool submit);

// TS 32.291 SMSChargingInformation. `failure`: the RP cause when the SMS was not delivered.
nlohmann::json sms_charging_information(const ChargedSms& sms, std::optional<std::uint8_t> failure);

enum class ChargingRefusal { NotCovered, ChfFailure };

// What the outcome report of an accepted SMS needs. Empty (nothing to report) by default.
struct ChargingTicket {
    std::optional<ChargedSms> sms;
    std::string resource; // ECUR: the charging data resource; empty for PEC
    std::string id;       // ECUR: of its spool entry
    std::string release_key;
};

class SmsCharging {
public:
    SmsCharging(ChargingPolicy policy,
                std::string smsf_instance_id,
                nlohmann::json plmn_id,
                sbi_core::http2::TlsConfig tls);
    // Sends what is queued and was not tried yet, one attempt each, then stops.
    ~SmsCharging();
    SmsCharging(const SmsCharging&) = delete;
    SmsCharging& operator=(const SmsCharging&) = delete;

    // Before the SMS is accepted. Blocks for at most the policy's timeout.
    tl::expected<ChargingTicket, ChargingRefusal> authorize(const ChargedSms& sms);
    // Once the outcome is known; never blocks on the CHF.
    void report(ChargingTicket ticket, std::optional<std::uint8_t> failure);

    const ChargingPolicy& policy() const { return policy_; }

private:
    // One SMS the CHF has to hear about, as it is in the spool.
    struct Entry {
        enum class State {
            Asking,  // the Initial was sent and not answered
            Held,    // the CHF holds the money; the SMS is on its way
            Outcome, // the outcome is known and has to be sent
        };
        std::string id;
        State state = State::Outcome;
        std::string url;
        std::string body;
        std::string idempotency_key;
        std::string supi;
        // Asking and Held: how to end the session when the outcome is not known.
        std::string release_body;
        std::string release_key;
        std::size_t attempts = 0; // not in the spool
    };
    using Clock = std::chrono::steady_clock;
    nlohmann::json request_body(const ChargedSms& sms,
                                std::uint32_t sequence,
                                std::optional<std::uint8_t> failure) const;
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    post(const std::string& url, const std::string& body, const std::string& idempotency_key);
    // True when nothing is left to do for it.
    bool send(Entry& entry);
    void enqueue(Entry entry, std::chrono::milliseconds delay);
    void run();

    void save(const Entry& entry);
    void drop(const std::string& id);
    void load_spool_locked();

    ChargingPolicy policy_;
    std::string smsf_instance_id_;
    nlohmann::json plmn_id_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> queue_;
    std::set<std::string> known_; // in the queue, being sent, or an SMS on its way
    bool more_in_spool_ = false;  // entries that did not fit in the queue
    bool stopping_ = false;
    int spool_lock_ = -1;
    std::vector<std::thread> workers_;
};

} // namespace smsf
