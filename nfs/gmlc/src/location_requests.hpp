#pragma once

// ADR-1114: RequestLocation (TS 29.515 5.2.2.2, TS 23.273 6.1): is the client allowed to ask, does
// the subscriber agree, at which AMF is the phone, and what does that AMF say about its position.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <string>

#include "clients.hpp"

namespace gmlc {

struct LocationSettings {
    std::string nrf_base;
    bool unknown_clients_may = false;
    bool without_privacy_data = false;
};

struct Located {
    int status = 200;
    nlohmann::json body;
    std::string cause, detail;
};

class LocationRequests {
public:
    LocationRequests(LocationSettings settings,
                     sbi_core::http2::Client& client,
                     std::function<std::shared_ptr<const Clients>()> clients,
                     std::function<void(nlohmann::json)> log) // a row of gmlc.location_request
        : settings_(std::move(settings)), client_(client), clients_(std::move(clients)),
          log_(std::move(log)) {}

    // `request`: an InputData whose form has been checked. Gives a LocationDataExt or an error.
    Located handle(const nlohmann::json& request);

private:
    Located find(const nlohmann::json& request, std::string& subscriber);
    sbi_core::http2::ClientResponse get(const std::string& url);

    LocationSettings settings_;
    sbi_core::http2::Client& client_;
    std::function<std::shared_ptr<const Clients>()> clients_;
    std::function<void(nlohmann::json)> log_;
    Pace pace_;
};

} // namespace gmlc
