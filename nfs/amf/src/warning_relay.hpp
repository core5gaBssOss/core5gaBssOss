#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "gnb_association_registry.hpp"
#include "ngap_core/warning.hpp"
#include "subscriptions.hpp"

namespace amf {

// Public warnings between the CBCF (N50) and the gNBs (N2): TS 29.518 V19.8.0 5.2.2.4.1.3 and
// 5.2.2.4.4.3, TS 23.041 V19.4.0 9.1.3.5 (ADR-0910).
class WarningRelay {
public:
    WarningRelay(ngap::GnbAssociationRegistry& gnbs,
                 NonUeN2SubscriptionStore& subscriptions,
                 sbi_core::http2::TlsConfig tls);

    // NonUeN2MessageTransfer of N2 information class PWS: `data` is the
    // N2InformationTransferReqData and `ngap` its binary part.
    sbi_core::http2::Response transfer(const nlohmann::json& data,
                                       const std::vector<std::uint8_t>& ngap);

    // A new subscription in place of an earlier one of the same NF for the same class.
    std::string subscribe(const sbi_gen::NonUeN2InfoSubscriptionCreateData& data);

    // A gNB answers, or has restarted, or its broadcast has failed. `node` is its GlobalRanNodeId.
    void from_gnb(const nlohmann::json& node, const std::vector<std::uint8_t>& pdu);

private:
    // A request whose answers the CBCF wants to see.
    struct Asked {
        long procedure;
        std::uint16_t message_id;
        std::uint16_t serial;
        std::string nf_id;
        std::string omc_id;
        bool send_response;
    };
    bool subscribed(const char* information_class, const std::string& nf_id);
    void notify(const char* information_class,
                const std::string& nf_id,
                const nlohmann::json& pws_info,
                const std::vector<std::uint8_t>& pdu);
    void send(const std::string& uri, const nlohmann::json& data, const std::string& pdu);

    ngap::GnbAssociationRegistry& gnbs_;
    NonUeN2SubscriptionStore& subscriptions_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::deque<Asked> asked_;
    sbi_core::BoundedWorker worker_{10000}; // last: ends before what it uses
};

} // namespace amf
