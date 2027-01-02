#pragma once

// ADR-1114: where a phone is, from its cell (method CELLID of TS 29.572). The operator keeps the
// positions of the cells in the business table lmf.cell.

#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace lmf {

class Cells {
public:
    Cells() = default;
    explicit Cells(const std::vector<nlohmann::json>& rows);

    struct Cell {
        double latitude, longitude, radius_m;
    };
    // `ncgi` of TS 29.571. Null: the table does not have it.
    const Cell* of(const nlohmann::json& ncgi) const;

private:
    std::unordered_map<std::string, Cell> cells_; // MCC, MNC, '/' and the cell
};

struct Answer {
    int status = 200;
    nlohmann::json body; // LocationDataExt; with an error: nothing
    std::string cause;   // TS 29.572 table 6.1.6.3-1
    std::string detail;
};

// DetermineLocation for a request (InputData) whose form has been checked.
Answer locate(const Cells& cells,
              const nlohmann::json& request,
              std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

} // namespace lmf
