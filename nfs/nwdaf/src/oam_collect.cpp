#include "oam_collect.hpp"

#include <spdlog/spdlog.h>

#include <chrono>

namespace nwdaf {

namespace {

using nlohmann::json;

// Dedupe window for a notified file: a repeated notifyFileReady for the same fileLocation
// within it is not fetched or stored twice.
constexpr std::chrono::hours kFileDedupeTtl{24};

// The notification callbacks' error body (TS28532_FileDataReportingMnS.yaml: TS 28.623
// ErrorResponse), not ProblemDetails.
sbi_core::http2::Response sa5_error(int status, const std::string& info) {
    sa5_gen::ErrorResponse body;
    body.error = json{{"errorInfo", info}};
    return sbi_core::http2::Response::json(status, json(body).dump());
}

std::string strip_trailing_slash(std::string s) {
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

} // namespace

tl::expected<std::optional<OamCollectConfig>, std::string>
parse_oam_collect_config(const nlohmann::json& config, const std::optional<std::string>& base_url) {
    if (!base_url.has_value() || base_url->empty()) {
        return std::optional<OamCollectConfig>{};
    }
    try {
        const auto& oam = config.at("oam_pm");
        OamCollectConfig cfg;
        cfg.base_url = strip_trailing_slash(*base_url);
        cfg.mns_root = oam.at("mns_root").get<std::string>();
        cfg.mns_version = oam.at("mns_version").get<std::string>();
        for (const auto& j : oam.at("jobs")) {
            auto job = j.get<sa5_gen::measJobCreation_RequestType>();
            if (!job.iOCName.has_value() || !job.measurementCategoryList.has_value() ||
                !job.granularityPeriod.has_value()) {
                return tl::unexpected(std::string(
                    "oam_pm.jobs[]: iOCName, measurementCategoryList and granularityPeriod are "
                    "required"));
            }
            job.reportingMethod =
                sa5_gen::reportingMethod_Type{sa5_gen::reportingMethod_Type::file};
            cfg.jobs.push_back(std::move(job));
        }
        return std::optional<OamCollectConfig>(std::move(cfg));
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("invalid oam_pm configuration: ") + e.what());
    }
}

std::optional<std::string> refusal_reason(const sa5_gen::FileInfo& file,
                                          const std::string& base_url) {
    if (!file.fileLocation.has_value() || file.fileLocation->rfind(base_url + "/", 0) != 0) {
        return "fileLocation is not on the configured OAM (" + base_url + ")";
    }
    if (!file.fileDataType.has_value() ||
        file.fileDataType->value != sa5_gen::FileDataType::Performance) {
        return std::string("fileDataType is not Performance");
    }
    if (file.fileFormat.value_or("") != kSimulatedPmFileFormat) {
        return "fileFormat " + file.fileFormat.value_or("(absent)") +
               " is not one this NWDAF reads (only " + std::string(kSimulatedPmFileFormat) + ")";
    }
    return std::nullopt;
}

tl::expected<std::vector<nlohmann::json>, std::string>
records_from_pm_file(const nlohmann::json& file) {
    try {
        if (file.at("format").get<std::string>() != kSimulatedPmFileFormat) {
            return tl::unexpected("unknown PM file format " + file.at("format").dump());
        }
        const bool simulated = file.at("simulated").get<bool>();
        const auto job_id = file.at("jobId").get<std::string>();
        std::vector<json> out;
        for (const auto& period : file.at("granularityPeriods")) {
            for (const auto& obj : period.at("measObjects")) {
                for (const auto& m : obj.at("measurements")) {
                    json r = m;
                    r["simulated"] = simulated;
                    r["jobId"] = job_id;
                    r["measObjDn"] = obj.at("measObjDn");
                    r["iOCName"] = obj.at("iOCName");
                    r["beginTime"] = period.at("beginTime");
                    r["endTime"] = period.at("endTime");
                    out.push_back(std::move(r));
                }
            }
        }
        return out;
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("malformed PM file: ") + e.what());
    }
}

OamCollector::OamCollector(OamCollectConfig cfg,
                           CollectionStore& store,
                           std::shared_ptr<sw::redis::Redis> redis,
                           sbi_core::http2::Client& client,
                           std::mutex& client_mutex,
                           Observer observer)
    : cfg_(std::move(cfg)), store_(store), redis_(std::move(redis)), client_(client),
      client_mutex_(client_mutex), observe_(std::move(observer)),
      job_done_(cfg_.jobs.size(), false) {}

std::string OamCollector::job_base() const {
    return cfg_.base_url + cfg_.mns_root + "/PerfMeasJobCtrlMnS/" + cfg_.mns_version;
}

std::string OamCollector::file_base() const {
    return cfg_.base_url + cfg_.mns_root + "/fileDataReportingMnS/" + cfg_.mns_version;
}

OamCollector::Sent
OamCollector::send(const std::string& method, const std::string& url, const std::string& body) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body;
    }
    // The SA5 YAMLs declare no security scheme: mTLS, no access token.
    Sent out;
    const std::lock_guard lock(client_mutex_);
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        out.error = resp.error();
        return out;
    }
    out.status = resp->status;
    out.body = std::move(resp->body);
    if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
        out.location = it->second;
    }
    return out;
}

