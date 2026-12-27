#include "mns_core/managed_function.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "TS28541_5GcNrm_grp.hpp"
#include "mns_core/names.hpp"

namespace mns {

using nlohmann::json;

std::optional<json> ManagedFunction::attributes(const std::string& dn) {
    return dn == dn_ ? std::optional(read_()) : std::nullopt;
}

std::optional<std::set<std::string>> ManagedFunction::writable(const std::string& object_class) {
    if (object_class != class_of(dn_)) {
        return std::nullopt;
    }
    return std::set<std::string>{changeable_};
}

Result<std::string> ManagedFunction::create(const std::string&,
                                            const std::string&,
                                            const std::optional<std::string>&,
                                            const json&) {
    return tl::make_unexpected(
        not_allowed("OBJECT_CREATION_NOT_ALLOWED", "this function has the one object " + dn_));
}

Result<void> ManagedFunction::change(const std::string&, const json& attributes) {
    if (!attributes.contains(changeable_)) {
        return tl::make_unexpected(missing_value(changeable_));
    }
    return change_(attributes);
}

Result<void> ManagedFunction::remove(const std::string&) {
    return tl::make_unexpected(
        not_allowed("OBJECT_DELETION_NOT_ALLOWED", "the function runs, so its object stays"));
}

ManagementSettings parse_management(const json& setting, const std::string& object_class) {
    ManagementSettings out;
    for (const auto& [key, unused] : setting.items()) {
        if (key != "function_dn" && key != "manager_certificate_names") {
            throw std::invalid_argument("management: unknown \"" + key + "\"");
        }
    }
    out.dn = setting.value("function_dn", "");
    out.managers = setting.value("manager_certificate_names", std::set<std::string>{});
    if (!out.managers.empty() && (!is_dn(out.dn) || class_of(out.dn) != object_class)) {
        throw std::invalid_argument("management: function_dn has to be the DN of a " +
                                    object_class);
    }
    return out;
}

json plmn_info_list(const json& plmn_id, const json& snssais) {
    json out = json::array();
    for (const auto& s : snssais) {
        out.push_back({{"plmnId", plmn_id}, {"snssai", s}});
    }
    return out;
}

Result<std::vector<json>>
snssais_of(const json& plmn_info_list, const json& plmn_id, const std::string& attribute) {
    std::vector<json> out;
    try {
        for (const auto& info : plmn_info_list.get<std::vector<sa5_gen::PlmnInfo>>()) {
            if (!info.snssai.has_value() || !info.snssai->sst.has_value()) {
                return tl::make_unexpected(invalid_value(attribute, "an entry without an S-NSSAI"));
            }
            if (info.plmnId.has_value() && json(*info.plmnId) != plmn_id) {
                return tl::make_unexpected(
                    invalid_value(attribute, "an S-NSSAI of another network"));
            }
            json one{{"sst", *info.snssai->sst}};
            if (info.snssai->sd.has_value()) {
                auto sd = *info.snssai->sd;
                std::ranges::transform(sd, sd.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (sd.size() != 6 || !std::ranges::all_of(sd, [](unsigned char c) {
                        return std::isxdigit(c) != 0;
                    })) {
                    return tl::make_unexpected(invalid_value(attribute, "sd has six hex digits"));
                }
                one["sd"] = sd;
            }
            if (*info.snssai->sst < 0 || *info.snssai->sst > 255) {
                return tl::make_unexpected(invalid_value(attribute, "sst is 0 to 255"));
            }
            if (std::ranges::find(out, one) != out.end()) {
                return tl::make_unexpected(invalid_value(attribute, "an S-NSSAI twice"));
            }
            out.push_back(std::move(one));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(invalid_value(attribute, e.what()));
    }
    if (out.empty()) {
        return tl::make_unexpected(invalid_value(attribute, "it cannot be empty"));
    }
    return out;
}

std::string text_of(const json& snssai) {
    if (!snssai.contains("sd")) {
        return std::to_string(snssai.at("sst").get<int>());
    }
    auto sd = snssai.at("sd").get<std::string>();
    std::ranges::transform(
        sd, sd.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::to_string(snssai.at("sst").get<int>()) + "-" + sd;
}

std::set<std::string> texts_of(const json& plmn_info_list) {
    std::set<std::string> out;
    for (const auto& info : plmn_info_list) {
        out.insert(text_of(info.at("snssai")));
    }
    return out;
}

} // namespace mns
