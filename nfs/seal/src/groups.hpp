#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

// The groups of the group management server: SS_GroupManagement, TS 29.549 V19.9.0 7.2.1
// (TS29549_SS_GroupManagement.yaml). A group belongs to one or more VAL services. Whoever acts for
// one of them may read it, and who acts for all of them may change it.

struct Refusal {
    int status = 400;
    std::string why;
    std::string where; // JSON pointer of the attribute, for 400
};

class Groups {
public:
    struct Created {
        std::string id;
        nlohmann::json document;
    };

    Groups(nf_config::StateMap& state, std::size_t most);

    // `document`: VALGroupDocument.
    tl::expected<Created, Refusal>
    create(const ValServices& services, const std::string& caller, nlohmann::json document);
    tl::expected<nlohmann::json, Refusal>
    read(const ValServices& services, const std::string& caller, const std::string& id) const;
    // The new document. Its valGroupId is that of before.
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json document);
    // `patch`: VALGroupDocumentPatch as it came, RFC 7396.
    tl::expected<nlohmann::json, Refusal> change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const nlohmann::json& patch);
    tl::expected<void, Refusal>
    remove(const ValServices& services, const std::string& caller, const std::string& id);
    // Those that the caller may read, by ID. An empty string does not select.
    std::map<std::string, nlohmann::json> list(const ValServices& services,
                                               const std::string& caller,
                                               const std::string& group_id,
                                               const std::string& service_id) const;

private:
    tl::expected<nlohmann::json, Refusal>
    mine(const ValServices& services, const std::string& caller, const std::string& id) const;
    std::optional<Refusal> refused(const ValServices& services,
                                   const std::string& caller,
                                   nlohmann::json& document,
                                   const std::string& own_id) const;

    std::mutex changing_; // one change at a time, so that a group ID stays the only one
    ue_tracking::Resources groups_;
};

// What a read of one group answers: all of it, or its ID with what the query asks for.
nlohmann::json selected(const nlohmann::json& document, bool with_members, bool with_configuration);

} // namespace seal
