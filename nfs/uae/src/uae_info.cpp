#include "uae_info.hpp"

#include <charconv>
#include <cstdint>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <memory>
#include <string_view>

namespace uae {
namespace {

constexpr std::string_view kNamespace = "urn:3gpp:ns:uaeInfo:1.0";
constexpr std::size_t kMostText = 4096;
constexpr std::int64_t kLongestLifetime = 10LL * 365 * 86400;

bool is(const xmlNode* node, std::string_view name) {
    return node->type == XML_ELEMENT_NODE && node->ns != nullptr &&
           reinterpret_cast<const char*>(node->ns->href) == kNamespace &&
           reinterpret_cast<const char*>(node->name) == name;
}

const xmlNode* child(const xmlNode* parent, std::string_view name) {
    for (const auto* node = parent->children; node != nullptr; node = node->next) {
        if (is(node, name)) {
            return node;
        }
    }
    return nullptr;
}

// Without the spaces around it; empty when it is not there.
std::string text(const xmlNode* parent, std::string_view name) {
    const auto* node = child(parent, name);
    if (node == nullptr) {
        return "";
    }
    const std::unique_ptr<xmlChar, decltype(xmlFree)> content(xmlNodeGetContent(node), xmlFree);
    const std::string_view all = content ? reinterpret_cast<const char*>(content.get()) : "";
    const auto first = all.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos
               ? ""
               : std::string(all.substr(first, all.find_last_not_of(" \t\r\n") - first + 1));
}

} // namespace

std::optional<DroneRequest> parse_uae_info(const std::string& document) {
    const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
        xmlReadMemory(document.data(),
                      static_cast<int>(document.size()),
                      nullptr,
                      nullptr,
                      XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING),
        &xmlFreeDoc);
    // No DTD: with it come entities.
    if (!doc || doc->intSubset != nullptr || doc->extSubset != nullptr) {
        return std::nullopt;
    }
    const auto* root = xmlDocGetRootElement(doc.get());
    // <uae-info> in the schema (7.3.2), <UAE-info> in the procedures (clause 6).
    if (root == nullptr || (!is(root, "uae-info") && !is(root, "UAE-info"))) {
        return std::nullopt;
    }
    DroneRequest out;
    const auto* message = child(root, "registration-info");
    if (message == nullptr) {
        message = child(root, "de-registration-info");
        out.ends = true;
    }
    if (message == nullptr) {
        return std::nullopt;
    }
    out.uav_id = text(message, "UAV-id");
    out.information = text(message, "UAS-UE-information");
    if (out.uav_id.empty() || out.uav_id.size() > kMostText || out.information.size() > kMostText) {
        return std::nullopt;
    }
    if (child(message, "proposed-registration-lifetime") != nullptr) {
        const auto digits = text(message, "proposed-registration-lifetime");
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
    const std::string message = ends ? "de-registration-info" : "registration-info";
    std::string out = R"(<?xml version="1.0" encoding="UTF-8"?>)"
                      "\n<uae-info xmlns=\"" +
                      std::string(kNamespace) + "\"><" + message + ">";
    if (!ends && lifetime.has_value()) {
        out += "<registration-lifetime>" + std::to_string(lifetime->count()) +
               "</registration-lifetime>";
    }
    out += std::string("<result>") + (success ? "success" : "failure") + "</result>";
    return out + "</" + message + "></uae-info>\n";
}

} // namespace uae
