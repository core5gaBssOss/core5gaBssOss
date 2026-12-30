#include "ue_tracking/xml_element.hpp"

#include <algorithm>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <memory>

namespace ue_tracking {
namespace {

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) { return lower(x) == lower(y); });
}

std::string trimmed(std::string_view all) {
    const auto first = all.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos
               ? ""
               : std::string(all.substr(first, all.find_last_not_of(" \t\r\n") - first + 1));
}

// libxml2 refuses a document that is deeper than 256 elements.
Element tree_of(const xmlNode* node, std::string_view name_space) {
    Element out{.name = reinterpret_cast<const char*>(node->name)};
    for (const auto* one = node->children; one != nullptr; one = one->next) {
        if (one->type == XML_ELEMENT_NODE) {
            if (one->ns != nullptr && reinterpret_cast<const char*>(one->ns->href) == name_space) {
                out.children.push_back(tree_of(one, name_space));
            }
        } else if ((one->type == XML_TEXT_NODE || one->type == XML_CDATA_SECTION_NODE) &&
                   one->content != nullptr) {
            out.text += reinterpret_cast<const char*>(one->content);
        }
    }
    out.text = trimmed(out.text);
    return out;
}

void write(std::string& out, const Element& element, std::string_view attributes) {
    out += "<" + element.name;
    out += attributes;
    if (element.text.empty() && element.children.empty()) {
        out += "/>";
        return;
    }
    out += ">";
    for (const char c : element.text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            default:
                // XML 1.0 has no other control characters, not even as a reference.
                out += static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n' ? ' ' : c;
        }
    }
    for (const auto& child : element.children) {
        write(out, child, "");
    }
    out += "</" + element.name + ">";
}

} // namespace

const Element* Element::child(std::string_view wanted) const {
    const auto it =
        std::ranges::find_if(children, [&](const Element& one) { return same(one.name, wanted); });
    return it == children.end() ? nullptr : &*it;
}

std::string Element::value(std::string_view wanted) const {
    const auto* found = child(wanted);
    return found == nullptr ? "" : found->text;
}

std::optional<Element> read_xml(const std::string& document, std::string_view name_space) {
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
    if (root == nullptr || root->ns == nullptr ||
        reinterpret_cast<const char*>(root->ns->href) != name_space) {
        return std::nullopt;
    }
    return tree_of(root, name_space);
}

std::string write_xml(const Element& root, std::string_view name_space) {
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    write(out, root, " xmlns=\"" + std::string(name_space) + "\"");
    return out + "\n";
}

} // namespace ue_tracking
