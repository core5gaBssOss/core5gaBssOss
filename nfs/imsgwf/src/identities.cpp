#include "identities.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <utility>

#include "TS29562_Nhss_imsSDM.hpp"

namespace imsgwf {

using namespace std::chrono_literals;

std::optional<std::string> imsi_in(const std::string& body) {
    try {
        const auto data = nlohmann::json::parse(body).get<sbi_gen::PrivateIdentities>();
        for (const auto& id : data.privateIdentities) {
            if (id.privateIdentityType.value == sbi_gen::PrivateIdentityType::IMSI) {
                return id.privateIdentity;
            }
        }
    } catch (const nlohmann::json::exception& error) {
        spdlog::warn("imsgwf: malformed PrivateIdentities from the HSS: {}", error.what());
    }
    return std::nullopt;
}

HssIdentities::HssIdentities(sbi_core::http2::TlsConfig tls,
                             Config config,
                             std::function<Clock::time_point()> now)
    : client_(std::move(tls)), config_(std::move(config)), now_(std::move(now)) {
    client_.set_timeouts(1s, 2s); // a caller waits for this before the phone rings
}

std::optional<std::string> HssIdentities::imsi_of(const std::string& impu) {
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = cache_.find(impu); it != cache_.end() && it->second.second > now_()) {
            return it->second.first;
        }
    }
    sbi_core::http2::ClientRequest request;
    request.method = "GET";
    request.url = config_.hss_base + "/nhss-ims-sdm/v1/" +
                  sbi_core::uri::encode_path_segment("impu-" + impu) +
                  "/identities/private-identities";
    const auto response = client_.send(request);
    if (!response || response->status != 200) {
        spdlog::warn("imsgwf: the HSS gave no private identities ({})",
                     response ? std::to_string(response->status) : response.error());
        return std::nullopt;
    }
    auto imsi = imsi_in(response->body);
    if (imsi) {
        const std::scoped_lock lock(mutex_);
        if (cache_.size() >= config_.max_entries) {
            std::erase_if(cache_, [&](const auto& item) { return item.second.second <= now_(); });
            if (cache_.size() >= config_.max_entries) {
                cache_.clear();
            }
        }
        cache_[impu] = {*imsi, now_() + config_.ttl};
    }
    return imsi;
}

} // namespace imsgwf
