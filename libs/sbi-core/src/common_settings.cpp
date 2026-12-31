#include "sbi_core/common_settings.hpp"

#include "sbi_core/alternatives.hpp"
#include "sbi_core/indirect.hpp"
#include "sbi_core/rate_limit.hpp"

#include <spdlog/spdlog.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace sbi_core {

void apply_common_settings(http2::Server& server, const nlohmann::json& settings) {
    try {
        const auto limit = read_tps_limit(settings);
        const auto alternatives = settings.value("sbi_alternatives", nlohmann::json::array());
        auto table = std::make_shared<const http2::alternatives::Table>(alternatives.dump());
        const auto scp = settings.value("scp_base_url", std::string{});
        if (!scp.empty() && !scp.starts_with("https://")) {
            throw std::runtime_error("scp_base_url: no https address");
        }
        server.set_told_parameters(settings.value("told_parameters", nlohmann::json::object()),
                                   settings.value("nrf_base_url", std::string{}));
        http2::alternatives::use(std::move(table));
        http2::indirect::use_scp(scp);
        server.set_tps_limit(limit.sustained_tps, limit.burst);
    } catch (const nlohmann::json::exception& e) {
        throw std::runtime_error(e.what());
    }
}

} // namespace sbi_core
