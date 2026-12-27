#include "charging_sessions.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <iterator>

namespace smf {

using nlohmann::json;

namespace {

// More than the UPF can have unanswered for one URR: a threshold and a quota crossing.
constexpr std::size_t kSeenKept = 16;

json figure_to_json(const UsageFigure& f) {
    json out{{"seqn", f.ur_seqn}, {"octets", f.total_volume_octets}, {"urr", f.urr_id}};
    if (f.rating_group.has_value()) {
        out["ratingGroup"] = *f.rating_group;
    }
    if (f.duration_s.has_value()) {
        out["seconds"] = *f.duration_s;
    }
    return out;
}

UsageFigure figure_from_json(const json& saved) {
    UsageFigure f;
    f.ur_seqn = saved.at("seqn").get<std::uint32_t>();
    f.total_volume_octets = saved.at("octets").get<std::uint64_t>();
    f.urr_id = saved.at("urr").get<std::uint32_t>();
    if (const auto it = saved.find("ratingGroup"); it != saved.end()) {
        f.rating_group = it->get<std::int64_t>();
    }
    if (const auto it = saved.find("seconds"); it != saved.end()) {
        f.duration_s = it->get<std::uint32_t>();
    }
    return f;
}

std::uint32_t seconds_of(std::uint64_t seconds) {
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(seconds, 0xFFFFFFFFULL));
}

} // namespace

json ChargingSessions::to_json(const Session& s) {
    json out{{"next", s.next_invocation}, {"upf", s.upf_id}};
    if (!s.local_upf_id.empty()) {
        out["localUpf"] = s.local_upf_id;
        out["localRatingGroups"] = s.local_rating_groups;
    }
    if (s.carried_octets > 0 || s.carried_seconds > 0) {
        out["carried"] = {s.carried_octets, s.carried_seconds};
    }
    for (const auto& [urr, figure] : s.last) {
        out["last"].push_back(figure_to_json(figure));
    }
    for (const auto& [urr, figure] : s.counted) {
        out["counted"].push_back(figure_to_json(figure));
    }
    for (const auto& [urr, seqns] : s.seen) {
        out["seen"].push_back({urr, seqns});
    }
    for (const auto& r : s.reports) {
        auto report = figure_to_json(r.figure);
        report["cpSeid"] = r.cp_seid;
        if (r.update.has_value()) {
            report["update"] = {{"invocation", r.update->invocation},
                                {"octets", r.update->octets},
                                {"seconds", r.update->seconds.value_or(0)},
                                {"timed", r.update->seconds.has_value()}};
        }
        out["reports"].push_back(std::move(report));
    }
    return out;
}

ChargingSessions::Session ChargingSessions::from_json(const json& saved) {
    Session s;
    s.next_invocation = saved.at("next").get<std::int64_t>();
    s.upf_id = saved.at("upf").get<std::string>();
    s.local_upf_id = saved.value("localUpf", std::string{});
    s.local_rating_groups = saved.value("localRatingGroups", std::vector<std::int64_t>{});
    if (const auto it = saved.find("carried"); it != saved.end()) {
        s.carried_octets = it->at(0).get<std::uint64_t>();
        s.carried_seconds = it->at(1).get<std::uint64_t>();
    }
    for (const auto& f : saved.value("last", json::array())) {
        const auto figure = figure_from_json(f);
        s.last[figure.urr_id] = figure;
    }
    for (const auto& f : saved.value("counted", json::array())) {
        const auto figure = figure_from_json(f);
        s.counted[figure.urr_id] = figure;
    }
    for (const auto& entry : saved.value("seen", json::array())) {
        s.seen[entry.at(0).get<std::uint32_t>()] = entry.at(1).get<std::vector<std::uint32_t>>();
    }
    for (const auto& r : saved.value("reports", json::array())) {
        Report report{r.at("cpSeid").get<std::uint64_t>(), figure_from_json(r), std::nullopt};
        if (const auto it = r.find("update"); it != r.end()) {
            Update update;
            update.invocation = it->at("invocation").get<std::int64_t>();
            update.octets = it->at("octets").get<std::uint64_t>();
            if (it->at("timed").get<bool>()) {
                update.seconds = it->at("seconds").get<std::uint32_t>();
            }
            update.repeated = true;
            report.update = update;
        }
        s.reports.push_back(std::move(report));
    }
    return s;
}

ChargingSessions::ChargingSessions(nf_config::StateMap* state) : state_(state) {
    if (state_ == nullptr) {
        return;
    }
    for (const auto& [ref, text] : state_->load()) {
        sessions_.emplace(ref, from_json(json::parse(text)));
    }
}

void ChargingSessions::save(const std::string& ref, const Session& session) {
    if (state_ != nullptr) {
        state_->put(ref, to_json(session).dump());
    }
}

