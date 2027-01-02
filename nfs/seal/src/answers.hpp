#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <set>
#include <string>

#include "groups.hpp"

// What the routes of all its APIs need.
namespace seal {

sbi_core::http2::Response refuse(const Refusal& refusal);
sbi_core::http2::Response wrong_query(const std::string& why, const char* cause);
sbi_core::http2::Response no_content();
std::string query(const sbi_core::http2::Request& req, const char* name);
std::set<std::string> query_all(const sbi_core::http2::Request& req, const char* name);

inline constexpr const char* kMergePatch = "application/merge-patch+json";
bool has_type(const sbi_core::http2::Request& req, const std::string& type);
bool is_merge_patch(const sbi_core::http2::Request& req);
sbi_core::http2::Response wrong_patch_type(const std::string& needed = kMergePatch);

} // namespace seal
