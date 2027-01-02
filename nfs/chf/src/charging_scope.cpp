// ADR-0303: offering-scope matching, in its own translation unit for the same reason
// proportional_debit.cpp is (ADR-0297): it is pure predicate logic over two JSON values, and a
// test for it should not have to link the HTTP/2 client, the CDR writer and the ONNX quota sizer
// that charging_engine.cpp pulls in.

#include <algorithm>
#include <string>
#include <string_view>

#include "charging_condition.hpp"
#include "charging_engine.hpp"

namespace chf {

namespace {

// Only {"exists": false}, alone or in a list, says that a request may lack the attribute.
bool may_be_absent(const nlohmann::json& required) {
    if (required.is_array()) {
        return std::ranges::any_of(required, may_be_absent);
    }
    return required.is_object() && required.size() == 1 && required.contains("exists") &&
           required.at("exists") == false;
}

// A "*" stands for one part of a name, "**" for any number of them: "triggers.*.triggerType" is the
// type of any trigger, "Gy.**.Rating-Group.u32" that of any group it can be in.
bool name_fits(std::string_view pattern, std::string_view name) {
    while (true) {
        const auto part = pattern.substr(0, pattern.find('.'));
        const bool last = part.size() == pattern.size();
        if (part == "**") {
            if (last) {
                return true;
            }
            pattern.remove_prefix(part.size() + 1);
            while (!name_fits(pattern, name)) {
                const auto dot = name.find('.');
                if (dot == std::string_view::npos) {
                    return false;
                }
                name.remove_prefix(dot + 1);
            }
            return true;
        }
        const auto actual = name.substr(0, name.find('.'));
        if (part != "*" && part != actual) {
            return false;
        }
        if (last || actual.size() == name.size()) {
            return last && actual.size() == name.size();
        }
        pattern.remove_prefix(part.size() + 1);
        name.remove_prefix(actual.size() + 1);
    }
}

} // namespace

bool charging_scope_matches(const nlohmann::json& scope, const nlohmann::json& attributes) {
    // No scope at all constrains nothing -- every offering configured before this feature existed
    // keeps behaving exactly as it did.
    if (scope.is_null() || !scope.is_object() || scope.empty()) {
        return true;
    }
    for (const auto& [key, required] : scope.items()) {
        if (key.find('*') != std::string::npos) { // ADR-1042
            bool any = false;
            bool one_fits = false;
            for (const auto& [name, value] : attributes.items()) {
                if (name_fits(key, name)) {
                    any = true;
                    one_fits = one_fits || fits(required, value);
                }
            }
            if (any ? !one_fits : !may_be_absent(required)) {
                return false;
            }
            continue;
        }
        const auto actual = attributes.find(key);
        if (actual == attributes.end()) {
            if (key.starts_with("fact.") && fits(required, nullptr)) { // ADR-1003: not known
                continue;
            }
            if (may_be_absent(required)) {
                continue;
            }
            return false; // the request does not carry an attribute this offering constrains
        }
        if (!fits(required, *actual)) { // an array: "usable on slice 1 OR slice 10", one offering
            return false;
        }
    }
    return true;
}

bool rating_group_matches(const nlohmann::json& characteristic, std::int64_t rating_group) {
    if (characteristic.is_number_integer()) {
        return characteristic.get<std::int64_t>() == rating_group;
    }
    if (characteristic.is_array()) {
        for (const auto& candidate : characteristic) {
            if (candidate.is_number_integer() && candidate.get<std::int64_t>() == rating_group) {
                return true;
            }
        }
        return false;
    }
    // Anything else -- a string, an object, null -- is a misconfigured characteristic. It matches
    // NOTHING rather than everything: an offering whose rating-group scope cannot be read must not
    // silently become the offering that rates every request.
    return false;
}

} // namespace chf
