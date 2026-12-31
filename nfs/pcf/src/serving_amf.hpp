#pragma once

// ADR-0998: the address of the AMF that serves a UE. The AMF names itself in a UE policy
// association
// (`servingNfId`, TS 29.525); the NRF knows where it is (TS 29.510, `target-nf-instance-id`).

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <tl/expected.hpp>

namespace pcf {

class ServingAmf {
public:
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::http2::ClientRequest&)>;
    // `configured`: the AMF of a UE whose own one is not named or cannot be found.
    ServingAmf(std::string nrf_base_url, std::string configured, Send send);

    // The apiRoot of its Namf_Communication. Blocking, when the NRF has to be asked.
    std::string at(const std::string& nf_instance_id);

private:
    struct Known {
        std::string api_root;
        std::chrono::steady_clock::time_point until;
    };
    const std::string nrf_base_url_;
    const std::string configured_;
    const Send send_;
    std::mutex mutex_;
    std::map<std::string, Known> known_;
};

} // namespace pcf
