#include "event_exposure.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <utility>

namespace amf {

namespace {

std::string hex_upper(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    out.reserve(bytes.size() * 2);
    char buf[3];
    for (const auto b : bytes) {
        std::snprintf(buf, sizeof(buf), "%02X", b);
        out += buf;
    }
    return out;
}

sbi_gen::PlmnId_CommonData to_sbi_plmn(const li_core::xiri::Plmnid& plmn) {
    sbi_gen::PlmnId_CommonData out;
    out.mcc = plmn.mcc;
    out.mnc = plmn.mnc;
    return out;
}

bool contains(const std::optional<std::vector<std::string>>& list, const std::string& value) {
    return list.has_value() && std::find(list->begin(), list->end(), value) != list->end();
}

// TS 29.518 6.2.6.2.2: the subscription is for one UE (supi), a list (includeSupiList) or any UE
// (anyUE, with excludeSupiList). groupId, gpsi and pei targets are not matched (ADR-0651).
bool covers_ue(const sbi_gen::AmfEventSubscription& sub, const std::string& supi) {
    if (sub.anyUE.value_or(false)) {
        return !contains(sub.excludeSupiList, supi);
    }
    if (sub.supi.has_value() && *sub.supi == supi) {
        return true;
    }
    return contains(sub.includeSupiList, supi);
}

bool same_hex(const std::string& a, const std::string& b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

bool same_plmn(const sbi_gen::PlmnId_CommonData& a, const sbi_gen::PlmnId_CommonData& b) {
    return a.mcc == b.mcc && a.mnc == b.mnc;
}

bool is_in(const sbi_gen::NrLocation& at, const sbi_gen::AmfEventArea& area) {
    if (!area.presenceInfo.has_value()) {
        return false;
    }
    const auto& info = *area.presenceInfo;
    const auto here = [](const auto& list, const auto& same) {
        return list.has_value() && std::ranges::any_of(*list, same);
    };
    return here(info.trackingAreaList,
                [&](const auto& tai) {
                    return same_plmn(tai.plmnId, at.tai.plmnId) && same_hex(tai.tac, at.tai.tac);
                }) ||
           here(info.ncgiList, [&](const auto& cell) {
               return same_plmn(cell.plmnId, at.ncgi.plmnId) &&
                      same_hex(cell.nrCellId, at.ncgi.nrCellId);
           });
}

// The state of a UE in each area of a PRESENCE_IN_AOI_REPORT. `at`: nullptr when it is not here.
std::vector<std::string> states_in(const std::vector<sbi_gen::AmfEventArea>& areas,
                                   const sbi_gen::NrLocation* at) {
    std::vector<std::string> out;
    for (const auto& area : areas) {
        const bool known = at != nullptr && area.presenceInfo.has_value() &&
                           (area.presenceInfo->trackingAreaList.has_value() ||
                            area.presenceInfo->ncgiList.has_value());
        out.push_back(!known             ? sbi_gen::PresenceState::UNKNOWN
                      : is_in(*at, area) ? sbi_gen::PresenceState::IN_AREA
                                         : sbi_gen::PresenceState::OUT_OF_AREA);
    }
    return out;
}

bool in_any(const std::vector<std::string>& states) {
    return std::ranges::find(states, sbi_gen::PresenceState::IN_AREA) != states.end();
}

// A filter that is not applied would report UEs that nobody asked for.
bool is_presence(const sbi_gen::AmfEvent& event) {
    return event.type.value == sbi_gen::AmfEventType::PRESENCE_IN_AOI_REPORT &&
           event.areaList.has_value() && !event.notifyForGroupList.has_value() &&
           !event.notifyForSnssaiDnnList.has_value();
}

sbi_gen::AmfEventReport presence_report(const sbi_gen::AmfEvent& event,
                                        const std::vector<std::string>& states,
                                        const std::string& supi,
                                        bool any_ue,
                                        std::chrono::system_clock::time_point at) {
    sbi_gen::AmfEventReport report;
    report.type = event.type;
    report.timeStamp = sbi_core::format_rfc3339(at);
    report.areaList = event.areaList;
    for (std::size_t i = 0; i < states.size(); ++i) {
        auto& area = (*report.areaList)[i];
        if (!area.presenceInfo.has_value()) {
            area.presenceInfo.emplace();
        }
        area.presenceInfo->presenceState = sbi_gen::PresenceState{.value = states[i]};
    }
    if (!supi.empty()) {
        report.supi = supi;
    }
    if (any_ue) {
        report.anyUe = true;
    }
    return report;
}

bool covers_type(const sbi_gen::AmfEvent& ev, const UeEvent& event) {
    using T = sbi_gen::AmfEventType;
    switch (event.kind) {
        case UeEvent::Kind::Registered:
            return ev.type.value == T::REGISTRATION_STATE_REPORT ||
                   (ev.type.value == T::LOCATION_REPORT && event.location.has_value());
        case UeEvent::Kind::Deregistered:
            return ev.type.value == T::REGISTRATION_STATE_REPORT;
        case UeEvent::Kind::LocationChanged:
            return ev.type.value == T::LOCATION_REPORT && event.location.has_value();
    }
    return false;
}

} // namespace

std::optional<sbi_gen::UserLocation> to_sbi_user_location(const li_core::xiri::UserLocation& uli) {
    if (!uli.nr.has_value()) {
        return std::nullopt;
    }
    const auto& nr = *uli.nr;
    sbi_gen::NrLocation loc;
    loc.tai.plmnId = to_sbi_plmn(nr.tai.plmn);
    loc.tai.tac = hex_upper(nr.tai.tac);
    loc.ncgi.plmnId = to_sbi_plmn(nr.ncgi.plmn);
    // NrCellId: 36 bits as 9 hex digits (TS 29.571 pattern ^[A-Fa-f0-9]{9}$).
    char cell[16];
    std::snprintf(cell,
                  sizeof(cell),
                  "%09llX",
                  static_cast<unsigned long long>(nr.ncgi.nr_cell_id & 0xFFFFFFFFFULL));
    loc.ncgi.nrCellId = cell;
    sbi_gen::UserLocation out;
    out.nrLocation = std::move(loc);
    return out;
}

void UeLocations::note(const UeEvent& event) {
    const std::lock_guard lock(mutex_);
    if (event.kind == UeEvent::Kind::Deregistered) {
        if (event.access == Access::ThreeGpp) {
            locations_.erase(event.supi);
        }
    } else if (event.location.has_value() && event.location->nrLocation.has_value()) {
        locations_[event.supi] = *event.location->nrLocation;
    }
}

std::int64_t UeLocations::count_in(const std::vector<sbi_gen::AmfEventArea>& areas) const {
    const std::lock_guard lock(mutex_);
    return std::ranges::count_if(locations_, [&](const auto& ue) {
        return std::ranges::any_of(areas, [&](const auto& area) { return is_in(ue.second, area); });
    });
}

std::optional<sbi_gen::NrLocation> UeLocations::of(const std::string& supi) const {
    const std::lock_guard lock(mutex_);
    const auto found = locations_.find(supi);
    return found == locations_.end() ? std::nullopt : std::optional(found->second);
}

std::vector<std::pair<std::string, sbi_gen::NrLocation>> UeLocations::all() const {
    const std::lock_guard lock(mutex_);
    return {locations_.begin(), locations_.end()};
}

std::vector<sbi_gen::AmfEventReport>
AreaPresence::first(const std::string& id,
                    const sbi_gen::AmfEventSubscription& sub,
                    const UeLocations& locations,
                    std::chrono::system_clock::time_point now) {
    const bool any_ue = sub.anyUE.value_or(false);
    std::vector<sbi_gen::AmfEventReport> reports;
    const std::lock_guard lock(mutex_); // before the locations: a later one comes as an event
    auto& told = told_[id];
    for (std::size_t i = 0; i < sub.eventList.size(); ++i) {
        const auto& event = sub.eventList[i];
        if (!is_presence(event) || !event.immediateFlag.value_or(false)) {
            continue;
        }
        std::vector<std::pair<std::string, sbi_gen::NrLocation>> ues;
        std::vector<std::string> named = sub.includeSupiList.value_or(std::vector<std::string>{});
        if (sub.supi.has_value()) {
            named.push_back(*sub.supi);
        }
        if (any_ue && event.notifyForSupiList.has_value()) {
            named = *event.notifyForSupiList;
        } else if (any_ue) {
            ues = locations.all();
        }
        for (const auto& supi : named) {
            if (auto at = locations.of(supi)) {
                ues.emplace_back(supi, std::move(*at));
            }
        }
        const auto before = reports.size();
        for (const auto& [supi, at] : ues) {
            const auto states = states_in(*event.areaList, &at);
            if (!covers_ue(sub, supi) || (any_ue && !in_any(states))) {
                continue;
            }
            told[{supi, i}] = states;
            reports.push_back(presence_report(event, states, supi, any_ue, now));
        }
        if (any_ue && reports.size() == before) {
            reports.push_back(presence_report(
                event,
                std::vector<std::string>(event.areaList->size(), sbi_gen::PresenceState::IN_AREA),
                {},
                true,
                now));
        }
    }
    return reports;
}

std::vector<sbi_gen::AmfEventReport> AreaPresence::changed(const std::string& id,
                                                           const sbi_gen::AmfEventSubscription& sub,
                                                           const UeEvent& event) {
    const bool gone = event.kind == UeEvent::Kind::Deregistered;
    if (!covers_ue(sub, event.supi) || event.access != Access::ThreeGpp ||
        (!gone && (!event.location.has_value() || !event.location->nrLocation.has_value()))) {
        return {};
    }
    const bool any_ue = sub.anyUE.value_or(false);
    std::vector<sbi_gen::AmfEventReport> reports;
    const std::lock_guard lock(mutex_);
    for (std::size_t i = 0; i < sub.eventList.size(); ++i) {
        const auto& wanted = sub.eventList[i];
        if (!is_presence(wanted) || (wanted.notifyForSupiList.has_value() &&
                                     !contains(wanted.notifyForSupiList, event.supi))) {
            continue;
        }
        const auto states =
            states_in(*wanted.areaList, gone ? nullptr : &*event.location->nrLocation);
        auto& told = told_[id];
        const std::pair key{event.supi, i};
        const auto before = told.find(key);
        // Of any UE, one that was never reported is known to be outside.
        const bool same =
            before != told.end() ? before->second == states : gone || (any_ue && !in_any(states));
        if (same) {
            continue;
        }
        if (gone) {
            told.erase(before);
        } else {
            told[key] = states;
        }
        reports.push_back(presence_report(wanted, states, event.supi, any_ue, event.at));
    }
    return reports;
}

void AreaPresence::forget_if(const std::function<bool(const std::string&)>& gone) {
    const std::lock_guard lock(mutex_);
    std::erase_if(told_, [&](const auto& one) { return gone(one.first); });
}

std::vector<sbi_gen::AmfEventReport> immediate_reports(const sbi_gen::AmfEventSubscription& sub,
                                                       const UeLocations& locations,
                                                       std::chrono::system_clock::time_point now,
                                                       bool& done,
                                                       AreaPresence* presence,
                                                       const std::string& id) {
    done = false;
    // TS 29.518 5.3.2.2.2: a subscription for a third NF gets no report in the answer.
    if (sub.subsChangeNotifyUri.has_value()) {
        return {};
    }
    const bool one_time = !sub.options.has_value() ||
                          sub.options->trigger.value == sbi_gen::AmfEventTrigger::ONE_TIME;
    std::vector<sbi_gen::AmfEventReport> reports;
    std::size_t answered = 0;
    if (presence != nullptr) {
        reports = presence->first(id, sub, locations, now);
        for (auto& report : reports) {
            report.state.active = !one_time;
        }
        answered =
            static_cast<std::size_t>(std::ranges::count_if(sub.eventList, [&](const auto& event) {
                return is_presence(event) && event.immediateFlag.value_or(false) &&
                       !reports.empty();
            }));
    }
    for (const auto& event : sub.eventList) {
        // A filter that is not applied would give a wrong number.
        if (event.type.value != sbi_gen::AmfEventType::UES_IN_AREA_REPORT ||
            !sub.anyUE.value_or(false) || !event.immediateFlag.value_or(false) ||
            !event.areaList.has_value() || event.ueInAreaFilter.has_value()) {
            continue;
        }
        sbi_gen::AmfEventReport report;
        report.type = event.type;
        report.state.active = !one_time;
        report.timeStamp = sbi_core::format_rfc3339(now);
        report.anyUe = true;
        report.areaList = event.areaList;
        report.numberOfUes = locations.count_in(*event.areaList);
        reports.push_back(std::move(report));
        ++answered;
    }
    done = one_time && answered == sub.eventList.size();
    return reports;
}

std::optional<sbi_gen::AmfEventNotification>
build_notification(const sbi_gen::AmfEventSubscription& sub,
                   const UeEvent& event,
                   std::int64_t reports_sent,
                   const std::string& amf_instance_id,
                   bool& last,
                   std::vector<sbi_gen::AmfEventReport> presence) {
    last = false;
    if (!covers_ue(sub, event.supi)) {
        return std::nullopt;
    }
    // TS 29.518 6.2.6.2.2: options absent = ONE_TIME.
    const std::string trigger =
        sub.options.has_value() ? sub.options->trigger.value : sbi_gen::AmfEventTrigger::ONE_TIME;
    const bool one_time = trigger == sbi_gen::AmfEventTrigger::ONE_TIME;
    if (!one_time && trigger != sbi_gen::AmfEventTrigger::CONTINUOUS) {
        return std::nullopt; // PERIODIC (or an unknown value): stored, not reported (ADR-0651)
    }
    // TS 29.518 6.2.6.2.6 expiry: "the UTC time after which the subscribed event(s) shall stop
    // generating report".
    if (sub.options.has_value() && sub.options->expiry.has_value()) {
        const auto expiry = sbi_core::parse_rfc3339(*sub.options->expiry);
        if (!expiry.has_value() || event.at > *expiry) {
            last = true; // expired (or unparseable): the caller removes it
            return std::nullopt;
        }
    }

    auto reports = std::move(presence);
    for (const auto& ev : sub.eventList) {
        if (!covers_type(ev, event)) {
            continue;
        }
        sbi_gen::AmfEventReport report;
        report.type = ev.type;
        report.timeStamp = sbi_core::format_rfc3339(event.at);
        report.supi = event.supi;
        if (sub.anyUE.value_or(false)) {
            report.anyUe = true;
        }
        if (ev.type.value == sbi_gen::AmfEventType::REGISTRATION_STATE_REPORT) {
            sbi_gen::RmInfo rm;
            rm.rmState.value = event.kind == UeEvent::Kind::Deregistered
                                   ? sbi_gen::RmState::DEREGISTERED
                                   : sbi_gen::RmState::REGISTERED;
            rm.accessType.value = sbi_name(event.access);
            report.rmInfoList = std::vector<sbi_gen::RmInfo>{rm};
        } else {
            report.location = event.location;
        }
        reports.push_back(std::move(report));
    }
    if (reports.empty()) {
        return std::nullopt;
    }

    // TS 29.518 6.2.6.2.6 maxReports (AmfEventMode, precedence over AmfEvent.maxReports per NOTE 2
    // of Table 6.2.6.2.3-1); one notification counts as one report.
    std::optional<std::int64_t> max_reports;
    if (sub.options.has_value() && sub.options->maxReports.has_value()) {
        max_reports = sub.options->maxReports;
    } else {
        for (const auto& ev : sub.eventList) {
            if (ev.maxReports.has_value()) {
                max_reports = ev.maxReports;
                break;
            }
        }
    }
    std::optional<std::int64_t> remain;
    if (one_time) {
        last = true;
    } else if (max_reports.has_value()) {
        remain = std::max<std::int64_t>(0, *max_reports - reports_sent - 1);
        last = *remain == 0;
    }
    // TS 29.518 6.2.6.2.7 active: "TRUE" -- the event will continue generating reports.
    for (auto& report : reports) {
        report.state.active = !last;
        report.state.remainReports = remain;
    }

    sbi_gen::AmfEventNotification notification;
    notification.notifyCorrelationId = sub.notifyCorrelationId;
    notification.reportList = std::move(reports);
    notification.amfId = amf_instance_id;
    return notification;
}

EventExposureNotifier::EventExposureNotifier(AmfEventSubscriptionStore& subscriptions,
                                             AmfEventSubscriptionStore& set_subscriptions,
                                             UeLocations& locations,
                                             AreaPresence& presence,
                                             sbi_core::http2::TlsConfig client_tls,
                                             std::string amf_instance_id,
                                             std::size_t queue_capacity)
    : subscriptions_(subscriptions), set_subscriptions_(set_subscriptions), locations_(locations),
      presence_(presence), client_(std::move(client_tls)),
      amf_instance_id_(std::move(amf_instance_id)), capacity_(queue_capacity),
      thread_([this](std::stop_token st) { run(st); }) {}

EventExposureNotifier::~EventExposureNotifier() = default;

void EventExposureNotifier::on_event(UeEvent event) {
    locations_.note(event); // also when the queue is full
    {
        std::lock_guard lock(mutex_);
        if (queue_.size() >= capacity_) {
            spdlog::warn("amf-ee: notification queue full ({}), event for SUPI {} dropped",
                         capacity_,
                         event.supi);
            return;
        }
        queue_.push_back(std::move(event));
    }
    cv_.notify_one();
}

void EventExposureNotifier::run(std::stop_token st) {
    for (;;) {
        UeEvent event;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, st, [this] { return !queue_.empty(); })) {
                return; // stop requested; queued events are dropped
            }
            event = std::move(queue_.front());
            queue_.pop_front();
        }
        deliver(event);
    }
}