bool OamCollector::setup(const std::string& consumer_reference) {
    // Subscribe first, so no file of a job created below is missed.
    if (!subscribed_) {
        sa5_gen::Subscription sub;
        sub.consumerReference = consumer_reference;
        const auto r = send("POST", file_base() + "/subscriptions", json(sub).dump());
        if (r.status != 201) {
            spdlog::warn("nwdaf: OAM file data reporting subscription not accepted yet ({} {})",
                         r.status,
                         r.error.empty() ? r.body : r.error);
            return false;
        }
        subscribed_ = true;
        spdlog::info(
            "nwdaf: subscribed to OAM file data reporting at {} ({})", cfg_.base_url, r.location);
    }
    bool all_done = true;
    for (std::size_t i = 0; i < cfg_.jobs.size(); ++i) {
        if (job_done_[i]) {
            continue;
        }
        const auto& job = cfg_.jobs[i];
        const auto r = send("POST", job_base() + "/measJobs", json(job).dump());
        if (r.status == 201 || r.status == 202) {
            job_done_[i] = true;
            spdlog::info(
                "nwdaf: OAM measurement job for {} created ({})", *job.iOCName, r.location);
            if (r.status == 202) {
                try {
                    const auto resp =
                        json::parse(r.body).get<sa5_gen::measJobCreation_ResponseType>();
                    for (const auto& u : resp.unsupportedList.value_or(
                             std::vector<sa5_gen::unsupportedMeas_Type>{})) {
                        spdlog::warn("nwdaf: OAM does not support {} {}: {}",
                                     u.measurementTypeName.value_or(""),
                                     u.iOCInstance.value_or(""),
                                     u.reason.value_or(""));
                    }
                } catch (const json::exception& e) {
                    spdlog::warn("nwdaf: OAM 202 body unreadable: {}", e.what());
                }
            }
        } else if (r.status >= 400 && r.status < 500 && r.status != 429) {
            job_done_[i] = true; // a configuration the OAM refuses: retrying cannot help
            spdlog::error("nwdaf: OAM refused the measurement job for {} ({}): {}",
                          *job.iOCName,
                          r.status,
                          r.body);
        } else {
            all_done = false;
            spdlog::warn("nwdaf: OAM measurement job for {} not created yet ({} {})",
                         *job.iOCName,
                         r.status,
                         r.error);
        }
    }
    return all_done;
}

void OamCollector::collect(const sa5_gen::FileInfo& file) {
    if (const auto why = refusal_reason(file, cfg_.base_url)) {
        observe_("refused", *why);
        return;
    }
    const auto key = "nwdaf:oam:file:" + *file.fileLocation;
    if (!redis_->set(key, "1", kFileDedupeTtl, sw::redis::UpdateType::NOT_EXIST)) {
        observe_("duplicate", *file.fileLocation);
        return;
    }
    const auto r = send("GET", *file.fileLocation, "");
    tl::expected<std::vector<json>, std::string> records = tl::unexpected(std::string{});
    if (r.status == 200) {
        try {
            records = records_from_pm_file(json::parse(r.body));
        } catch (const json::exception& e) {
            records = tl::unexpected(std::string("PM file is not JSON: ") + e.what());
        }
    } else {
        records = tl::unexpected("GET " + *file.fileLocation + ": " + std::to_string(r.status) +
                                 " " + r.error);
    }
    if (!records.has_value()) {
        redis_->del(key); // let a later notification of the same file try again
        observe_("fetch_failed", records.error());
        return;
    }
    for (const auto& rec : *records) {
        store_.append(kOamPmSource, rec);
    }
    observe_("collected",
             *file.fileLocation + " (" + std::to_string(records->size()) + " records)");
}

sbi_core::http2::Response OamCollector::on_notification(const sbi_core::http2::Request& req) {
    json body;
    try {
        body = json::parse(req.body);
    } catch (const json::exception& e) {
        return sa5_error(400, std::string("malformed JSON: ") + e.what());
    }
    const auto type = body.value("notificationType", std::string{});
    try {
        if (type == sa5_gen::FileNotificationTypes::notifyFileReady) {
            const auto n = body.get<sa5_gen::NotifyFileReady>();
            for (const auto& file : n.fileInfoList.value_or(std::vector<sa5_gen::FileInfo>{})) {
                collect(file);
            }
        } else if (type == sa5_gen::FileNotificationTypes::notifyFilePreparationError) {
            const auto n = body.get<sa5_gen::NotifyFilePreparationError>();
            observe_("preparation_error", n.reason.value_or("(no reason)"));
        } else {
            return sa5_error(400, "notificationType " + type + " is not handled");
        }
    } catch (const json::exception& e) {
        return sa5_error(400, std::string("malformed notification: ") + e.what());
    }
    sbi_core::http2::Response resp;
    resp.status = 204;
    return resp;
}

} // namespace nwdaf
