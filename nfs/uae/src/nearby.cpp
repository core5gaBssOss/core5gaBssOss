#include "nearby.hpp"

namespace uae {

using nlohmann::json;

json nearby(const std::string& host,
            double range,
            const std::map<std::string, ue_tracking::UeState>& uavs,
            const ue_tracking::Cells& cells) {
    json out = json::array();
    for (const auto& one : ue_tracking::near(host, range, uavs, cells)) {
        out.push_back({{"nearbyUavId", {{"gpsi", one.gpsi}}},
                       {"nearbyUavLoc", one.location},
                       {"nearbyUavDist", one.metres}});
    }
    return out;
}

} // namespace uae
