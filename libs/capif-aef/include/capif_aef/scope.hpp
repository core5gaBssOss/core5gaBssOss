#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

// The scope of a CAPIF access token (TS 29.222 tables 8.5.4.2.6-1 and 8.5.4.2.8-1), with the finer
// levels of the feature CAPIF_Ext1:
//   3gpp#aefId1:apiName1,apiName2:res.subscriptions:op.create;aefId2:apiName1
namespace capif {

// "res.<resource>" and "op.<create|read|update|delete>"; none: the whole service API.
using Levels = std::set<std::string>;
// AEF identifier -> service API name -> its levels.
using Scope = std::map<std::string, std::map<std::string, Levels>>;

// nullopt when the text is not of that form.
[[nodiscard]] std::optional<Scope> parse_scope(std::string_view text);
[[nodiscard]] std::string format_scope(const Scope& scope);

// Is all of `asked` in `granted`?
[[nodiscard]] bool covers(const Scope& granted, const Scope& asked);

// May a request of `method` on `path` (without its query) be made with these levels? The value of a
// "res" level is a segment of the path after the API version. TS 29.222 shows "op.create",
// "op.read" and "op.update" in its examples and no list; they and "op.delete" are read as POST,
// GET, PUT or PATCH, and DELETE.
[[nodiscard]] bool
level_allows(const Levels& levels, std::string_view method, std::string_view path);

} // namespace capif
