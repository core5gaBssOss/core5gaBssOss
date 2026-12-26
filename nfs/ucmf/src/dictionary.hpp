#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"

namespace ucmf {

// Octets, opaque to the UCMF: the contents of the NGAP elements UE Radio Capability and UE Radio
// Capability for Paging, and of their S1AP counterparts. An empty one is not there.
struct Capability {
    std::string nr, eutra, nr_paging, eutra_paging;
    bool operator==(const Capability&) const = default;
};

struct Entry {
    std::uint32_t id = 0; // DicEntryId, from 1
    std::set<std::string> tacs;
    std::string radio_capability_id; // digits, tbcd_core::radio_capability_id
    Capability capability;
};

enum class Refusal {
    Unknown,
    OldVersion,        // a network-assigned ID of an earlier Version ID
    Duplicate,         // the manufacturer's ID is there already
    NeedsBothFormats,  // mode of operation A, TS 29.673 5.2.2.3
    ManufacturersOnly, // this model has to use its manufacturer's ID
    Full
};

// TS 23.501 V19.8.0 6.2.21: which radio capabilities a UE Radio Capability ID stands for.
class Dictionary {
public:
    struct Settings {
        std::uint8_t version = 0; // the Version ID in the network-assigned IDs
        bool both_formats = false;
        std::size_t most = 0;
        std::set<std::string> manufacturer_tacs; // models that shall use their manufacturer's ID
    };
    struct Assigned {
        Entry entry;
        bool created = false;
    };

    // Reads what `state` has; throws when it cannot be read.
    Dictionary(Settings settings, nf_config::StateMap& state);

    // The entry for these capabilities, a new one if there is none. The model joins it.
    tl::expected<Assigned, Refusal> assign(const std::string& tac, Capability capability);
    tl::expected<Entry, Refusal> resolve(const std::string& radio_capability_id) const;
    std::optional<Entry> get(std::uint32_t id) const;

    // An ID that a manufacturer assigned, from an AF.
    tl::expected<Entry, Refusal>
    add(const std::string& radio_capability_id, std::set<std::string> tacs, Capability capability);
    // False when there is none.
    bool change(const std::string& radio_capability_id,
                std::set<std::string> tacs,
                Capability capability);
    bool remove(const std::string& radio_capability_id);

    // The highest DicEntryId that was allocated, 0 when none was.
    std::uint32_t highest() const;
    // Whether the last start had another Version ID or other models in manufacturer_tacs.
    bool version_changed() const { return version_changed_; }
    bool models_changed() const { return models_changed_; }

private:
    Entry* find(const std::string& radio_capability_id);
    std::uint32_t next_id();
    void store(const Entry& entry);
    void erase(std::uint32_t id);

    Settings settings_;
    nf_config::StateMap& state_;
    mutable std::mutex mutex_;
    std::map<std::uint32_t, Entry> entries_;
    std::map<std::string, std::uint32_t> by_radio_id_;
    std::map<std::string, std::uint32_t> assigned_; // capabilities -> the network-assigned entry
    std::uint32_t highest_ = 0;
    bool version_changed_ = false, models_changed_ = false;
};

// What an AF gives as racsParam5Gs (UE-CapabilityRAT-ContainerList, TS 29.122 5.16.2.1.4) as the
// UERadioAccessCapabilityInformation of TS 38.331 V19.5.0 11.2.2, which NGAP carries. Nothing when
// it is empty or longer than one length field can say (16,383 octets).
std::optional<std::string> as_ngap_capability(const std::string& container_list);

} // namespace ucmf