void ChargingSessions::created(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    auto& s = sessions_[ref];
    s.next_invocation = 2;
    save(ref, s);
}

void ChargingSessions::remove(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    if (sessions_.erase(ref) > 0 && state_ != nullptr) {
        state_->remove(ref);
    }
}

std::int64_t ChargingSessions::next_invocation(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        spdlog::warn("smf: ChargingDataRef={} is not known, invocationSequenceNumber 2 is used",
                     ref);
        return 2;
    }
    const auto invocation = it->second.next_invocation++;
    save(ref, it->second);
    return invocation;
}

void ChargingSessions::never_arrived(const std::string& ref, std::int64_t invocation) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it != sessions_.end() && it->second.next_invocation == invocation + 1) {
        it->second.next_invocation = invocation;
        save(ref, it->second);
    }
}

void ChargingSessions::set_upf(const std::string& ref, std::string upf_id) {
    const std::lock_guard lock(mutex_);
    auto& s = sessions_[ref];
    s.upf_id = std::move(upf_id);
    save(ref, s);
}

std::optional<std::string> ChargingSessions::upf(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    return it == sessions_.end() || it->second.upf_id.empty() ? std::nullopt
                                                              : std::optional(it->second.upf_id);
}

void ChargingSessions::set_local_upf(const std::string& ref,
                                     std::string upf_id,
                                     std::vector<std::int64_t> rating_groups) {
    const std::lock_guard lock(mutex_);
    auto& s = sessions_[ref];
    s.local_upf_id = std::move(upf_id);
    s.local_rating_groups = std::move(rating_groups);
    save(ref, s);
}

std::optional<std::string> ChargingSessions::upf(const std::string& ref,
                                                 std::int64_t rating_group) {
    {
        const std::lock_guard lock(mutex_);
        const auto it = sessions_.find(ref);
        if (it != sessions_.end() &&
            std::ranges::find(it->second.local_rating_groups, rating_group) !=
                it->second.local_rating_groups.end()) {
            return it->second.local_upf_id;
        }
    }
    return upf(ref);
}

std::vector<UsageFigure> ChargingSessions::last_usage(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    std::vector<UsageFigure> out;
    if (const auto it = sessions_.find(ref); it != sessions_.end()) {
        for (const auto& [urr, figure] : it->second.last) {
            out.push_back(figure);
        }
    }
    return out;
}

void ChargingSessions::urr_ended(const std::string& ref, std::uint32_t urr_id) {
    const std::lock_guard lock(mutex_);
    if (const auto it = sessions_.find(ref); it != sessions_.end()) {
        it->second.last.erase(urr_id);
        it->second.seen.erase(urr_id); // a new flow's reports count from 1 again
        save(ref, it->second);
    }
}

void ChargingSessions::add_interval(Session& s, const UsageFigure& interval) {
    auto& sum = s.counted[interval.urr_id];
    sum.urr_id = interval.urr_id;
    sum.ur_seqn = interval.ur_seqn;
    sum.total_volume_octets += interval.total_volume_octets;
    if (interval.duration_s.has_value()) {
        sum.duration_s =
            seconds_of(std::uint64_t{sum.duration_s.value_or(0)} + *interval.duration_s);
    }
}

std::vector<UsageFigure> ChargingSessions::counted(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    std::vector<UsageFigure> out;
    if (const auto it = sessions_.find(ref); it != sessions_.end()) {
        for (const auto& [urr, sum] : it->second.counted) {
            out.push_back(sum);
        }
    }
    return out;
}

void ChargingSessions::flow_ended(const std::string& ref, UsageFigure last_interval) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return;
    }
    it->second.seen.erase(last_interval.urr_id); // a new flow's reports count from 1 again
    auto& counted = it->second.counted;
    if (const auto before = counted.find(last_interval.urr_id); before != counted.end()) {
        auto sum = before->second;
        counted.erase(before);
        sum.urr_id = 0;
        add_interval(it->second, sum);
    }
    last_interval.urr_id = 0;
    add_interval(it->second, last_interval);
    save(ref, it->second);
}

bool ChargingSessions::accept(const std::string& ref,
                              std::uint64_t cp_seid,
                              const UsageFigure& report,
                              bool cumulative) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return false; // the session has ended
    }
    auto& s = it->second;
    auto& seen = s.seen[report.urr_id];
    if (std::find(seen.begin(), seen.end(), report.ur_seqn) != seen.end()) {
        return false;
    }
    seen.push_back(report.ur_seqn);
    if (seen.size() > kSeenKept) {
        seen.erase(seen.begin());
    }
    if (cumulative) {
        auto& last = s.last.try_emplace(report.urr_id, report).first->second;
        if (report.total_volume_octets >= last.total_volume_octets) {
            last = report;
        }
    } else {
        add_interval(s, report);
    }
    s.reports.push_back({cp_seid, report, std::nullopt});
    save(ref, s);
    return true;
}

