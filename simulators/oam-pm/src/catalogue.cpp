#include "catalogue.hpp"

#include <algorithm>

namespace oam_pm {

namespace {

// clang-format off
constexpr std::array<MeasurementDef, 8> kCatalogue{{
    // 5.1.1.1.1 Average delay DL air-interface: "a real representing the mean delay in 0.1
    // millisecond"; DRB.AirIfDelayDl or DRB.AirIfDelayDl_Filter; NRCellDU.
    {"DRB.AirIfDelayDl", "5.1.1.1.1", {"NRCellDU", ""}, "0.1ms", true, false, false, true},
    // 5.1.1.1.3 Average delay UL on over-the-air interface; same form.
    {"DRB.AirIfDelayUl", "5.1.1.1.3", {"NRCellDU", ""}, "0.1ms", true, false, false, true},
    // 5.1.1.3.1 Average DL UE throughput in gNB: "throughput in kbit per second"; DRB.UEThpDl,
    // optionally DRB.UEThpDl.QOS and DRB.UEThpDl.SNSSAI; NRCellDU.
    {"DRB.UEThpDl", "5.1.1.3.1", {"NRCellDU", ""}, "kbit/s", true, true, true, false},
    // 5.1.1.3.3 Average UL UE throughput in gNB; same form.
    {"DRB.UEThpUl", "5.1.1.3.3", {"NRCellDU", ""}, "kbit/s", true, true, true, false},
    // 5.4.7.1.1 Average UL GTP packet delay between PSA UPF and NG-RAN: "average delay in
    // microseconds"; GTP.DelayUlPsaUpfNgranMean.5QI and .SNSSAI; EP_N3, EP_N9.
    {"GTP.DelayUlPsaUpfNgranMean", "5.4.7.1.1", {"EP_N3", "EP_N9"}, "us", false, true, true, false},
    // 5.4.7.2.1 Average DL GTP packet delay between PSA UPF and NG-RAN; same form.
    {"GTP.DelayDlPsaUpfNgranMean", "5.4.7.2.1", {"EP_N3", "EP_N9"}, "us", false, true, true, false},
    // 5.4.9.1.1 Average DL packet delay between PSA UPF and UE: "average delay in 0.1ms";
    // GTP.DelayDlPsaUpfUeMean.SNSSAI; EP_N3, EP_N9.
    {"GTP.DelayDlPsaUpfUeMean", "5.4.9.1.1", {"EP_N3", "EP_N9"}, "0.1ms", false, false, true, false},
    // 5.4.9.2.1 Average UL packet delay between PSA UPF and UE; same form.
    {"GTP.DelayUlPsaUpfUeMean", "5.4.9.2.1", {"EP_N3", "EP_N9"}, "0.1ms", false, false, true, false},
}};
// clang-format on

} // namespace

std::span<const MeasurementDef> catalogue() {
    return kCatalogue;
}

const MeasurementDef* find_measurement(std::string_view name) {
    const auto it = std::ranges::find(kCatalogue, name, &MeasurementDef::name);
    return it == kCatalogue.end() ? nullptr : &*it;
}

bool measured_by(const MeasurementDef& def, std::string_view ioc) {
    return !ioc.empty() && (def.iocs[0] == ioc || def.iocs[1] == ioc);
}

} // namespace oam_pm
