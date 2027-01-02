#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "nef_client.hpp"

namespace seal {

// TS29522_5GLANParameterProvision.yaml at the NEF, N33.
class NefLan : public LanGroups {
public:
    NefLan(const NefClient::Settings& settings, const sbi_core::http2::TlsConfig& tls)
        : nef_(settings, "3gpp-5glan-pp", "5G LAN group", tls) {}
    tl::expected<std::string, Refusal> create(const nlohmann::json& params) override;
    tl::expected<std::string, Refusal> change(const std::string& uri,
                                              const nlohmann::json& params) override;
    tl::expected<void, Refusal> remove(const std::string& uri,
                                       const nlohmann::json& params) override;

private:
    NefClient nef_; // Groups makes one change at a time
};

} // namespace seal
