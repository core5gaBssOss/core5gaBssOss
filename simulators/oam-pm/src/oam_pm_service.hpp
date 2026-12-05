#pragma once

#include "sbi_core/http2_server.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "TS28532_FileDataReportingMnS.hpp"
#include "TS28550_PerfMeasJobCtrlMnS.hpp"
#include "TS28623_ComDefs.hpp"
#include "pm_generator.hpp"
#include "sim_config.hpp"

// ADR-0740: the OAM (MnS producer) side of TS 23.288 6.2.3.2 "Procedure for data collection from
// OAM", SIMULATED. Implements, from the R19 YAML:
//   TS28550_PerfMeasJobCtrlMnS.yaml  POST/GET /measJobs, GET/DELETE /measJobs/{jobId}
//   TS28532_FileDataReportingMnS.yaml POST /subscriptions, DELETE /subscriptions/{subscriptionId},
//                                     GET /files, and the notifyFileReady /
//                                     notifyFilePreparationError callbacks
// plus the file download itself (TS 28.532 11.6.2: HTTPS, the producer is the server) at a
// project-chosen path, since the YAML leaves fileLocation's URI to the producer.

namespace oam_pm {

// A notification to POST to a subscriber's consumerReference.
struct Outgoing {
    std::string url;
    std::string body;
    std::string notification_type;
};

class OamPmService {
public:
    using Clock = std::function<TimePoint()>;

    explicit OamPmService(
        SimConfig cfg, Clock clock = [] { return std::chrono::system_clock::now(); });

    std::string job_base() const;  // {MnSRoot}/PerfMeasJobCtrlMnS/{MnSVersion}
    std::string file_base() const; // {MnSRoot}/fileDataReportingMnS/{MnSVersion}
    static constexpr const char* kDownloadPath = "/oam-pm/files";

    sbi_core::http2::Response create_job(const sbi_core::http2::Request& req);
    sbi_core::http2::Response list_jobs(const sbi_core::http2::Request& req);
    sbi_core::http2::Response get_job(const sbi_core::http2::Request& req);
    sbi_core::http2::Response delete_job(const sbi_core::http2::Request& req);
    sbi_core::http2::Response create_subscription(const sbi_core::http2::Request& req);
    sbi_core::http2::Response delete_subscription(const sbi_core::http2::Request& req);
    sbi_core::http2::Response list_files(const sbi_core::http2::Request& req);
    sbi_core::http2::Response download_file(const sbi_core::http2::Request& req);

    // Closes every reporting period that ended by `now`: writes its file (or records a
    // preparation error) and returns the notifications to send. Drops expired files and
    // subscriptions.
    std::vector<Outgoing> tick(TimePoint now);

    void register_routes(sbi_core::http2::Server& server);

private:
    struct Job {
        sa5_gen::measJobInfo_ResourceType info;
        JobSpec spec;
        std::int64_t reporting_seconds = 0;
        std::optional<TimePoint> stop;
        TimePoint next_report_end;
    };
    struct Subscription {
        sa5_gen::Subscription body;
        std::optional<TimePoint> expires;
    };
    struct StoredFile {
        sa5_gen::FileInfo info;
        std::string body;
        TimePoint ready;
        TimePoint expires;
    };

    std::vector<Outgoing> notify_all(const nlohmann::json& notification, const std::string& type);

    SimConfig cfg_;
    Clock clock_;
    std::mutex mutex_;
    std::map<std::string, Job> jobs_;
    std::map<std::string, Subscription> subscriptions_;
    std::map<std::string, StoredFile> files_;
    std::int64_t next_notification_id_ = 1;
};

} // namespace oam_pm
