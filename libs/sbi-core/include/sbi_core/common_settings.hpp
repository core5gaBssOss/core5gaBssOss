#pragma once

#include "sbi_core/http2_server.hpp"
#include "sbi_core/rate_limit.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

// ADR-1029: the settings of every program with an SBI server that take effect while it runs:
//
//   const auto live = nf_config::on_change(sbi_core::kCommonSettings, [&](const auto& settings) {
//       sbi_core::apply_common_settings(server, settings);
//   });
namespace sbi_core {

inline const std::vector<std::string> kCommonSettings{
    "max_tps", "tps_burst", "sbi_alternatives", "scp_base_url", "told_parameters"};

// Throws std::runtime_error for a value that is none, and then has changed nothing.
void apply_common_settings(http2::Server& server, const nlohmann::json& settings);

} // namespace sbi_core
