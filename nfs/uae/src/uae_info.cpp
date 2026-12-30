#include "uae_info.hpp"

#include <charconv>
#include <cstdint>

namespace uae {
namespace {

constexpr std::string_view kNamespace = "urn:3gpp:ns:uaeInfo:1.0";
constexpr std::size_t kMostText = 4096;
constexpr std::int64_t kLongestLifetime = 10LL * 365 * 86400;

} // namespace

std::optional<Element> read_message(const std::string& document) {
    auto root = ue_tracking::read_xml(document, kNamespace);
    // <uae-info> in the schema (7.3.2), <UAE-info> in the procedures (clause 6).
    if (!root.has_value() || (root->name != "uae-info" && root->name != "UAE-info") ||
        root->children.empty()) {
        return std::nullopt;
    }
    return std::move(root->children.front());
}

std::string write_message(Element message) {
    return ue_tracking::write_xml({.name = "uae-info", .children = {std::move(message)}},
                                  kNamespace);
}

std::optional<DroneRequest> parse_uae_info(const Element& message) {
    DroneRequest out;
    out.ends = message.name == "de-registration-info";
    if (!out.ends && message.name != "registration-info") {
        return std::nullopt;
    }
    out.uav_id = message.value("UAV-id");
    out.information = message.value("UAS-UE-information");
    if (out.uav_id.empty() || out.uav_id.size() > kMostText || out.information.size() > kMostText) {
        return std::nullopt;
    }
    if (const auto* lifetime = message.child("proposed-registration-lifetime")) {
        const auto& digits = lifetime->text;
        std::int64_t value = 0;
        const auto [end, error] =
            std::from_chars(digits.data(), digits.data() + digits.size(), value);
        if (error != std::errc() || end != digits.data() + digits.size() || value < 1 ||
            value > kLongestLifetime) {
            return std::nullopt;
        }
        out.lifetime = std::chrono::seconds(value);
    }
    return out;
}

std::string write_result(bool ends, bool success, std::optional<std::chrono::seconds> lifetime) {
    Element message{.name = ends ? "de-registration-info" : "registration-info"};
    if (!ends && lifetime.has_value()) {
        message.children.push_back(
            {.name = "registration-lifetime", .text = std::to_string(lifetime->count())});
    }
    message.children.push_back({.name = "result", .text = success ? "success" : "failure"});
    return write_message(std::move(message));
}

} // namespace uae
