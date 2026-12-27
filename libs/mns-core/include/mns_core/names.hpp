// Names of managed objects: the DN "SubNetwork=1,ManagedElement=core,NssfFunction=1" (TS 32.300)
// and its path "SubNetwork=1/ManagedElement=core/NssfFunction=1" in a URI (TS 32.158 4.2.3).
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace mns {

// Classes have letters, digits and '_', IDs also '.' and '-'. nullopt for anything else, so that a
// name never needs the escapes of TS 32.300.
std::optional<std::string> dn_of_path(std::string_view path);
bool is_dn(std::string_view dn);
bool is_id(std::string_view id);
std::string path_of(const std::string& dn);

std::string class_of(const std::string& dn);
std::string id_of(const std::string& dn);
std::string parent_of(const std::string& dn); // empty for a top object
std::string
child_of(const std::string& parent, const std::string& object_class, const std::string& id);
// How many levels `dn` is below `base`; 0 for the same one, nullopt when it is elsewhere.
std::optional<int> levels_below(const std::string& dn, const std::string& base);

} // namespace mns
