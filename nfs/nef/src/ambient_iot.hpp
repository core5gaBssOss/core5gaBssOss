#pragma once

// ADR-0981: Ambient IoT for an AF, Nnef_AIoT of TS 29.522 V19.8.0 4.4.49 and 5.45
// (TS29522_AIoT.yaml), TS 23.369 V19.5.0 6.2.2 and 6.2.3. The AIOTFs do the work (AIOT2,
// Naiotf_AIoT, TS29569_Naiotf_AIoT.yaml).
//
// DISCLOSED: the AIOTFs come from the configuration, which TS 23.369 5.3.1 allows, and not from the
// NRF or the ADM's last known AIOTF. An External Target Area is an External Area Identifier of the
// configuration; geographic areas and civic addresses are refused. Running operations are in
// memory.

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace nef {

// The `ambient_iot` setting.
struct AmbientIotSettings {
    struct Aiotf {
        std::string base_url;
        nlohmann::json areas; // AiotAreaId[]
    };
    std::vector<Aiotf> aiotfs;
    std::map<std::string, nlohmann::json> external_areas; // AiotAreaId[] by ExtAreaId
    std::size_t max_operations = 1000;
    std::chrono::seconds max_duration{3600};
};
tl::expected<AmbientIotSettings, std::string> parse_ambient_iot(const nlohmann::json& setting);

class AmbientIot {
public:
    using Post = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& url, const nlohmann::json& body)>;
    // An AIoTNotif of TS29522_AIoT.yaml. One after another.
    using Notify = std::function<void(
        const std::string& af_id, const std::string& url, const nlohmann::json& notification)>;

    // `callback`: the base of the URIs at which the AIOTFs notify, {callback}/{operation}/{part}.
    AmbientIot(AmbientIotSettings settings, std::string callback, Post post, Notify notify);

    // `operation`: "request-inv" with an InventoryReq, "request-cmd" with a CommandReq
    // of TS29522_AIoT.yaml.
    sbi_core::http2::Response request(const std::string& operation, const nlohmann::json& wanted);
    // An AIoTNotif of TS29569_Naiotf_AIoT.yaml.
    sbi_core::http2::Response notified(const std::string& operation,
                                       const std::string& part,
                                       const nlohmann::json& notification);

    // Ends what no AIOTF has ended in time. To be called now and then.
    void expire();

private:
    struct Operation {
        std::string af_id;
        std::string notify_uri;
        std::set<std::string> running; // the parts, one per AIOTF, that have not ended
        bool told_any = false;
        std::string fail_cause = "NO_SUCC_INV_RESP";
        std::chrono::steady_clock::time_point until;
    };
    // These need the lock. False: there is no room in the queue.
    bool tell(const Operation& op, const nlohmann::json& notification);
    bool tell_the_end(const std::string& id, const Operation& op);

    const AmbientIotSettings settings_;
    const std::string callback_;
    const Post post_;
    const Notify notify_;
    std::mutex mutex_;
    std::map<std::string, Operation> operations_;
    sbi_core::BoundedWorker worker_{10000}; // last
};

} // namespace nef
