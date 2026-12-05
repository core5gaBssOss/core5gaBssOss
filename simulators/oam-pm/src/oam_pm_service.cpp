#include "oam_pm_service.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <algorithm>

#include "catalogue.hpp"

namespace oam_pm {

namespace {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

// TS 28.623 ErrorResponse / TS 28.550 error-ResponseType: {"error": {"errorInfo": "..."}}.
Response error(int status, const std::string& info) {
    sa5_gen::error_ResponseType body;
    body.error = json{{"errorInfo", info}};
    return Response::json(status, json(body).dump());
}

Response no_content() {
    Response r;
    r.status = 204;
    return r;
}

std::optional<std::string> query(const Request& req, const std::string& name) {
    const auto it = req.query_params.find(name);
    return it == req.query_params.end() ? std::nullopt : std::optional(it->second);
}

std::int64_t epoch_seconds(TimePoint tp) {
    return std::chrono::duration_cast<std::chrono::seconds>(tp.time_since_epoch()).count();
}

// The first reporting-period boundary strictly after `start`, periods aligned to the epoch.
TimePoint first_boundary_after(TimePoint start, std::int64_t period_seconds) {
    const auto s = epoch_seconds(start);
    const auto aligned = (s / period_seconds + 1) * period_seconds;
    return TimePoint(std::chrono::seconds(aligned));
}

// The default body of an unparseable request, or nullopt and `out` set to the parsed DTO.
template <typename T> std::optional<Response> parse_body(const Request& req, T& out) {
    try {
        out = json::parse(req.body).get<T>();
        return std::nullopt;
    } catch (const json::exception& e) {
        return error(400, std::string("malformed request body: ") + e.what());
    }
}

} // namespace

OamPmService::OamPmService(SimConfig cfg, Clock clock)
    : cfg_(std::move(cfg)), clock_(std::move(clock)) {}

std::string OamPmService::job_base() const {
    return cfg_.mns_root + "/PerfMeasJobCtrlMnS/" + cfg_.mns_version;
}

std::string OamPmService::file_base() const {
    return cfg_.mns_root + "/fileDataReportingMnS/" + cfg_.mns_version;
}

Response OamPmService::create_job(const Request& req) {
    sa5_gen::measJobCreation_RequestType body;
    if (auto bad = parse_body(req, body)) {
        return *bad;
    }
    if (!body.iOCName.has_value() || body.iOCName->empty()) {
        return error(400, "iOCName is required");
    }
    if (body.reportingMethod.has_value() &&
        body.reportingMethod->value != sa5_gen::reportingMethod_Type::file) {
        return error(400, "only reportingMethod \"file\" is supported by this simulator");
    }
    if (body.schedule.has_value()) {
        return error(400, "schedule is not supported by this simulator");
    }
    if (!body.granularityPeriod.has_value() ||
        *body.granularityPeriod < cfg_.min_granularity_seconds) {
        return error(400,
                     "granularityPeriod is required, at least " +
                         std::to_string(cfg_.min_granularity_seconds) + " seconds");
    }
    const auto granularity = *body.granularityPeriod;
    const auto reporting = body.reportingPeriod.value_or(granularity);
    if (reporting <= 0 || reporting % granularity != 0) {
        return error(400, "reportingPeriod must be a positive multiple of granularityPeriod");
    }
    if (!body.measurementCategoryList.has_value() || body.measurementCategoryList->empty()) {
        return error(400, "measurementCategoryList is required");
    }
    std::optional<TimePoint> start;
    std::optional<TimePoint> stop;
    if (body.startTime.has_value() && !(start = sbi_core::parse_rfc3339(*body.startTime))) {
        return error(400, "startTime is not an RFC 3339 date-time");
    }
    if (body.stopTime.has_value() && !(stop = sbi_core::parse_rfc3339(*body.stopTime))) {
        return error(400, "stopTime is not an RFC 3339 date-time");
    }
    const auto& ioc = *body.iOCName;

    std::vector<sa5_gen::unsupportedMeas_Type> unsupported;
    JobSpec spec;
    spec.granularity_seconds = granularity;
    if (body.iOCInstanceList.has_value()) {
        for (const auto& dn : *body.iOCInstanceList) {
            const auto it = std::ranges::find_if(
                cfg_.objects, [&](const MeasuredObject& o) { return o.dn == dn && o.ioc == ioc; });
            if (it == cfg_.objects.end()) {
                sa5_gen::unsupportedMeas_Type u;
                u.iOCInstance = dn;
                u.reason = "no simulated " + ioc + " instance with this DN";
                unsupported.push_back(std::move(u));
            } else {
                spec.objects.push_back(static_cast<std::size_t>(it - cfg_.objects.begin()));
            }
        }
    } else {
        for (std::size_t i = 0; i < cfg_.objects.size(); ++i) {
            if (cfg_.objects[i].ioc == ioc) {
                spec.objects.push_back(i);
            }
        }
    }
    for (const auto& name : *body.measurementCategoryList) {
        const auto* def = find_measurement(name);
        std::optional<std::string> reason;
        if (def == nullptr) {
            reason = "not a measurement this simulator produces";
        } else if (!measured_by(*def, ioc)) {
            reason = "not measured on object class " + ioc + " (TS 28.552 " +
                     std::string(def->clause) + ")";
        } else if (!cfg_.measurements.contains(name)) {
            reason = "no baseline configured for it in config/oam-pm.json";
        }
        if (reason.has_value()) {
            sa5_gen::unsupportedMeas_Type u;
            u.measurementTypeName = name;
            u.reason = std::move(reason);
            unsupported.push_back(std::move(u));
        } else {
            spec.measurements.push_back(name);
        }
    }
    if (spec.objects.empty() || spec.measurements.empty()) {
        return error(400,
                     spec.objects.empty()
                         ? "no simulated measured object of class " + ioc + " selected"
                         : "none of the requested measurements is supported");
    }

    const auto now = clock_();
    const auto id = sbi_core::generate_uuid_v4();
    const auto href = cfg_.advertised_base_url + job_base() + "/measJobs/" + id;
    spec.job_id = id;

    Job job;
    job.info.href = href;
    job.info.iOCName = ioc;
    job.info.iOCInstanceList = body.iOCInstanceList;
    job.info.measurementCategoryList = spec.measurements;
    job.info.reportingMethod = sa5_gen::reportingMethod_Type{sa5_gen::reportingMethod_Type::file};
    job.info.granularityPeriod = granularity;
    job.info.reportingPeriod = reporting;
    job.info.startTime = body.startTime;
    job.info.stopTime = body.stopTime;
    job.info.priority = body.priority;
    job.info.reliability = body.reliability;
    job.spec = std::move(spec);
    job.reporting_seconds = reporting;
    job.stop = stop;
    job.next_report_end = first_boundary_after(std::max(start.value_or(now), now), reporting);
    {
        const std::lock_guard lock(mutex_);
        if (jobs_.size() >= cfg_.max_jobs) {
            return error(429, "measurement job limit reached (max_jobs)");
        }
        jobs_.emplace(id, std::move(job));
    }

    sa5_gen::measJobCreation_ResponseType resp;
    if (!unsupported.empty()) {
        resp.unsupportedList = std::move(unsupported);
    }
    // 201, or 202 "Partially created" with the unsupported list (TS28550 YAML). The YAML's 201
    // body carries no job identifier, so the new resource is named in a Location header.
    auto r = Response::json(resp.unsupportedList.has_value() ? 202 : 201, json(resp).dump());
    r.headers.emplace("location", href);
    return r;
}

Response OamPmService::list_jobs(const Request& req) {
    std::vector<std::string> wanted;
    for (auto [it, end] = req.query_params.equal_range("jobIdList"); it != end; ++it) {
        for (auto& id : sbi_core::http2::split_form_array(it->second)) {
            wanted.push_back(std::move(id));
        }
    }
    sa5_gen::measJobsRetrieval_ResponseType resp;
    resp.jobInfoList.emplace();
    const std::lock_guard lock(mutex_);
    for (const auto& [id, job] : jobs_) {
        if (wanted.empty() || std::ranges::find(wanted, id) != wanted.end()) {
            resp.jobInfoList->push_back(job.info);
        }
    }
    return Response::json(200, json(resp).dump());
}

Response OamPmService::get_job(const Request& req) {
    const std::lock_guard lock(mutex_);
    const auto it = jobs_.find(req.path_params.at("jobId"));
    if (it == jobs_.end()) {
        return error(404, "no measurement job " + req.path_params.at("jobId"));
    }
    sa5_gen::measJobsRetrieval_ResponseType resp;
    resp.jobInfoList = std::vector{it->second.info};
    return Response::json(200, json(resp).dump());
}

Response OamPmService::delete_job(const Request& req) {
    const std::lock_guard lock(mutex_);
    if (jobs_.erase(req.path_params.at("jobId")) == 0) {
        return error(404, "no measurement job " + req.path_params.at("jobId"));
    }
    return no_content();
}

Response OamPmService::create_subscription(const Request& req) {
    sa5_gen::Subscription body;
    if (auto bad = parse_body(req, body)) {
        return *bad;
    }
    // TS 28.532 11.6.1.3.2: consumerReference is mandatory.
    if (!body.consumerReference.has_value() || body.consumerReference->empty()) {
        return error(400, "consumerReference is required");
    }
    if (body.filter.has_value()) {
        return error(400, "filter is not supported by this simulator");
    }
    if (body.timeTick.has_value() && *body.timeTick < 0) {
        return error(400, "timeTick must not be negative");
    }
    const auto id = sbi_core::generate_uuid_v4();
    Subscription sub{.body = body, .expires = std::nullopt};
    if (body.timeTick.value_or(0) > 0) { // "0" (or absent): never terminated by the producer
        sub.expires = clock_() + std::chrono::minutes(*body.timeTick);
    }
    {
        const std::lock_guard lock(mutex_);
        if (subscriptions_.size() >= cfg_.max_subscriptions) {
            return error(429, "subscription limit reached (max_subscriptions)");
        }
        subscriptions_.emplace(id, std::move(sub));
    }
    auto r = Response::json(201, json(body).dump());
    r.headers.emplace("location", cfg_.advertised_base_url + file_base() + "/subscriptions/" + id);
    return r;
}

Response OamPmService::delete_subscription(const Request& req) {
    const std::lock_guard lock(mutex_);
    if (subscriptions_.erase(req.path_params.at("subscriptionId")) == 0) {
        return error(404, "no subscription " + req.path_params.at("subscriptionId"));
    }
    return no_content();
}

Response OamPmService::list_files(const Request& req) {
    const auto type = query(req, "fileDataType");
    if (!type.has_value()) {
        return error(400, "fileDataType is required");
    }
    std::optional<TimePoint> begin;
    std::optional<TimePoint> end;
    if (const auto b = query(req, "beginTime"); b && !(begin = sbi_core::parse_rfc3339(*b))) {
        return error(400, "beginTime is not an RFC 3339 date-time");
    }
    if (const auto e = query(req, "endTime"); e && !(end = sbi_core::parse_rfc3339(*e))) {
        return error(400, "endTime is not an RFC 3339 date-time");
    }
    json list = json::array();
    const std::lock_guard lock(mutex_);
    for (const auto& [name, file] : files_) {
        if (file.info.fileDataType->value == *type && (!begin || file.ready >= *begin) &&
            (!end || file.ready <= *end)) {
            list.push_back(file.info);
        }
    }
    return Response::json(200, list.dump());
}

Response OamPmService::download_file(const Request& req) {
    const std::lock_guard lock(mutex_);
    const auto it = files_.find(req.path_params.at("fileName"));
    if (it == files_.end()) {
        return error(404, "no file " + req.path_params.at("fileName"));
    }
    return Response::json(200, it->second.body);
}

std::vector<Outgoing> OamPmService::notify_all(const json& notification, const std::string& type) {
    std::vector<Outgoing> out;
    for (const auto& [id, sub] : subscriptions_) {
        auto body = notification;
        body["notificationId"] = next_notification_id_++;
        body["subscriptionId"] = id;
        out.push_back({*sub.body.consumerReference, body.dump(), type});
    }
    return out;
}

std::vector<Outgoing> OamPmService::tick(TimePoint now) {
    std::vector<Outgoing> out;
    const std::lock_guard lock(mutex_);
    std::erase_if(files_, [&](const auto& f) { return f.second.expires <= now; });
    std::erase_if(subscriptions_,
                  [&](const auto& s) { return s.second.expires && *s.second.expires <= now; });

    constexpr int kMaxPeriodsPerTick = 100; // a stalled clock never floods the subscribers
    for (auto& [id, job] : jobs_) {
        const auto period = std::chrono::seconds(job.reporting_seconds);
        for (int n = 0; n < kMaxPeriodsPerTick && job.next_report_end <= now; ++n) {
            const auto begin = job.next_report_end - period;
            if (job.stop && begin >= *job.stop) {
                break;
            }
            json notification{{"href", *job.info.href},
                              {"notificationType", ""},
                              {"eventTime", sbi_core::format_rfc3339(now)},
                              {"systemDN", cfg_.system_dn},
                              {"additionalText", kSimulatedText}};
            if (const auto failed = preparation_error(cfg_, job.spec, begin)) {
                sa5_gen::FileCreationErrorInfoList info;
                info.fileDataType = sa5_gen::FileDataType{sa5_gen::FileDataType::Performance};
                info.jobId = id;
                notification["notificationType"] =
                    sa5_gen::FileNotificationTypes::notifyFilePreparationError;
                notification["fileInfoList"] = json::array({info});
                notification["reason"] =
                    "file preparation failed (simulated scenario " + *failed + ")";
                auto sent = notify_all(notification, "notifyFilePreparationError");
                out.insert(out.end(), sent.begin(), sent.end());
            } else {
                const auto name = id + "-" + std::to_string(epoch_seconds(begin)) + ".json";
                StoredFile file;
                file.body = build_pm_file(cfg_, job.spec, begin, job.next_report_end).dump();
                file.ready = now;
                file.expires = now + std::chrono::seconds(cfg_.file_retention_seconds);
                file.info.fileLocation =
                    cfg_.advertised_base_url + std::string(kDownloadPath) + "/" + name;
                file.info.fileSize = static_cast<std::int64_t>(file.body.size());
                file.info.fileReadyTime = sbi_core::format_rfc3339(file.ready);
                file.info.fileExpirationTime = sbi_core::format_rfc3339(file.expires);
                file.info.fileFormat = std::string(kFileFormat);
                file.info.fileDataType = sa5_gen::FileDataType{sa5_gen::FileDataType::Performance};
                file.info.jobId = id;
                notification["notificationType"] = sa5_gen::FileNotificationTypes::notifyFileReady;
                notification["fileInfoList"] = json::array({file.info});
                files_.insert_or_assign(name, std::move(file));
                auto sent = notify_all(notification, "notifyFileReady");
                out.insert(out.end(), sent.begin(), sent.end());
            }
            job.next_report_end += period;
        }
    }
    return out;
}

void OamPmService::register_routes(sbi_core::http2::Server& server) {
    using sbi_core::http2::RouteAuth;
    // The SA5 YAMLs declare no security scheme: mTLS only, no OAuth2 (RouteAuth::None).
    const auto route = [&](const char* method, const std::string& path, auto member) {
        server.add_route(
            method,
            path,
            [this, member](const Request& req) { return (this->*member)(req); },
            RouteAuth::None);
    };
    route("POST", job_base() + "/measJobs", &OamPmService::create_job);
    route("GET", job_base() + "/measJobs", &OamPmService::list_jobs);
    route("GET", job_base() + "/measJobs/{jobId}", &OamPmService::get_job);
    route("DELETE", job_base() + "/measJobs/{jobId}", &OamPmService::delete_job);
    route("POST", file_base() + "/subscriptions", &OamPmService::create_subscription);
    route("DELETE",
          file_base() + "/subscriptions/{subscriptionId}",
          &OamPmService::delete_subscription);
    route("GET", file_base() + "/files", &OamPmService::list_files);
    route("GET", std::string(kDownloadPath) + "/{fileName}", &OamPmService::download_file);
}

} // namespace oam_pm
