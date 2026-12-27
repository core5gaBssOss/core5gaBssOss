#include "mns_core/names.hpp"

#include <algorithm>
#include <cctype>

namespace mns {

namespace {

bool made_of(std::string_view text, std::string_view more) {
    return !text.empty() && text.size() <= 128 && std::ranges::all_of(text, [&](unsigned char c) {
        return std::isalnum(c) != 0 || more.find(static_cast<char>(c)) != std::string_view::npos;
    });
}

std::string_view last_rdn(const std::string& dn) {
    const auto comma = dn.rfind(',');
    return std::string_view(dn).substr(comma == std::string::npos ? 0 : comma + 1);
}

} // namespace

bool is_id(std::string_view id) {
    return made_of(id, "_.-");
}

bool is_dn(std::string_view dn) {
    while (!dn.empty()) {
        const auto comma = dn.find(',');
        const auto rdn = dn.substr(0, comma);
        const auto equals = rdn.find('=');
        if (equals == std::string_view::npos || !made_of(rdn.substr(0, equals), "_") ||
            !is_id(rdn.substr(equals + 1))) {
            return false;
        }
        if (comma == std::string_view::npos) {
            return true;
        }
        dn.remove_prefix(comma + 1);
    }
    return false;
}

std::optional<std::string> dn_of_path(std::string_view path) {
    std::string dn(path);
    if (dn.find(',') != std::string::npos) {
        return std::nullopt;
    }
    std::ranges::replace(dn, '/', ',');
    for (const char* equals : {"%3D", "%3d"}) { // a client may write it so (RFC 3986 2.2)
        for (auto at = dn.find(equals); at != std::string::npos; at = dn.find(equals)) {
            dn.replace(at, 3, "=");
        }
    }
    return is_dn(dn) ? std::optional(dn) : std::nullopt;
}

std::string path_of(const std::string& dn) {
    std::string path = dn;
    std::ranges::replace(path, ',', '/');
    return path;
}

std::string class_of(const std::string& dn) {
    const auto rdn = last_rdn(dn);
    return std::string(rdn.substr(0, rdn.find('=')));
}

std::string id_of(const std::string& dn) {
    const auto rdn = last_rdn(dn);
    const auto equals = rdn.find('=');
    return equals == std::string_view::npos ? "" : std::string(rdn.substr(equals + 1));
}

std::string parent_of(const std::string& dn) {
    const auto comma = dn.rfind(',');
    return comma == std::string::npos ? "" : dn.substr(0, comma);
}

std::string
child_of(const std::string& parent, const std::string& object_class, const std::string& id) {
    return (parent.empty() ? "" : parent + ",") + object_class + "=" + id;
}

std::optional<int> levels_below(const std::string& dn, const std::string& base) {
    if (dn == base) {
        return 0;
    }
    if (!dn.starts_with(base + ",")) {
        return std::nullopt;
    }
    return static_cast<int>(
        std::ranges::count(dn.begin() + static_cast<std::ptrdiff_t>(base.size()), dn.end(), ','));
}

} // namespace mns
