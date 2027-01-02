#include "scscf_selector.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace icscf {

ScscfSelector::ScscfSelector(std::vector<Scscf> servers) : servers_(std::move(servers)) {}

std::optional<std::string> ScscfSelector::select(const Assistance& assistance,
                                                 const std::set<std::string>& tried) const {
    if (!assistance.names.empty()) {
        const auto name = std::ranges::find_if(
            assistance.names, [&](const std::string& n) { return !tried.contains(n); });
        return name == assistance.names.end() ? std::nullopt : std::optional(*name);
    }
    const auto servers = servers_.now();
    std::vector<const Scscf*> best;
    std::ptrdiff_t best_score = -1;
    for (const auto& server : *servers) {
        const auto has = [&](std::int64_t c) { return server.capabilities.contains(c); };
        if (tried.contains(server.server_name) || !std::ranges::all_of(assistance.mandatory, has)) {
            continue;
        }
        const auto score = std::ranges::count_if(assistance.optional, has);
        if (score > best_score) {
            best.clear();
            best_score = score;
        }
        if (score == best_score) {
            best.push_back(&server);
        }
    }
    if (best.empty()) {
        return std::nullopt;
    }
    return best[turn_.fetch_add(1) % best.size()]->server_name;
}

std::string ScscfSelector::next_hop(const std::string& server_name) const {
    const auto servers = servers_.now();
    const auto server = std::ranges::find(*servers, server_name, &Scscf::server_name);
    return server == servers->end() ? server_name : server->next_hop;
}

} // namespace icscf
