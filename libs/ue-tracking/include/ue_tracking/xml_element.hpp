#pragma once

// The XML documents between an application enabler and the devices: TS 24.257 7 (drones), TS 24.486
// (vehicles). One tree for both; each NF knows its own elements.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ue_tracking {

struct Element {
    std::string name;
    std::string text{}; // without the spaces around it
    std::vector<Element> children{};

    // The first of this name. In TS 24.257 the schema and the procedures write several names with
    // other capital letters, so these are not looked at.
    [[nodiscard]] const Element* child(std::string_view wanted) const;
    [[nodiscard]] std::string value(std::string_view wanted) const; // empty: not there
};

// The root, with the elements of this namespace. Nothing: no XML, or one with a DTD.
std::optional<Element> read_xml(const std::string& document, std::string_view name_space);
std::string write_xml(const Element& root, std::string_view name_space);

} // namespace ue_tracking
