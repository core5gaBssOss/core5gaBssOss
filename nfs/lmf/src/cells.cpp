#include "cells.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>

namespace lmf {

using nlohmann::json;

Cells::Cells(const std::vector<json>& rows) {
    for (const auto& row : rows) {
        cells_.emplace(row.at("network").get<std::string>() + "/" +
                           row.at("cell").get<std::string>(),
                       Cell{.latitude = row.at("latitude").get<double>(),
                            .longitude = row.at("longitude").get<double>(),
                            .radius_m = row.at("radius_m").get<double>()});
    }
}

const Cells::Cell* Cells::of(const json& ncgi) const {
    const auto& plmn = ncgi.at("plmnId");
    auto cell = ncgi.at("nrCellId").get<std::string>();
    std::ranges::transform(cell, cell.begin(), [](char c) {
        return c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    const auto it = cells_.find(plmn.at("mcc").get<std::string>() +
                                plmn.at("mnc").get<std::string>() + "/" + cell);
    return it == cells_.end() ? nullptr : &it->second;
}

Answer locate(const Cells& cells, const json& request, std::chrono::system_clock::time_point now) {
    const auto failed = [](std::string why) {
        return Answer{.status = 500,
                      .body = nullptr,
                      .cause = "POSITIONING_FAILED",
                      .detail = std::move(why)};
    };
    if (request.contains("ldrType")) {
        return {.status = 501,
                .body = nullptr,
                .cause = "UNSUPPORTED_EVENT_TYPE",
                .detail = "only one position now, no later or repeated ones"};
    }
    if (!request.contains("ncgi")) {
        return failed("without the NR cell of the phone there is no position");
    }
    const auto* const cell = cells.of(request.at("ncgi"));
    if (cell == nullptr) {
        return failed("the position of this cell is not known");
    }

    const json point{{"lat", cell->latitude}, {"lon", cell->longitude}};
    json area{
        {"shape", "POINT_UNCERTAINTY_CIRCLE"}, {"point", point}, {"uncertainty", cell->radius_m}};
    if (const auto shapes = request.value("supportedGADShapes", json::array());
        !shapes.empty() && std::ranges::find(shapes, "POINT_UNCERTAINTY_CIRCLE") == shapes.end()) {
        if (std::ranges::find(shapes, "POINT") == shapes.end()) {
            return failed("none of the shapes asked for can be given");
        }
        area = {{"shape", "POINT"}, {"point", point}};
    }
    json out{{"locationEstimate", std::move(area)},
             {"ncgi", request.at("ncgi")},
             {"timestampOfLocationEstimate", sbi_core::format_rfc3339(now)},
             {"ageOfLocationEstimate", 0},
             {"positioningDataList",
              json::array({{{"method", "CELLID"},
                            {"mode", "CONVENTIONAL"},
                            {"usage", "SUCCESS_RESULTS_USED_TO_GENERATE_LOCATION"}}})}};
    const auto qos = request.value("locationQoS", json::object());
    if (const auto wanted = qos.find("hAccuracy"); wanted != qos.end()) {
        const bool good = cell->radius_m <= wanted->get<double>();
        if (!good && qos.value("lcsQosClass", "") == "ASSURED") { // TS 23.273 4.1b
            return failed("the cell is larger than the accuracy that must be met");
        }
        out["accuracyFulfilmentIndicator"] =
            good ? "REQUESTED_ACCURACY_FULFILLED" : "REQUESTED_ACCURACY_NOT_FULFILLED";
    }
    return {.status = 200, .body = std::move(out), .cause = {}, .detail = {}};
}

} // namespace lmf
