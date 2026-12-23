#include "nas_algorithm_selection.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

#include "aka_crypto/nas_security.hpp"

namespace amf {

std::uint8_t algorithm_mask(std::uint8_t identity) {
    return identity <= 7 ? static_cast<std::uint8_t>(0x80u >> identity) : 0;
}

namespace {

std::optional<std::uint8_t> first_allowed(const std::vector<std::uint8_t>& priority,
                                          std::uint8_t ue_bitmap,
                                          std::uint8_t implemented) {
    for (const auto id : priority) {
        const auto mask = algorithm_mask(id);
        if (mask != 0 && (ue_bitmap & mask) != 0 && (implemented & mask) != 0) {
            return id;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<NasAlgorithms>
select_nas_algorithms(const std::vector<std::uint8_t>& ue_security_capability,
                      const NasAlgorithmPriority& priority,
                      std::uint8_t implemented_ciphering,
                      std::uint8_t implemented_integrity) {
    if (ue_security_capability.size() < 2) {
        return std::nullopt;
    }
    const auto ciphering =
        first_allowed(priority.ciphering, ue_security_capability[0], implemented_ciphering);
    const auto integrity =
        first_allowed(priority.integrity, ue_security_capability[1], implemented_integrity);
    if (!ciphering || !integrity) {
        return std::nullopt;
    }
    return NasAlgorithms{*ciphering, *integrity};
}

namespace {

std::uint8_t implemented_mask(bool (*implemented)(std::uint8_t)) {
    std::uint8_t mask = 0;
    for (std::uint8_t id = 0; id <= 7; ++id) {
        mask = static_cast<std::uint8_t>(mask | (implemented(id) ? algorithm_mask(id) : 0));
    }
    return mask;
}

std::expected<std::vector<std::uint8_t>, std::string>
parse_list(const std::vector<std::string>& names,
           const std::vector<std::string_view>& known, // index = algorithm identity
           bool (*implemented)(std::uint8_t)) {
    if (names.empty()) {
        return std::unexpected("the list is empty");
    }
    std::vector<std::uint8_t> out;
    for (const auto& name : names) {
        const auto it = std::find(known.begin(), known.end(), name);
        const auto id = static_cast<std::uint8_t>(it - known.begin());
        if (it == known.end() || !implemented(id)) {
            return std::unexpected("algorithm '" + name + "' is not available");
        }
        if (std::find(out.begin(), out.end(), id) != out.end()) {
            return std::unexpected("algorithm '" + name + "' is listed twice");
        }
        out.push_back(id);
    }
    return out;
}

} // namespace

std::expected<NasAlgorithmPriority, std::string>
parse_nas_algorithm_priority(const std::vector<std::string>& ciphering,
                             const std::vector<std::string>& integrity) {
    auto enc = parse_list(
        ciphering, {"NEA0", "128-NEA1", "128-NEA2"}, aka_crypto::nas_ciphering_implemented);
    if (!enc) {
        return std::unexpected("ciphering_priority: " + enc.error());
    }
    auto integ = parse_list(
        integrity, {"NIA0", "128-NIA1", "128-NIA2"}, aka_crypto::nas_integrity_implemented);
    if (!integ) {
        return std::unexpected("integrity_priority: " + integ.error());
    }
    return NasAlgorithmPriority{std::move(*enc), std::move(*integ)};
}

std::optional<NasAlgorithms>
select_nas_algorithms(const std::vector<std::uint8_t>& ue_security_capability,
                      const NasAlgorithmPriority& priority) {
    return select_nas_algorithms(ue_security_capability,
                                 priority,
                                 implemented_mask(aka_crypto::nas_ciphering_implemented),
                                 implemented_mask(aka_crypto::nas_integrity_implemented));
}

} // namespace amf