namespace {

template <typename Reports> auto find_report(Reports& reports, const UsageFigure& wanted) {
    return std::find_if(reports.begin(), reports.end(), [&wanted](const auto& r) {
        return r.figure.urr_id == wanted.urr_id && r.figure.ur_seqn == wanted.ur_seqn;
    });
}

} // namespace

std::optional<ChargingSessions::Update> ChargingSessions::begin_update(const std::string& ref,
                                                                       const UsageFigure& report,
                                                                       bool take_carried) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    auto& s = it->second;
    const auto r = find_report(s.reports, report);
    if (r == s.reports.end()) {
        return std::nullopt;
    }
    if (r->update.has_value()) {
        return r->update; // the restart was between this call and charged()
    }
    Update update{s.next_invocation++, report.total_volume_octets, report.duration_s, false};
    if (take_carried) {
        update.octets += std::exchange(s.carried_octets, 0);
        if (s.carried_seconds > 0) {
            update.seconds =
                seconds_of(update.seconds.value_or(0) + std::exchange(s.carried_seconds, 0));
        }
    }
    r->update = update;
    save(ref, s);
    return update;
}

void ChargingSessions::charged(const std::string& ref, const UsageFigure& report) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return;
    }
    auto& reports = it->second.reports;
    if (const auto r = find_report(reports, report); r != reports.end()) {
        reports.erase(r);
        save(ref, it->second);
    }
}

void ChargingSessions::try_again(const std::string& ref,
                                 const UsageFigure& report,
                                 bool may_have_arrived) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return;
    }
    auto& s = it->second;
    const auto r = find_report(s.reports, report);
    if (r == s.reports.end() || !r->update.has_value()) {
        return;
    }
    if (may_have_arrived || s.next_invocation != r->update->invocation + 1) {
        r->update->repeated = true;
    } else { // the number is free again (ADR-0889), and so is what the request carried
        s.next_invocation = r->update->invocation;
        s.carried_octets += r->update->octets - report.total_volume_octets;
        s.carried_seconds += r->update->seconds.value_or(0) - report.duration_s.value_or(0);
        r->update.reset();
    }
    save(ref, s);
}

bool ChargingSessions::has_later(const std::string& ref, const UsageFigure& report) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return false;
    }
    const auto& reports = it->second.reports;
    const auto r = find_report(reports, report);
    return r != reports.end() && std::any_of(std::next(r), reports.end(), [&](const auto& later) {
               return later.figure.urr_id == report.urr_id;
           });
}

void ChargingSessions::not_charged(const std::string& ref, const UsageFigure& report, bool carry) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return;
    }
    auto& s = it->second;
    const auto r = find_report(s.reports, report);
    if (r == s.reports.end()) {
        return;
    }
    if (carry) {
        s.carried_octets += r->update.has_value() ? r->update->octets : report.total_volume_octets;
        s.carried_seconds +=
            (r->update.has_value() ? r->update->seconds : report.duration_s).value_or(0);
    }
    s.reports.erase(r);
    save(ref, s);
}

void ChargingSessions::carry(const std::string& ref, std::uint64_t octets, std::uint64_t seconds) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end() || (octets == 0 && seconds == 0)) {
        return;
    }
    it->second.carried_octets += octets;
    it->second.carried_seconds += seconds;
    save(ref, it->second);
}

std::pair<std::uint64_t, std::uint64_t> ChargingSessions::take_carried(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    const auto it = sessions_.find(ref);
    if (it == sessions_.end()) {
        return {0, 0};
    }
    const std::pair carried{std::exchange(it->second.carried_octets, 0),
                            std::exchange(it->second.carried_seconds, 0)};
    if (carried.first > 0 || carried.second > 0) {
        save(ref, it->second);
    }
    return carried;
}

std::vector<ChargingSessions::Unfinished> ChargingSessions::unfinished() {
    const std::lock_guard lock(mutex_);
    std::vector<Unfinished> out;
    for (const auto& [ref, s] : sessions_) {
        for (const auto& r : s.reports) {
            out.push_back({ref, r.cp_seid, r.figure});
        }
    }
    return out;
}

std::vector<ChargingSessions::Unfinished> ChargingSessions::unfinished(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    std::vector<Unfinished> out;
    if (const auto it = sessions_.find(ref); it != sessions_.end()) {
        for (const auto& r : it->second.reports) {
            out.push_back({ref, r.cp_seid, r.figure});
        }
    }
    return out;
}

std::size_t ChargingSessions::size() const {
    const std::lock_guard lock(mutex_);
    return sessions_.size();
}

} // namespace smf
