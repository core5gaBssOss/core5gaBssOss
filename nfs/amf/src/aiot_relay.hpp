#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "gnb_association_registry.hpp"

namespace amf {

// Ambient IoT between the AIOTF and the gNBs: Namf_AIoT, TS 29.518 V19.8.0 5.8, TS 23.369 V19.5.0
// 6.2.4 (ADR-0980). The AMF does not look into what they send each other.
class AiotRelay {
public:
    AiotRelay(ngap::GnbAssociationRegistry& gnbs,
              std::size_t most_sessions,
              sbi_core::http2::TlsConfig tls);

    // MessageDelivery: `request` is the AiotMessageReq and `ngap` the binary part that it names.
    sbi_core::http2::Response transfer(const nlohmann::json& request,
                                       const std::vector<std::uint8_t>& ngap);

    // False when the message is none of Ambient IoT. `node` is the gNB's GlobalRanNodeId.
    bool from_gnb(const nlohmann::json& node, const std::vector<std::uint8_t>& pdu);

    // The gNB has set NG up anew or is gone, and its sessions with it.
    void forget(const nlohmann::json& node);

    std::size_t sessions();

private:
    using Key = std::tuple<std::string, std::string, std::uint16_t>; // gNB, AIOTF, Correlation ID

    ngap::GnbAssociationRegistry& gnbs_;
    const std::size_t most_sessions_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::map<Key, std::string> sessions_;    // the notification URI
    sbi_core::BoundedWorker worker_{100000}; // in order; last: ends before what it uses
};

} // namespace amf
