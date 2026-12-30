#include "capif_aef/scope.hpp"

#include <algorithm>
#include <vector>

namespace capif {

namespace {

constexpr std::string_view kDiscriminator = "3gpp#";

std::vector<std::string_view> split(std::string_view text, char by) {
    std::vector<std::string_view> out;
    while (true) {
        const auto at = text.find(by);
        out.push_back(text.substr(0, at));
        if (at == std::string_view::npos) {
            return out;
        }
        text.remove_prefix(at + 1);
    }
}

bool plain(std::string_view name) {
    return !name.empty() && name.find_first_of("#:,; ") == std::string_view::npos;
}

bool level(std::string_view text) {
    return plain(text) && ((text.starts_with("res.") && text.size() > 4) ||
                           (text.starts_with("op.") && text.size() > 3));
}

} // namespace

std::optional<Scope> parse_scope(std::string_view text) {
    if (!text.starts_with(kDiscriminator)) {
        return std::nullopt;
    }
    text.remove_prefix(kDiscriminator.size());
    Scope out;
    for (const auto section : split(text, ';')) {
        const auto colon = section.find(':');
        if (colon == std::string_view::npos || !plain(section.substr(0, colon))) {
            return std::nullopt;
        }
        auto& apis = out[std::string(section.substr(0, colon))];
        for (const auto entry : split(section.substr(colon + 1), ',')) {
            const auto parts = split(entry, ':');
            if (!plain(parts.front()) ||
                !std::all_of(parts.begin() + 1, parts.end(), level)) {
                return std::nullopt;
            }
            const auto [api, is_new] = apis.try_emplace(std::string(parts.front()));
            if (!is_new) {
                return std::nullopt; // which levels would count?
            }
            for (auto it = parts.begin() + 1; it != parts.end(); ++it) {
                api->second.emplace(*it);
            }
        }
    }
    return out;
}

std::string format_scope(const Scope& scope) {
    std::string out(kDiscriminator);
    bool first_aef = true;
    for (const auto& [aef, apis] : scope) {
        if (apis.empty()) {
            continue;
        }
        out += first_aef ? "" : ";";
        first_aef = false;
        out += aef;
        char sep = ':';
        for (const auto& [name, levels] : apis) {
            out += sep;
            out += name;
            for (const auto& l : levels) {
                out += ':';
                out += l;
            }
            sep = ',';
        }
    }
    return out;
}

bool covers(const Scope& granted, const Scope& asked) {
    return std::ranges::all_of(asked, [&granted](const auto& section) {
        const auto aef = granted.find(section.first);
        return aef != granted.end() &&
               std::ranges::all_of(section.second, [&aef](const auto& entry) {
                   const auto have = aef->second.find(entry.first);
                   // Fewer levels are more access; each kind that is granted shall stay narrowed.
                   return have != aef->second.end() &&
                          (have->second.empty() || have->second == entry.second);
               });
    });
}

bool level_allows(const Levels& levels, std::string_view method, std::string_view path) {
    bool any_res = false;
    bool res = false;
    bool any_op = false;
    bool op = false;
    path = path.substr(0, path.find('?'));
    auto segments = split(path, '/');
    // "", the API name and its version.
    segments.erase(segments.begin(),
                   segments.begin() + std::min<std::ptrdiff_t>(3, std::ssize(segments)));
    for (const std::string_view l : levels) {
        if (l.starts_with("res.")) {
            any_res = true;
            res = res || std::ranges::find(segments, l.substr(4)) != segments.end();
        } else {
            any_op = true;
            const auto v = l.substr(3);
            op = op || (v == "create" && method == "POST") || (v == "read" && method == "GET") ||
                 (v == "update" && (method == "PUT" || method == "PATCH")) ||
                 (v == "delete" && method == "DELETE");
        }
    }
    return (!any_res || res) && (!any_op || op);
}

} // namespace capif
