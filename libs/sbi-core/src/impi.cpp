#include "sbi_core/impi.hpp"

namespace sbi_core::impi {

std::optional<std::string> from_imsi(const std::string& imsi, std::size_t mnc_digits) {
    if (imsi.size() < 6 || imsi.size() > 15 ||
        imsi.find_first_not_of("0123456789") != std::string::npos || mnc_digits < 2 ||
        mnc_digits > 3) {
        return std::nullopt;
    }
    return imsi + "@ims.mnc" + (mnc_digits == 2 ? "0" : "") + imsi.substr(3, mnc_digits) + ".mcc" +
           imsi.substr(0, 3) + ".3gppnetwork.org";
}

std::optional<std::string> imsi_of(const std::string& impi) {
    const auto imsi = impi.substr(0, impi.find('@'));
    return impi == from_imsi(imsi, 2) || impi == from_imsi(imsi, 3) ? std::optional(imsi)
                                                                    : std::nullopt;
}

} // namespace sbi_core::impi
