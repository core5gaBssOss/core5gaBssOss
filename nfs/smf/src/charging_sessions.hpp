#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"

namespace smf {

// The usage of one URR as a Usage Report of the UPF gives it.
struct UsageFigure {
    std::uint32_t ur_seqn = 0;
    std::uint64_t total_volume_octets = 0;
    std::uint32_t urr_id = 1; // ADR-0745: maps to the report's rating group
    // ADR-0837: set for a flow that ended before the session, whose URR is gone.
    std::optional<std::int64_t> rating_group;
    std::optional<std::uint32_t> duration_s; // ADR-0806: Duration Measurement, when measured
};

// What the SMF remembers of each session at the CHF, by ChargingDataRef. Thread-safe. With a
// StateMap it survives a restart, and a usage report that was on its way to the CHF is sent again
// with the same invocationSequenceNumber, which the CHF counts once (ADR-0873).
class ChargingSessions {
public:
    // Restores what `state` has; nullptr: in memory only. Throws when it cannot be read.
    explicit ChargingSessions(nf_config::StateMap* state = nullptr);

    // After Nchf_ConvergedCharging_Create, which had invocationSequenceNumber 1.
    void created(const std::string& ref);
    void remove(const std::string& ref);

    // TS 32.291: strictly increasing over the Updates and the Release of a session.
    std::int64_t next_invocation(const std::string& ref);
    // ADR-0889: the request with this number never reached a CHF, so the next one takes the number.
    // Otherwise the CHF misses a charging record that never was. Nothing when a later number is
    // out already.
    void never_arrived(const std::string& ref, std::int64_t invocation);

    // ADR-0851: the NF instance ID, the uPFID of TS 32.291's MultipleUnitUsage.
    void set_upf(const std::string& ref, std::string upf_id);
    std::optional<std::string> upf(const std::string& ref);
    // ADR-0878: the UPF that counts these rating groups in the place of set_upf's.
    void set_local_upf(const std::string& ref,
                       std::string upf_id,
                       std::vector<std::int64_t> rating_groups);
    std::optional<std::string> upf(const std::string& ref, std::int64_t rating_group);

    // ADR-0872: the last cumulative figure of each URR. The CHF settles on the Release, and a UPF
    // that is gone gives no final one.
    std::vector<UsageFigure> last_usage(const std::string& ref);
    void urr_ended(const std::string& ref, std::uint32_t urr_id);

    // A Usage Report. False when it was here before: the UPF repeats one until it has the answer.
    // It is kept until charged() or not_charged(). `cumulative`: its figure is a running total.
    bool accept(const std::string& ref,
                std::uint64_t cp_seid,
                const UsageFigure& report,
                bool cumulative);

    // ADR-0919: with intervals (not cumulative), what each URR counted so far, in all.
    std::vector<UsageFigure> counted(const std::string& ref);
    // The last interval of a flow that ended before the session. Another flow may take its URR ID.
    void flow_ended(const std::string& ref, UsageFigure last_interval);

    struct Update {
        std::int64_t invocation = 0;
        std::uint64_t octets = 0;
        std::optional<std::uint32_t> seconds;
        bool repeated = false; // sent, or about to be, before the restart
    };
    // What the Update for this report carries. ADR-0803: with `take_carried`, also what no request
    // carried yet. nullopt when the session has ended.
    std::optional<Update>
    begin_update(const std::string& ref, const UsageFigure& report, bool take_carried);
    void charged(const std::string& ref, const UsageFigure& report);
    // ADR-0891: the CHF gave no answer, and the report is sent again later: with the same request
    // when that may have arrived, else with a new one.
    void try_again(const std::string& ref, const UsageFigure& report, bool may_have_arrived);
    // Whether a later report of the same URR waits.
    bool has_later(const std::string& ref, const UsageFigure& report);
    // With `carry` its octets and seconds go with the next request.
    void not_charged(const std::string& ref, const UsageFigure& report, bool carry);

    // ADR-0803: since-last-report usage that no CHF request carried yet.
    void carry(const std::string& ref, std::uint64_t octets, std::uint64_t seconds = 0);
    std::pair<std::uint64_t, std::uint64_t> take_carried(const std::string& ref);

    struct Unfinished {
        std::string ref;
        std::uint64_t cp_seid = 0;
        UsageFigure report;
    };
    std::vector<Unfinished> unfinished();
    // Of one session, in the order in which they came.
    std::vector<Unfinished> unfinished(const std::string& ref);
    std::size_t size() const;

private:
    struct Report {
        std::uint64_t cp_seid = 0;
        UsageFigure figure;
        std::optional<Update> update; // set by begin_update
    };
    struct Session {
        std::int64_t next_invocation = 2;
        std::string upf_id;
        std::string local_upf_id; // ADR-0878
        std::vector<std::int64_t> local_rating_groups;
        std::uint64_t carried_octets = 0;
        std::uint64_t carried_seconds = 0;
        std::map<std::uint32_t, UsageFigure> last;                // by URR ID
        std::map<std::uint32_t, UsageFigure> counted;             // by URR ID, 0: of ended flows
        std::map<std::uint32_t, std::vector<std::uint32_t>> seen; // UR-SEQNs, by URR ID
        std::vector<Report> reports;
    };

    static nlohmann::json to_json(const Session& session);
    static Session from_json(const nlohmann::json& saved);
    void save(const std::string& ref, const Session& session);
    static void add_interval(Session& session, const UsageFigure& interval);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Session> sessions_;
    nf_config::StateMap* state_;
};

} // namespace smf
