#include "dictionary.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include "aka_crypto/hex.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace ucmf {

using nlohmann::json;
namespace radio_id = tbcd_core::radio_capability_id;

namespace {

constexpr const char* kAbout = "about";

std::string hex(const std::string& octets) {
    return aka_crypto::to_hex(std::vector<std::uint8_t>(octets.begin(), octets.end()));
}
std::string octets(const json& from, const char* name) {
    const auto text = from.value(name, "");
    const auto bytes = aka_crypto::from_hex(text);
    if (!bytes.has_value()) {
        throw std::runtime_error(std::string("a stored dictionary entry has a damaged ") + name);
    }
    return {bytes->begin(), bytes->end()};
}

// The two are kept apart by their lengths, so that no other pair gives the same text.
std::string key_of(const Capability& c) {
    return std::to_string(c.nr.size()) + ":" + c.nr + c.eutra;
}

json to_json(const Entry& e) {
    return {{"tacs", e.tacs},
            {"radio_capability_id", e.radio_capability_id},
            {"nr", hex(e.capability.nr)},
            {"eutra", hex(e.capability.eutra)},
            {"nr_paging", hex(e.capability.nr_paging)},
            {"eutra_paging", hex(e.capability.eutra_paging)}};
}

// TS 23.003 29.2: type 1, the Version ID, and the radio configuration identifier.
std::string network_id(std::uint8_t version, std::uint32_t entry) {
    std::array<char, radio_id::kNetworkDigits + 1> text{};
    std::snprintf(text.data(), text.size(), "1%02X%011X", unsigned{version}, unsigned{entry});
    return text.data();
}

} // namespace

Dictionary::Dictionary(Settings settings, nf_config::StateMap& state)
    : settings_(std::move(settings)), state_(state) {
    json about;
    std::vector<std::uint32_t> old;
    for (const auto& [key, value] : state_.load()) {
        const auto stored = json::parse(value);
        if (key == kAbout) {
            about = stored;
            continue;
        }
        Entry e;
        e.id = static_cast<std::uint32_t>(std::stoul(key));
        e.tacs = stored.at("tacs").get<std::set<std::string>>();
        e.radio_capability_id = stored.at("radio_capability_id").get<std::string>();
        e.capability = {octets(stored, "nr"),
                        octets(stored, "eutra"),
                        octets(stored, "nr_paging"),
                        octets(stored, "eutra_paging")};
        highest_ = std::max(highest_, e.id);
        if (radio_id::by_network(e.radio_capability_id)) {
            if (e.radio_capability_id != network_id(settings_.version, e.id)) {
                old.push_back(e.id);
                continue;
            }
            // A model that has to use its manufacturer's ID leaves (TS 23.501 6.2.21).
            const auto before = e.tacs.size();
            std::erase_if(e.tacs,
                          [&](const auto& t) { return settings_.manufacturer_tacs.contains(t); });
            if (e.tacs.empty()) {
                old.push_back(e.id);
                continue;
            }
            if (e.tacs.size() != before) {
                store(e);
            }
            assigned_[key_of(e.capability)] = e.id;
        }
        by_radio_id_[e.radio_capability_id] = e.id;
        entries_[e.id] = std::move(e);
    }
    for (const auto id : old) {
        state_.remove(std::to_string(id));
    }
    if (about.is_object()) {
        highest_ = std::max(highest_, about.value("highest", 0U));
        version_changed_ = about.value("version", 0) != settings_.version;
        models_changed_ = about.value("manufacturer_tacs", std::set<std::string>{}) !=
                          settings_.manufacturer_tacs;
    } else {
        models_changed_ = !settings_.manufacturer_tacs.empty();
    }
    state_.put(kAbout,
               json{{"version", settings_.version},
                    {"manufacturer_tacs", settings_.manufacturer_tacs},
                    {"highest", highest_}}
                   .dump());
}

void Dictionary::store(const Entry& entry) {
    state_.put(std::to_string(entry.id), to_json(entry).dump());
}

void Dictionary::erase(std::uint32_t id) {
    const auto it = entries_.find(id);
    by_radio_id_.erase(it->second.radio_capability_id);
    if (const auto a = assigned_.find(key_of(it->second.capability));
        a != assigned_.end() && a->second == id) {
        assigned_.erase(a);
    }
    entries_.erase(it);
    state_.remove(std::to_string(id));
}

// Never the number of an entry that went: an AMF may know it still.
std::uint32_t Dictionary::next_id() {
    ++highest_;
    state_.put(kAbout,
               json{{"version", settings_.version},
                    {"manufacturer_tacs", settings_.manufacturer_tacs},
                    {"highest", highest_}}
                   .dump());
    return highest_;
}

Entry* Dictionary::find(const std::string& radio_capability_id) {
    const auto it = by_radio_id_.find(radio_capability_id);
    return it == by_radio_id_.end() ? nullptr : &entries_.at(it->second);
}

