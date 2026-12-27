#include "upf_pool.hpp"

#include <algorithm>
#include <cctype>
#include <tuple>

namespace smf {

using nlohmann::json;

namespace {

bool same_text(const std::string& a, const std::string& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

// `value` between two hexadecimal strings of its own length.
bool in_range(const std::string& value, const json& range) {
    const auto start = lower(range.value("start", std::string{}));
    const auto end = lower(range.value("end", std::string{}));
    const auto v = lower(value);
    return start.size() == v.size() && end.size() == v.size() && start <= v && v <= end;
}

// ExtSnssai of TS 29.571 against an S-NSSAI.
bool slice_matches(const json& served, const json& snssai) {
    if (served.value("sst", -1) != snssai.value("sst", -2)) {
        return false;
    }
    if (served.value("wildcardSd", false)) {
        return true;
    }
    const auto sd = snssai.value("sd", std::string{});
    if (const auto ranges = served.find("sdRanges"); ranges != served.end() && !sd.empty()) {
        for (const auto& range : *ranges) {
            if (in_range(sd, range)) {
                return true;
            }
        }
    }
    return same_text(served.value("sd", std::string{}), sd);
}

bool area_matches(const json& info, const json& tai) {
    const bool lists = info.contains("taiList");
    const bool ranges = info.contains("taiRangeList");
    if (tai.is_null() || (!lists && !ranges)) {
        return true;
    }
    const auto tac = tai.value("tac", std::string{});
    if (lists) {
        for (const auto& item : info.at("taiList")) {
            if (item.at("plmnId") == tai.at("plmnId") &&
                same_text(item.value("tac", std::string{}), tac)) {
                return true;
            }
        }
    }
    if (ranges) {
        for (const auto& item : info.at("taiRangeList")) {
            if (item.at("plmnId") != tai.at("plmnId")) {
                continue;
            }
            for (const auto& range : item.at("tacRangeList")) {
                if (in_range(tac, range)) {
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

std::vector<UpfProfile> upfs_from(const json& search_result) {
    std::vector<UpfProfile> out;
    for (const auto& p : search_result.at("nfInstances")) {
        const auto addresses = p.value("ipv4Addresses", json::array());
        if (addresses.empty() || p.value("nfStatus", std::string{"REGISTERED"}) != "REGISTERED") {
            continue;
        }
        UpfProfile upf{.id = p.at("nfInstanceId").get<std::string>(),
                       .ipv4 = addresses.at(0).get<std::string>(),
                       .info = p.value("upfInfo", json(nullptr)),
                       .priority = p.value("priority", 0),
                       .load = p.value("load", 0)};
        if (upf.info.is_object()) {
            upf.priority = upf.info.value("priority", upf.priority);
        }
        out.push_back(std::move(upf));
    }
    return out;
}

bool upf_serves(const json& info,
                const json& snssai,
                const std::string& dnn,
                const json& tai,
                const std::string& dnai) {
    if (!info.is_object()) {
        return dnai.empty();
    }
    if (!area_matches(info, tai)) {
        return false;
    }
    for (const auto& item : info.value("sNssaiUpfInfoList", json::array())) {
        if (!slice_matches(item.at("sNssai"), snssai)) {
            continue;
        }
        if (dnn.empty()) {
            return true;
        }
        for (const auto& served : item.value("dnnUpfInfoList", json::array())) {
            const auto name = served.value("dnn", std::string{});
            const auto dnais = served.value("dnaiList", std::vector<std::string>{});
            if ((name == "*" || same_text(name, dnn)) &&
                (dnai.empty() || std::find(dnais.begin(), dnais.end(), dnai) != dnais.end())) {
                return true;
            }
        }
    }
    return false;
}

void UpfPool::discovered(const std::vector<UpfProfile>& upfs) {
    const std::lock_guard lock(mutex_);
    std::map<std::string, std::uint64_t> seen;
    for (const auto& upf : upfs) {
        const auto it = first_seen_.find(upf.id);
        seen[upf.id] = it != first_seen_.end() ? it->second : next_seen_++;
    }
    first_seen_ = std::move(seen);
    for (auto& [ipv4, entry] : upfs_) {
        entry.offered = false;
    }
    for (const auto& upf : upfs) {
        auto& entry = upfs_[upf.ipv4];
        // Two profiles with one address: the newer one is the UPF that is there now.
        if (!entry.offered || first_seen_[upf.id] > first_seen_[entry.profile.id]) {
            entry.profile = upf;
        }
        entry.offered = true;
    }
    std::erase_if(upfs_, [](const auto& item) {
        const auto& entry = item.second;
        return !entry.offered && !entry.associated && !entry.restored;
    });
}

std::vector<UpfPool::Upf> UpfPool::without_association() {
    const std::lock_guard lock(mutex_);
    std::vector<Upf> out;
    for (const auto& [ipv4, entry] : upfs_) {
        if (!entry.associated) {
            out.push_back({entry.profile.id, ipv4});
        }
    }
    return out;
}

std::vector<UpfPool::Upf> UpfPool::with_association() {
    const std::lock_guard lock(mutex_);
    std::vector<Upf> out;
    for (const auto& [ipv4, entry] : upfs_) {
        if (entry.associated) {
            out.push_back({entry.profile.id, ipv4});
        }
    }
    return out;
}

void UpfPool::associated(const std::string& ipv4,
                         std::optional<std::time_t> recovery,
                         bool traffic_endpoints,
                         bool vn_groups) {
    const std::lock_guard lock(mutex_);
    if (const auto it = upfs_.find(ipv4); it != upfs_.end()) {
        it->second.associated = true;
        it->second.recovery = recovery;
        it->second.traffic_endpoints = traffic_endpoints;
        it->second.vn_groups = vn_groups;
    }
}

void UpfPool::lost(const std::string& ipv4) {
    const std::lock_guard lock(mutex_);
    if (const auto it = upfs_.find(ipv4); it != upfs_.end()) {
        it->second.associated = false;
    }
}

void UpfPool::restored(const Upf& upf) {
    const std::lock_guard lock(mutex_);
    auto& entry = upfs_[upf.ipv4];
    entry.profile.id = upf.id;
    entry.profile.ipv4 = upf.ipv4;
    entry.offered = false; // no new sessions before the NRF names it
    entry.restored = true;
}

bool UpfPool::has_restored(const std::string& ipv4) {
    const std::lock_guard lock(mutex_);
    const auto it = upfs_.find(ipv4);
    return it != upfs_.end() && it->second.restored;
}

void UpfPool::restored_settled(const std::string& ipv4) {
    const std::lock_guard lock(mutex_);
    if (const auto it = upfs_.find(ipv4); it != upfs_.end()) {
        it->second.restored = false;
    }
}

bool UpfPool::same_run(const std::string& ipv4, std::time_t recovery) {
    const std::lock_guard lock(mutex_);
    const auto it = upfs_.find(ipv4);
    if (it == upfs_.end()) {
        return true;
    }
    if (!it->second.recovery.has_value()) {
        it->second.recovery = recovery;
    }
    return *it->second.recovery == recovery;
}

std::optional<UpfPool::Upf> UpfPool::select(const json& snssai,
                                            const std::string& dnn,
                                            const json& tai,
                                            const std::vector<std::string>& not_these,
                                            const std::string& dnai,
                                            bool vn_group) {
    const std::lock_guard lock(mutex_);
    Entry* best = nullptr;
    const auto rank = [](const Entry& e) {
        return std::tuple(e.profile.priority, e.profile.load, e.chosen);
    };
    for (auto& [ipv4, entry] : upfs_) {
        if (!entry.associated || !entry.offered || (vn_group && !entry.vn_groups) ||
            std::find(not_these.begin(), not_these.end(), ipv4) != not_these.end() ||
            !upf_serves(entry.profile.info, snssai, dnn, tai, dnai)) {
            continue;
        }
        if (best == nullptr || rank(entry) < rank(*best)) {
            best = &entry;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    ++best->chosen;
    return Upf{best->profile.id, best->profile.ipv4, best->traffic_endpoints, best->vn_groups};
}

bool UpfPool::reaches(const std::string& ipv4,
                      const json& snssai,
                      const std::string& dnn,
                      const json& tai,
                      const std::string& dnai) {
    const std::lock_guard lock(mutex_);
    const auto it = upfs_.find(ipv4);
    return it != upfs_.end() && upf_serves(it->second.profile.info, snssai, dnn, tai, dnai);
}

} // namespace smf
