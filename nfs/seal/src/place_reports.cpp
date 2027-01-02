#include "place_reports.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

Refusal gone() {
    return {.status = 404, .why = "no such configuration", .where = ""};
}
Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}
bool is_over(const json& kept, Clock::time_point now) {
    return sbi_core::parse_rfc3339(kept.at("content").at("monDur").get<std::string>())
               .value_or(now) <= now;
}
tl::expected<Trigger, Refusal> trigger_of(const json& content) {
    return Trigger::parse(content.value("triggCriteria", json()),
                          content.contains("valSvcAreaIds"),
                          std::chrono::seconds(content.value("repPeriod", 0)));
}
json report_of(const json& content, const Place& place) {
    json out{{"valTgtUe", content.at("valTgtUe")}, {"locInfo", place.location}};
    if (place.since.has_value()) {
        out["timeStamp"] = sbi_core::format_rfc3339(*place.since);
    }
    return out;
}

} // namespace

PlaceReports::PlaceReports(nf_config::StateMap& state,
                           Mailbox::Settings settings,
                           const PlaceBook& book,
                           const ServiceAreas& areas,
                           const Cells& cells,
                           Mailbox::Deliver deliver)
    : settings_(settings), book_(book), areas_(areas), cells_(cells), deliver_(std::move(deliver)),
      configurations_(state, settings.most) {}

// array(LocationArea5G).
json PlaceReports::areas_of(const std::string& owner, const json& content) const {
    json out = json::array();
    for (const auto& id : content.value("valSvcAreaIds", json::array())) {
        for (auto& location : areas_.find(owner, id.get<std::string>()).value_or(json::array())) {
            out.push_back(std::move(location));
        }
    }
    return out;
}

std::optional<Refusal> PlaceReports::check(const ValServices& services,
                                           const std::string& caller,
                                           json& content,
                                           json& report) const {
    const auto mine = services_of(services, caller);
    if (mine.empty()) {
        return Refusal{.status = 403, .why = "the caller acts for no service", .where = ""};
    }
    const auto gpsi = gpsi_of(services, mine, content.at("valTgtUe"));
    if (!gpsi.has_value()) {
        return Refusal{.status = 404, .why = "no such user of its services", .where = ""};
    }
    if (content.value("notifUri", std::string{}).empty()) {
        return bad("where the reports go is missing", "/notifUri");
    }
    // The NEF of this core says the cell.
    if (content.value("accuracy", "CGI_ECGI") != "CGI_ECGI") {
        return bad("places are known by cell", "/accuracy");
    }
    if (content.contains("adaptRep")) {
        return bad("it is not offered", "/adaptRep");
    }
    for (const auto& id : content.value("valSvcAreaIds", json::array())) {
        if (!areas_.find(caller, id.get<std::string>()).has_value()) {
            return Refusal{.status = 404, .why = "no such service area: " + id.dump(), .where = ""};
        }
    }
    if (const auto trigger = trigger_of(content); !trigger.has_value()) {
        return bad(trigger.error().why, "/triggCriteria" + trigger.error().where);
    }
    const auto latest = Clock::now() + settings_.longest;
    content["monDur"] = sbi_core::format_rfc3339(std::min(
        latest, sbi_core::parse_rfc3339(content.value("monDur", std::string{})).value_or(latest)));
    if (content.contains("suppFeat")) {
        // Table 7.1.1.6-1: PatchUpdate, ValSrvArea, TriggeringCriteria and NotifSupport.
        const auto asked = content.at("suppFeat").get<std::string>();
        const auto digit =
            asked.empty() ? 0 : std::stoi(asked.substr(asked.size() - 1), nullptr, 16);
        content["suppFeat"] = std::string(1, "0123456789ABCDEF"[digit]);
    }
    content.erase("report");
    if (const auto place = content.value("immRep", false) ? book_.of(*gpsi) : std::nullopt) {
        report = report_of(content, *place);
    }
    return std::nullopt;
}

