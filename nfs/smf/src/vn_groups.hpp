#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"
#include "uplink_classifier.hpp"

// ADR-0929: 5G VN groups (TS 23.501 5.29, 5.8.2.13). The PDU sessions of a group have a data
// network and a slice of their own. This SMF serves all of them, and gives each UPF that has some
// a group-level N4 session, so that members at different UPFs reach each other over N19.
namespace smf::vn {

using Ipv4 = std::array<std::uint8_t, 4>;
using Tunnel = smf::ulcl::Tunnel;

// One item of config/smf.json `vn_groups`.
struct Group {
    std::string instance; // the Network Instance that stands for the group on N4
    std::string dnn;
    nlohmann::json snssai;
    // Whether the group has devices behind N6 too (N6-based forwarding, TS 23.501 5.29.4).
    bool n6 = false;
};
tl::expected<std::vector<Group>, std::string> parse_settings(const nlohmann::json& config);

// ---- N4 rules (TS 23.501 5.8.2.13.1, TS 29.244 5.23) -------------------------------------------

inline constexpr std::uint16_t kN19PdrId = 1; // from the N19 tunnels of the group
inline constexpr std::uint16_t kMatchAllPdrId = 2;
inline constexpr std::uint32_t kInternalFarId = 1;
inline constexpr std::uint32_t kMatchAllFarId = 2;
inline constexpr std::uint16_t kFirstMemberPdrId = 10;
inline constexpr std::uint32_t kFirstPeerFarId = 10;
// The Session Establishment Request's rules of a group-level N4 session: one N19 tunnel for all
// other UPFs of the group, and the match-all PDR.
std::vector<std::uint8_t> group_rules(const Group& group);

struct MemberRule {
    std::uint16_t pdr_id = 0;
    Ipv4 member{};
    std::uint32_t far_id = 0;
};
struct PeerRule {
    std::uint32_t far_id = 0;
    Tunnel tunnel;
};
struct GroupChange {
    std::vector<std::uint16_t> remove_pdrs;
    std::vector<std::uint32_t> remove_fars;
    std::vector<PeerRule> peers;
    std::vector<MemberRule> members;
    bool empty() const {
        return remove_pdrs.empty() && remove_fars.empty() && peers.empty() && members.empty();
    }
};
std::vector<std::uint8_t> change_rules(const Group& group, const GroupChange& change);

// ---- the group-level N4 sessions ---------------------------------------------------------------

struct Established {
    std::uint64_t up_seid = 0;
    Tunnel n19; // the F-TEID of kN19PdrId
};

// What this module needs of N4. Each call waits for the UPF's answer.
struct N4 {
    std::function<std::optional<Established>(const std::string& upf_ip,
                                             const std::vector<std::uint8_t>& rules)>
        establish;
    std::function<bool(
        const std::string& upf_ip, std::uint64_t up_seid, const std::vector<std::uint8_t>& rules)>
        modify;
    // True when the session is gone, also when the UPF did not know it.
    std::function<bool(const std::string& upf_ip, std::uint64_t up_seid)> remove;
};

// Knows the members and keeps the UPFs' rules in step with them, on a thread of its own. The other
// functions are thread-safe and do not wait for a UPF.
class Groups {
public:
    // `state` (may be null) keeps the SEIDs of the group-level sessions over a restart of the SMF.
    Groups(std::vector<Group> groups,
           N4 n4,
           nf_config::StateMap* state,
           std::chrono::milliseconds retry = std::chrono::seconds(5));
    ~Groups();
    Groups(const Groups&) = delete;
    Groups& operator=(const Groups&) = delete;

    bool any() const { return !groups_.empty(); }
    const Group* group_of(const std::string& dnn, const nlohmann::json& snssai) const;

    // `ref` is the session's SM context.
    void add(const std::string& ref,
             const std::string& instance,
             const std::string& upf_ip,
             const Ipv4& member);
    void remove(const std::string& ref);
    // The UPF has lost its sessions.
    void upf_lost(const std::string& upf_ip);

    void start();
    void stop(); // idempotent

    // One round of what the thread does; false when a UPF did not do what it was asked, so that it
    // has to be tried again. For tests without start().
    bool synchronize();

private:
    struct Member {
        std::string instance;
        std::string upf_ip;
        Ipv4 ipv4{};
    };
    struct Installed {
        std::uint32_t far_id = 0;
        Tunnel tunnel;
    };
    struct InstalledMember {
        std::uint16_t pdr_id = 0;
        std::string upf_ip;
    };
    struct Session {
        std::uint64_t up_seid = 0;
        Tunnel n19;
        std::map<std::string, Installed> peers;  // by the peer UPF's address on N4
        std::map<Ipv4, InstalledMember> members; // those at other UPFs
    };
    using SessionKey = std::pair<std::string, std::string>; // Network Instance, UPF
    // By Network Instance and UPF.
    using Wanted = std::map<std::string, std::map<std::string, std::set<Ipv4>>>;

    void run(const std::stop_token& stop);
    bool establish_missing(const Group& group, const std::map<std::string, std::set<Ipv4>>& upfs);
    bool update_session(const Group& group,
                        const std::string& upf_ip,
                        const std::map<std::string, std::set<Ipv4>>& upfs);
    bool remove_unwanted(const Wanted& wanted);
    void forget(const SessionKey& key);
    void changed_locked();

    const std::vector<Group> groups_;
    const N4 n4_;
    nf_config::StateMap* const state_;
    const std::chrono::milliseconds retry_;

    std::mutex mutex_; // members_, lost_, dirty_
    std::condition_variable_any changed_;
    std::map<std::string, Member> members_; // by SM context
    std::set<std::string> lost_;
    bool dirty_ = false;

    std::mutex sessions_mutex_; // one round at a time
    std::map<SessionKey, Session> sessions_;
    // Of the run before: replaced by new ones, then deleted.
    std::vector<std::pair<SessionKey, std::uint64_t>> old_;

    std::jthread thread_;
};

} // namespace smf::vn
