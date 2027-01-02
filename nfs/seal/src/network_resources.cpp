#include "network_resources.hpp"

#include <spdlog/spdlog.h>

#include <condition_variable>
#include <exception>
#include <mutex>
#include <stop_token>
#include <utility>

namespace seal {

NetworkResources::NetworkResources(const Settings& settings,
                                   Kept kept,
                                   const Standing::Services& services,
                                   const Groups& groups,
                                   Mailbox::Deliver deliver,
                                   const sbi_core::http2::TlsConfig& tls)
    : quality_orders_(settings.nef, settings.callback_base + kQosNews, tls),
      quality_kind_(settings.qualities, settings.longest, quality_orders_),
      quality_(kept.quality, {.most = settings.most}, services, groups, quality_kind_),
      background_orders_(settings.nef, tls), background_kind_(settings.costs, background_orders_),
      background_(kept.background, {.most = settings.most}, services, groups, background_kind_),
      measure_orders_(
          settings.nef, settings.callback_base + kMeasureNews, settings.measure_every, tls),
      measure_kind_(settings.measure_every, measure_orders_), measures_(settings.measure_every),
      monitoring_(kept.monitoring, {.most = settings.most}, services, groups, measure_kind_),
      monitor_(monitoring_,
               services,
               groups,
               measure_kind_,
               measures_,
               measure_orders_,
               std::move(deliver)),
      reporting_([this](const std::stop_token& stop) {
          std::mutex mutex;
          std::condition_variable_any wake;
          std::unique_lock lock(mutex);
          while (!wake.wait_for(
              lock, stop, std::chrono::seconds(1), [&] { return stop.stop_requested(); })) {
              try {
                  monitor_.send(Clock::now());
              } catch (const std::exception& e) {
                  spdlog::error("seal: the reports of measurements: {}", e.what());
              }
          }
      }) {}

void NetworkResources::measured(const std::string& gpsi, const nlohmann::json& notification) {
    for (const auto& event : notification.at("analyEventNotifs")) {
        measures_.note(gpsi, seal::measured(event), Clock::now());
    }
}

void NetworkResources::look_soon() {
    quality_.look_soon();
    background_.look_soon();
    monitoring_.look_soon();
}

} // namespace seal
