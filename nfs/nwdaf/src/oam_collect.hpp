#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <sw/redis++/redis++.h>
#include <tl/expected.hpp>
#include <vector>

#include "TS28532_FileDataReportingMnS.hpp"
#include "TS28550_PerfMeasJobCtrlMnS.hpp"
#include "TS28623_ComDefs.hpp"
#include "collection_store.hpp"

// ADR-0741: the NWDAF side of TS 23.288 6.2.3.2 "Procedure for data collection from OAM". The
// NWDAF (MnS consumer) creates TS 28.550 measurement jobs and a TS 28.532 file data reporting
// subscription at the OAM, receives notifyFileReady, fetches the file over HTTPS
// (TS 28.532 11.6.2) and appends one collection record per measured object, measurement and
// granularity period to the `oam_pm` timeline, for the group C analytics to read.
//
// Today's only OAM producer is the SIMULATED one (simulators/oam-pm, ADR-0740): the file format
// understood is its project-defined JSON, and every record carries the file's `simulated` flag.
// Directly at the OAM, not through the DCCF: the R19 DataSubscription (TS29575 / TS29574) has no
// OAM data source.

namespace nwdaf {

inline constexpr const char* kOamPmSource = "oam_pm";
inline constexpr std::string_view kSimulatedPmFileFormat = "x-5gc-r19-simulated-pm-json/1";

struct OamCollectConfig {
    std::string base_url;    // the OAM's https://host:port; files are fetched only from it
    std::string mns_root;    // e.g. "/3GPPManagement"
    std::string mns_version; // the YAML servers' MnSVersion
    std::vector<sa5_gen::measJobCreation_RequestType> jobs;
};

// From config: `oam_pm_base_url` (absent: no OAM collection) and the `oam_pm` object
// {mns_root, mns_version, jobs[measJobCreation-RequestType]}. reportingMethod is forced to file.
tl::expected<std::optional<OamCollectConfig>, std::string>
parse_oam_collect_config(const nlohmann::json& config, const std::optional<std::string>& base_url);

// Why a notified file must not be fetched, or nullopt to fetch it: a fileLocation outside the
// configured OAM (never fetch a URL just because a notification named it), a file format this
// NWDAF cannot read, or a data type other than Performance.
std::optional<std::string> refusal_reason(const sa5_gen::FileInfo& file,
                                          const std::string& base_url);

// One record per (measured object, measurement, granularity period) of a PM file, with the job,
// the period and the file's `simulated` flag. Error when the body is not that format.
tl::expected<std::vector<nlohmann::json>, std::string>
records_from_pm_file(const nlohmann::json& file);

class OamCollector {
public:
    // Outcome hook for metrics/logs: "collected", "preparation_error", "refused", "fetch_failed",
    // "duplicate".
    using Observer = std::function<void(std::string_view outcome, const std::string& detail)>;

    OamCollector(OamCollectConfig cfg,
                 CollectionStore& store,
                 std::shared_ptr<sw::redis::Redis> redis,
                 sbi_core::http2::Client& client,
                 std::mutex& client_mutex,
                 Observer observer);

    // Steps 1-2: the subscription (to `consumer_reference`), then every configured job. Returns
    // true once nothing is left to do; call again (after a pause) while it returns false. A job
    // the OAM refuses outright (4xx) is logged and not retried.
    bool setup(const std::string& consumer_reference);

    // Step 4 and the file transfer: the consumerReference route's handler.
    sbi_core::http2::Response on_notification(const sbi_core::http2::Request& req);

    std::string job_base() const;
    std::string file_base() const;

private:
    struct Sent {
        long status = -1;
        std::string body;
        std::string location;
        std::string error;
    };
    Sent send(const std::string& method, const std::string& url, const std::string& body);
    void collect(const sa5_gen::FileInfo& file);

    OamCollectConfig cfg_;
    CollectionStore& store_;
    std::shared_ptr<sw::redis::Redis> redis_;
    sbi_core::http2::Client& client_;
    std::mutex& client_mutex_;
    Observer observe_;
    bool subscribed_ = false;
    std::vector<bool> job_done_;
};

} // namespace nwdaf
