#include "sbi_core/alternatives.hpp"

#include "sbi_core/sbi_headers.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <stdexcept>
#include <strings.h>
#include <utility>

namespace sbi_core::http2::alternatives {

namespace {

std::string api_root(const nlohmann::json& value) {
    auto root = value.get<std::string>();
    while (root.ends_with('/')) {
        root.pop_back();
    }
    if (!root.starts_with("https://") || root.size() == std::string("https://").size()) {
        throw std::runtime_error("sbi_alternatives: \"" + root + "\" is no https apiRoot");
    }
    return root;
}

} // namespace

Table::Table(const std::string& setting) {
    if (setting.empty()) {
        return;
    }
    try {
        for (const auto& entry : nlohmann::json::parse(setting)) {
            auto group = std::make_unique<Group>();
            group->api_roots.push_back(api_root(entry.at("api_root")));
            for (const auto& other : entry.at("alternatives")) {
                group->api_roots.push_back(api_root(other));
            }
            group->answer_timeout =
                std::chrono::milliseconds(entry.value("answer_timeout_ms", 5000));
            if (group->answer_timeout.count() <= 0) {
                throw std::runtime_error("sbi_alternatives: answer_timeout_ms must be above 0");
            }
            for (const auto& root : group->api_roots) {
                if (find(root) || std::ranges::count(group->api_roots, root) != 1) {
                    throw std::runtime_error("sbi_alternatives: " + root + " is there twice");
                }
            }
            groups_.push_back(std::move(group));
        }
    } catch (const nlohmann::json::exception& e) {
        throw std::runtime_error(std::string("sbi_alternatives: ") + e.what());
    }
}

std::optional<Table::Match> Table::find(const std::string& url) const {
    for (const auto& group : groups_) {
        for (const auto& root : group->api_roots) {
            if (url.starts_with(root) && (url.size() == root.size() || url[root.size()] == '/')) {
                return Match{group.get(), url.substr(root.size())};
            }
        }
    }
    return std::nullopt;
}

namespace {
std::atomic<std::shared_ptr<const Table>>& current_table() {
    static std::atomic<std::shared_ptr<const Table>> table{[] {
        const char* value = std::getenv("SBI_ALTERNATIVES");
        return std::make_shared<const Table>(value == nullptr ? "" : value);
    }()};
    return table;
}
} // namespace

std::shared_ptr<const Table> table() {
    return current_table().load();
}

void use(std::shared_ptr<const Table> table) {
    current_table().store(std::move(table));
}

bool can_be_repeated(const ClientRequest& request) {
    constexpr std::array kIdempotent{"GET", "HEAD", "PUT", "DELETE", "OPTIONS"};
    return std::ranges::find(kIdempotent, request.method) != kIdempotent.end() ||
           std::ranges::any_of(request.headers, [](const auto& h) {
               return strcasecmp(h.first.c_str(), std::string(headers::kRequestInfo).c_str()) ==
                          0 &&
                      headers::request_info_idempotency_key(h.second).has_value();
           });
}

} // namespace sbi_core::http2::alternatives
