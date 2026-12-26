#pragma once

// ADR-0902: the TSCTSF finds its UDM and BSF at the NRF (N96, Nnrf_NFDiscovery, TS 29.510 5.3.2.2)
// where the settings name none.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tsctsf {

// The apiRoots in a SearchResult that offer `service`: REGISTERED ones, by the profile's priority
// (lower first), then load.
std::vector<std::string> api_roots(const nlohmann::json& search_result, const std::string& service);

// ADR-0921, TS 29.565 5.4.2.2.2: the AMFs in a SearchResult that may serve one of the tracking
// areas (Tai objects), for `service`. One that names no areas may serve any (TS 29.510 AmfInfo).
struct Amf {
    std::string instance;
    std::string root;
};
std::vector<Amf> amfs_serving(const nlohmann::json& search_result,
                              const nlohmann::json& areas,
                              const std::string& service);

// One kind of producer. Safe to call from several threads.
class Producer {
public:
    // `configured`: its apiRoot by setting; empty: the NRF is asked.
    Producer(sbi_core::http2::Client& client,
             std::string nrf_base,
             std::string configured,
             std::string nf_type,
             std::string service);

    // Sends to `path` at the producer. One that does not answer is passed over for the next one,
    // and the NRF is asked again for the next request.
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    send(sbi_core::http2::ClientRequest request, const std::string& path);

    // The SearchResult of the NRF for this kind of NF; nullopt: no answer.
    std::optional<nlohmann::json> discover();

private:
    std::vector<std::string> roots();

    sbi_core::http2::Client& client_;
    const std::string nrf_base_;
    const std::string configured_;
    const std::string nf_type_;
    const std::string service_;
    std::mutex mutex_;
    std::vector<std::string> found_;
    std::chrono::steady_clock::time_point until_;
};

} // namespace tsctsf