void EventExposureNotifier::deliver(const UeEvent& event) {
    deliver_from(subscriptions_, event);
    deliver_from(set_subscriptions_, event);
}

void EventExposureNotifier::deliver_from(AmfEventSubscriptionStore& store, const UeEvent& event) {
    for (const auto& [id, sub] : store.snapshot()) {
        bool last = false;
        const auto notification = build_notification(sub,
                                                     event,
                                                     reports_sent_[id],
                                                     amf_instance_id_,
                                                     last,
                                                     presence_.changed(id, sub, event));
        if (!notification.has_value()) {
            if (last) {
                store.remove(id);
                reports_sent_.erase(id);
                spdlog::info("amf-ee: subscription {} expired, removed", id);
            }
            continue;
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = sub.eventNotifyUri;
        req.headers.emplace(sbi_core::headers::kCallback, "Namf_EventExposure_Notify");
        req.headers.emplace("content-type", "application/json");
        req.body = nlohmann::json(*notification).dump();
        const auto resp = client_.send(req);
        bool terminate = last;
        if (!resp.has_value()) {
            spdlog::warn("amf-ee: notify {} for subscription {} failed: {}",
                         sub.eventNotifyUri,
                         id,
                         resp.error());
        } else if (resp->status == 204) {
            spdlog::info("amf-ee: notified subscription {} ({} report(s), SUPI {})",
                         id,
                         notification->reportList->size(),
                         event.supi);
        } else {
            spdlog::warn("amf-ee: notify {} for subscription {} answered {}",
                         sub.eventNotifyUri,
                         id,
                         resp->status);
            // TS 29.518 5.3.2.4.1: 404, or 400 with RESOURCE_CONTEXT_NOT_FOUND, ends the
            // subscription.
            if (resp->status == 404) {
                terminate = true;
            } else if (resp->status == 400) {
                const auto body = nlohmann::json::parse(resp->body, nullptr, false);
                terminate = terminate || (body.is_object() && body.value("cause", std::string{}) ==
                                                                  "RESOURCE_CONTEXT_NOT_FOUND");
            }
        }
        ++reports_sent_[id];
        if (terminate) {
            store.remove(id);
            reports_sent_.erase(id);
            spdlog::info("amf-ee: subscription {} ended, removed", id);
        }
    }
    // Forget counters of subscriptions deleted by their consumer.
    const auto deleted = [&](const std::string& id) {
        return !subscriptions_.get(id).has_value() && !set_subscriptions_.get(id).has_value();
    };
    std::erase_if(reports_sent_, [&](const auto& kv) { return deleted(kv.first); });
    presence_.forget_if(deleted);
}

} // namespace amf
