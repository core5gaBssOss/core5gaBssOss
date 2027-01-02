#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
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

// The 5G LAN groups at the NEF: 5GLANParameterProvision, TS 29.522 V19.8.0 4.4.15.
class LanGroups {
public:
    LanGroups() = default;
    LanGroups(const LanGroups&) = delete;
    LanGroups& operator=(const LanGroups&) = delete;
    virtual ~LanGroups() = default;
    // `params`: 5GLanParameters. All answer the URI of the group there. The NEF forgets its
    // resources when it restarts, the UDM keeps the group: then it is made again first.
    virtual tl::expected<std::string, Refusal> create(const nlohmann::json& params) = 0;
    virtual tl::expected<std::string, Refusal> change(const std::string& uri,
                                                      const nlohmann::json& params) = 0;
    // `params`: what the group was made of.
    virtual tl::expected<void, Refusal> remove(const std::string& uri,
                                               const nlohmann::json& params) = 0;
};

class Groups {
public:
    struct Created {
        std::string id;
        nlohmann::json document;
    };

    // Hears each change, in their order: the document before and after it; null: there is none.
    using Told = std::function<void(
        const ValServices& services, const nlohmann::json& before, const nlohmann::json& after)>;
    void tell(Told told) { told_ = std::move(told); }

    // `lan`: nullptr when there is no NEF. `domain`: of the external group IDs made here.
    Groups(nf_config::StateMap& state, std::size_t most, LanGroups* lan, std::string domain);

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
    // A group as it is kept.
    struct Kept {
        nlohmann::json document;
        // Its 5G LAN group, or an empty URI.
        std::string uri;
        nlohmann::json params;
    };
    static Kept kept(const nlohmann::json& stored);
    static nlohmann::json stored(const Kept& group);
    // The group, when the caller may change it.
    tl::expected<Kept, Refusal>
    mine(const ValServices& services, const std::string& caller, const std::string& id) const;
    std::optional<Refusal> refused(const ValServices& services,
                                   const std::string& caller,
                                   nlohmann::json& document,
                                   const std::string& own_id) const;
    // 5GLanParameters of a group, TS 23.434 10.3.2.2 step 4.
    static tl::expected<nlohmann::json, Refusal> lan_params(const ValServices& services,
                                                            const nlohmann::json& document);
    // Makes, changes or ends the 5G LAN group. What is to be kept.
    tl::expected<Kept, Refusal>
    at_nef(const ValServices& services, const Kept& before, nlohmann::json document);
    // Stores `document` in place of `before`; the 5G LAN group first.
    tl::expected<nlohmann::json, Refusal> put(const ValServices& services,
                                              const std::string& id,
                                              const Kept& before,
                                              nlohmann::json document);

    std::mutex changing_; // one change at a time, so that a group ID stays the only one
    ue_tracking::Resources groups_;
    LanGroups* const lan_;
    const std::string domain_;
    Told told_ = [](const auto&, const auto&, const auto&) {};
};

// What a read of one group answers: all of it, or its ID with what the query asks for.
nlohmann::json selected(const nlohmann::json& document, bool with_members, bool with_configuration);

} // namespace seal
