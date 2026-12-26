#pragma once

// ADR-0921: network time over the radio for an AF's UEs, ASTI of TS 29.522 V19.7.0 4.4.24.3 and
// 5.22 (TS29522_ASTI.yaml), TS 23.502 4.15.9.4. The NEF keeps what the AF sees and has the TSCTSF
// do the work (N85, Ntsctsf_ASTI, TS29565_Ntsctsf_ASTI.yaml). The AF never sees a SUPI.
//
// DISCLOSED: a coverage area is tracking areas; countries and geographical areas are refused, as
// this NEF has no map of them. One TSCTSF, from the configuration.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "stores.hpp"

namespace nef {

class TimeDistribution {
public:
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const std::string& body)>;
    // One AstiConfigNotification for `af_id` at `url`. It may come from any thread.
    using Notify = std::function<void(
        const std::string& af_id, const std::string& url, const nlohmann::json& notification)>;

    TimeDistribution(const std::string& tsctsf_base,
                     std::string self_base,
                     AfDocumentStore& store,
                     Send send,
                     Notify notify);

    // The store has room: `id` is made by it. Refused: nothing is kept.
    sbi_core::http2::Response
    create(const std::string& af_id, const std::string& id, const nlohmann::json& wanted);
    sbi_core::http2::Response
    replace(const std::string& af_id, const std::string& id, const nlohmann::json& wanted);
    sbi_core::http2::Response remove(const std::string& af_id, const std::string& id);
    // StatusRequestData.
    sbi_core::http2::Response status(const nlohmann::json& request);
    // AstiConfigNotification of the TSCTSF.
    sbi_core::http2::Response
    notified(const std::string& af_id, const std::string& id, const nlohmann::json& notification);

private:
    nlohmann::json
    at_tsctsf(const std::string& af_id, const std::string& id, const nlohmann::json& wanted) const;
    std::string post(const std::string& af_id,
                     const std::string& id,
                     const nlohmann::json& wanted,
                     std::optional<sbi_core::http2::Response>& refused);

    const std::string base_; // the collection at the TSCTSF
    const std::string self_base_;
    AfDocumentStore& store_;
    const Send send_;
    const Notify notify_;
    std::mutex mutex_;
    std::map<std::string, std::string> given_; // URL at the TSCTSF, by configId
};

} // namespace nef
