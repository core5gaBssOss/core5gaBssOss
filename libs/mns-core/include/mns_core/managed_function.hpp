// The one managed object of an NF: AMFFunction, NSSFFunction, NSACFFunction of TS 28.541 5.3, whose
// slices a manager reads and changes while the NF runs (ADR-0935, TS 28.531 7.11).
#pragma once

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "mns_core/prov_mns.hpp"

namespace mns {

class ManagedFunction final : public Objects {
public:
    using Read = std::function<nlohmann::json()>;
    using Change = std::function<Result<void>(const nlohmann::json& attributes)>;

    // `changeable`: the one attribute a manager may write.
    ManagedFunction(std::string dn, std::string changeable, Read read, Change change)
        : dn_(std::move(dn)), changeable_(std::move(changeable)), read_(std::move(read)),
          change_(std::move(change)) {}

    std::optional<nlohmann::json> attributes(const std::string& dn) override;
    std::vector<std::string> below(const std::string&) override { return {}; }
    std::optional<std::set<std::string>> writable(const std::string& object_class) override;
    Result<std::string> create(const std::string&,
                               const std::string&,
                               const std::optional<std::string>&,
                               const nlohmann::json&) override;
    Result<void> change(const std::string& dn, const nlohmann::json& attributes) override;
    Result<void> remove(const std::string& dn) override;

private:
    std::string dn_;
    std::string changeable_;
    Read read_;
    Change change_;
};

// The setting `management` of an NF: {"function_dn", "manager_certificate_names"}. Without manager
// names nobody manages it and there are no routes. Throws std::invalid_argument, also when the DN
// is not one of `object_class`.
struct ManagementSettings {
    std::string dn;
    std::set<std::string> managers;
};
ManagementSettings parse_management(const nlohmann::json& setting, const std::string& object_class);

// A PlmnInfoList (TS28541_NrNrm.yaml) of one PLMN and its S-NSSAIs ({"sst", "sd"}), both ways. An
// entry of another PLMN or without an S-NSSAI, a repeated one and an empty list are refused.
nlohmann::json plmn_info_list(const nlohmann::json& plmn_id, const nlohmann::json& snssais);
Result<std::vector<nlohmann::json>> snssais_of(const nlohmann::json& plmn_info_list,
                                               const nlohmann::json& plmn_id,
                                               const std::string& attribute);
// "1-000001", "2": an S-NSSAI and those of a valid PlmnInfoList, as keys.
std::string text_of(const nlohmann::json& snssai);
std::set<std::string> texts_of(const nlohmann::json& plmn_info_list);

} // namespace mns
