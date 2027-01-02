#pragma once

#include "sbi_core/http2_server.hpp"

#include <functional>
#include <string>

#include "place_history.hpp"
#include "place_reports.hpp"
#include "place_service.hpp"
#include "service_areas.hpp"

namespace seal {

constexpr const char* kServiceAreas = "/ss-vsac/v1";
constexpr const char* kTriggers = "/ss-lr/v1/trigger-configurations";
constexpr const char* kNear = "/ss-lair/v1/location-retrievals";
constexpr const char* kTracing = "/ss-lhie/v1/configurations";
constexpr const char* kHistory = "/ss-lhie/v1/reports";

using Route = std::function<void(const char* method,
                                 const std::string& path,
                                 const std::string& operation,
                                 sbi_core::http2::Handler handler)>;

struct PlaceParts {
    std::string self_base;
    PlaceService::Services services;
    std::function<ServiceAreas::Caller(const std::string& id)> caller;
    ServiceAreas& areas;
    PlaceReports& reports;
    PlaceHistory& history;
    PlaceService* follower; // nullptr: there is no NEF, so no places
};

// The location management APIs, TS 29.549 7.1. `parts` lives as long as the server.
void add_place_routes(const Route& route, const PlaceParts& parts);

} // namespace seal