tl::expected<PlaceReports::Configuration, Refusal>
PlaceReports::create(const ValServices& services, const std::string& caller, json content) {
    json report;
    if (auto wrong = check(services, caller, content, report)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    // `told`: the first place is in the answer, or it was not asked for.
    const auto id =
        configurations_.add({{"owner", caller},
                             {"content", content},
                             {"told", !report.is_null() || !content.value("immRep", false)}});
    if (!id.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many configurations", .where = ""});
    }
    if (!report.is_null()) {
        report["subscriptionId"] = *id;
        content["report"] = std::move(report);
    }
    return Configuration{.id = *id, .content = std::move(content)};
}

tl::expected<json, Refusal> PlaceReports::read(const std::string& caller,
                                               const std::string& id) const {
    const auto kept = configurations_.get(id);
    if (!kept.has_value() || is_over(*kept, Clock::now())) {
        return tl::make_unexpected(gone());
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return kept->at("content");
}

tl::expected<json, Refusal> PlaceReports::put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              json content) {
    json report;
    if (auto wrong = check(services, caller, content, report)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    if (!configurations_.replace(id, {{"owner", caller}, {"content", content}, {"told", true}})) {
        return tl::make_unexpected(gone());
    }
    if (!report.is_null()) {
        report["subscriptionId"] = id;
        content["report"] = std::move(report);
    }
    return content;
}

tl::expected<json, Refusal> PlaceReports::replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  json content) {
    const auto before = read(caller, id);
    if (!before.has_value()) {
        return before;
    }
    if (before->at("valServerId") != content.at("valServerId")) { // 5.2.1.2.4.2
        return tl::make_unexpected(bad("it does not change", "/valServerId"));
    }
    return put(services, caller, id, std::move(content));
}

tl::expected<json, Refusal> PlaceReports::change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const json& patch) {
    auto content = read(caller, id);
    if (!content.has_value()) {
        return content;
    }
    content->update(patch);
    return put(services, caller, id, *std::move(content));
}

tl::expected<void, Refusal> PlaceReports::end(const std::string& caller, const std::string& id) {
    if (const auto before = read(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    configurations_.remove(id);
    return {};
}

std::set<std::string> PlaceReports::wanted(const ValServices& services) const {
    std::set<std::string> out;
    const auto now = Clock::now();
    for (const auto& [id, kept] : configurations_.all()) {
        const auto mine = services_of(services, kept.at("owner").get<std::string>());
        if (auto gpsi = gpsi_of(services, mine, kept.at("content").at("valTgtUe"));
            gpsi.has_value() && !is_over(kept, now)) {
            out.insert(*std::move(gpsi));
        }
    }
    return out;
}

void PlaceReports::send(const ValServices& services, Clock::time_point now) {
    const auto all = configurations_.all();
    std::erase_if(progress_, [&](const auto& one) { return !all.contains(one.first); });
    for (const auto& [id, kept] : all) {
        if (is_over(kept, now)) {
            configurations_.remove(id);
            continue;
        }
        const auto owner = kept.at("owner").get<std::string>();
        const auto& content = kept.at("content");
        auto& progress = progress_[id];
        if (progress.content != content) {
            progress = {.content = content, .past = {}, .not_before = {}};
            progress.past.due = !kept.at("told").get<bool>();
        }
        const auto gpsi = gpsi_of(services, services_of(services, owner), content.at("valTgtUe"));
        const auto place = gpsi ? book_.of(*gpsi) : std::nullopt;
        const auto trigger = trigger_of(content);
        if (!place || !trigger ||
            !trigger->due(progress.past,
                          place->location,
                          inside(areas_of(owner, content), place->location, cells_),
                          cells_,
                          now) ||
            progress.not_before > now) {
            continue;
        }
        auto report = report_of(content, *place);
        report["subscriptionId"] = id;
        if (deliver_(owner, content.at("notifUri").get<std::string>(), report)) {
            Trigger::done(progress.past, now);
            progress.not_before.reset();
            if (!kept.at("told").get<bool>()) {
                auto told = kept;
                told["told"] = true;
                configurations_.replace(id, std::move(told));
            }
        } else {
            progress.not_before = now + settings_.again;
        }
    }
}

} // namespace seal
