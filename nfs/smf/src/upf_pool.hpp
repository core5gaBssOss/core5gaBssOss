#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// The UPFs this SMF can use, and which of them serves a session (TS 23.501 6.3.3, ADR-0872).
namespace smf {

struct UpfProfile {
    std::string id; // nfInstanceId
    std::string ipv4;
    nlohmann::json info; // UpfInfo of TS 29.510, or null
    int priority = 0;    // the lowest first
    int load = 0;
};

// The UPFs of a SearchResult that are REGISTERED and have an IPv4 address.
std::vector<UpfProfile> upfs_from(const nlohmann::json& search_result);

// Whether a UpfInfo serves this session. A null one serves any; without a `tai` the area is not
// looked at. A TacRange with a `pattern` is not interpreted and matches nothing. With a `dnai` it
// has to be in the data network's dnaiList (ADR-0878). An empty `dnn` is not looked at: a UPF
// that passes a session on has nothing to do with its data network (ADR-0922).
bool upf_serves(const nlohmann::json& info,
                const nlohmann::json& snssai,
                const std::string& dnn,
                const nlohmann::json& tai,
                const std::string& dnai = "");

// Thread-safe. A UPF is known by its address on N4: one that starts again may have another ID,
// while its old profile is still at the NRF.
class UpfPool {
public:
    struct Upf {
        std::string id;
        std::string ipv4;
        bool traffic_endpoints = false; // PDIU of its UP Function Features (ADR-0883)
        bool vn_groups = false;         // GCOM of the same (ADR-0929)
    };

    // The NRF's current list. One that is not on it gets no new sessions; its association stays.
    void discovered(const std::vector<UpfProfile>& upfs);

    std::vector<Upf> without_association();
    std::vector<Upf> with_association();
    void associated(const std::string& ipv4,
                    std::optional<std::time_t> recovery,
                    bool traffic_endpoints = false,
                    bool vn_groups = false);
    void lost(const std::string& ipv4);
    // ADR-0873: a UPF with sessions of this SMF's earlier run. It is in the pool until the SMF
    // knows whether it still has them, also when the NRF does not name it.
    void restored(const Upf& upf);
    bool has_restored(const std::string& ipv4);
    void restored_settled(const std::string& ipv4);
    // False when the Recovery Time Stamp says that the UPF started again, so it has no sessions.
    bool same_run(const std::string& ipv4, std::time_t recovery);

    // The UPF for a new session: the lowest priority value, then the lowest load, then the one
    // chosen least often. `not_these` are addresses that failed just now.
    std::optional<Upf> select(const nlohmann::json& snssai,
                              const std::string& dnn,
                              const nlohmann::json& tai,
                              const std::vector<std::string>& not_these = {},
                              const std::string& dnai = "",
                              // ADR-0929: for a member of a 5G VN group.
                              bool vn_group = false);

    // ADR-0883: whether the UPF at this address is a way to this DNAI for the session.
    bool reaches(const std::string& ipv4,
                 const nlohmann::json& snssai,
                 const std::string& dnn,
                 const nlohmann::json& tai,
                 const std::string& dnai);

private:
    struct Entry {
        UpfProfile profile;
        bool offered = true;
        bool associated = false;
        bool restored = false;
        std::optional<std::time_t> recovery;
        std::uint64_t chosen = 0;
        bool traffic_endpoints = false;
        bool vn_groups = false;
    };

    std::mutex mutex_;
    std::map<std::string, Entry> upfs_;               // by address
    std::map<std::string, std::uint64_t> first_seen_; // by ID, for those at the NRF now
    std::uint64_t next_seen_ = 1;
};

} // namespace smf