tl::expected<Dictionary::Assigned, Refusal> Dictionary::assign(const std::string& tac,
                                                               Capability capability) {
    const std::lock_guard lock(mutex_);
    if (settings_.manufacturer_tacs.contains(tac)) {
        return tl::make_unexpected(Refusal::ManufacturersOnly);
    }
    auto known = assigned_.find(key_of(capability));
    if (known == assigned_.end() && (capability.nr.empty() || capability.eutra.empty())) {
        // One format only: an entry with both has it too.
        known = std::find_if(assigned_.begin(), assigned_.end(), [&](const auto& a) {
            const auto& c = entries_.at(a.second).capability;
            return capability.nr.empty() ? c.eutra == capability.eutra : c.nr == capability.nr;
        });
    }
    if (known != assigned_.end()) {
        auto& entry = entries_.at(known->second);
        bool changed = entry.tacs.insert(tac).second;
        for (const auto part : {&Capability::nr_paging, &Capability::eutra_paging}) {
            if (!(capability.*part).empty() && entry.capability.*part != capability.*part) {
                entry.capability.*part = capability.*part;
                changed = true;
            }
        }
        if (changed) {
            store(entry);
        }
        return Assigned{entry, false};
    }
    if (settings_.both_formats && (capability.nr.empty() || capability.eutra.empty())) {
        return tl::make_unexpected(Refusal::NeedsBothFormats);
    }
    if (entries_.size() >= settings_.most ||
        highest_ == std::numeric_limits<std::uint32_t>::max()) {
        return tl::make_unexpected(Refusal::Full);
    }
    Entry entry;
    entry.id = next_id();
    entry.tacs = {tac};
    entry.radio_capability_id = network_id(settings_.version, entry.id);
    entry.capability = std::move(capability);
    store(entry);
    assigned_[key_of(entry.capability)] = entry.id;
    by_radio_id_[entry.radio_capability_id] = entry.id;
    return Assigned{entries_[entry.id] = entry, true};
}

tl::expected<Entry, Refusal> Dictionary::resolve(const std::string& radio_capability_id) const {
    const std::lock_guard lock(mutex_);
    if (const auto it = by_radio_id_.find(radio_capability_id); it != by_radio_id_.end()) {
        return entries_.at(it->second);
    }
    const bool old =
        radio_id::by_network(radio_capability_id) &&
        radio_capability_id.substr(1, 2) != network_id(settings_.version, 0).substr(1, 2);
    return tl::make_unexpected(old ? Refusal::OldVersion : Refusal::Unknown);
}

std::optional<Entry> Dictionary::get(std::uint32_t id) const {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(id);
    return it == entries_.end() ? std::nullopt : std::optional(it->second);
}

tl::expected<Entry, Refusal> Dictionary::add(const std::string& radio_capability_id,
                                             std::set<std::string> tacs,
                                             Capability capability) {
    const std::lock_guard lock(mutex_);
    if (find(radio_capability_id) != nullptr) {
        return tl::make_unexpected(Refusal::Duplicate);
    }
    if (entries_.size() >= settings_.most ||
        highest_ == std::numeric_limits<std::uint32_t>::max()) {
        return tl::make_unexpected(Refusal::Full);
    }
    Entry entry{next_id(), std::move(tacs), radio_capability_id, std::move(capability)};
    store(entry);
    by_radio_id_[radio_capability_id] = entry.id;
    return entries_[entry.id] = entry;
}

bool Dictionary::change(const std::string& radio_capability_id,
                        std::set<std::string> tacs,
                        Capability capability) {
    const std::lock_guard lock(mutex_);
    auto* entry = find(radio_capability_id);
    if (entry == nullptr) {
        return false;
    }
    entry->tacs = std::move(tacs);
    entry->capability = std::move(capability);
    store(*entry);
    return true;
}

bool Dictionary::remove(const std::string& radio_capability_id) {
    const std::lock_guard lock(mutex_);
    const auto* entry = find(radio_capability_id);
    if (entry == nullptr) {
        return false;
    }
    erase(entry->id);
    return true;
}

std::uint32_t Dictionary::highest() const {
    const std::lock_guard lock(mutex_);
    return highest_;
}

std::optional<std::string> as_ngap_capability(const std::string& container_list) {
    // Unaligned PER. Five bits are 0: criticalExtensions is c1, c1 is the message, no
    // nonCriticalExtension. Then the length and the octets, and 0 up to the end of an octet.
    constexpr std::size_t kLongest = 16383;
    if (container_list.empty() || container_list.size() > kLongest) {
        return std::nullopt;
    }
    std::string plain;
    if (container_list.size() < 128) {
        plain.push_back(static_cast<char>(container_list.size()));
    } else {
        plain.push_back(static_cast<char>(0x80 | container_list.size() >> 8));
        plain.push_back(static_cast<char>(container_list.size() & 0xFF));
    }
    plain += container_list;
    std::string out;
    std::uint8_t carried = 0; // the last 5 bits of the octet before
    for (const char c : plain) {
        const auto octet = static_cast<std::uint8_t>(c);
        out.push_back(static_cast<char>(carried << 3 | octet >> 5));
        carried = octet & 0x1F;
    }
    out.push_back(static_cast<char>(carried << 3));
    return out;
}

} // namespace ucmf
