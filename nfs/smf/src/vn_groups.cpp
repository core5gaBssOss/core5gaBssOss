#include "vn_groups.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <limits>

#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

namespace smf::vn {

namespace {

using nlohmann::json;
using pfcp_core::IeType;
using pfcp_core::InterfaceValue;

// The members of a request, so that it stays below the size of one packet on N4.
constexpr std::size_t kMembersPerRequest = 12;
// TS 29.244 8.2.11: the lower value comes first. The match-all PDR has the last word.
constexpr std::uint32_t kMemberPrecedence = 100;
constexpr std::uint32_t kMatchAllPrecedence = 255;
// TS 23.003 9.1: an APN, which a Network Instance may be, has at most 100 octets.
constexpr std::size_t kMaxInstance = 100;

void put(std::vector<std::uint8_t>& out, IeType type, const std::vector<std::uint8_t>& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

std::vector<std::uint8_t> octets(const std::string& text) {
    return {text.begin(), text.end()};
}

std::vector<std::uint8_t> internal_pdi(const std::string& instance) {
    std::vector<std::uint8_t> pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(InterfaceValue::VnInternalSource));
    put(pdi, IeType::NetworkInstance, octets(instance));
    return pdi;
}

std::vector<std::uint8_t> create_pdr(std::uint16_t id,
                                     std::uint32_t precedence,
                                     const std::vector<std::uint8_t>& pdi,
                                     std::uint32_t far_id) {
    std::vector<std::uint8_t> pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(id));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(precedence));
    put(pdr, IeType::Pdi, pdi);
    put(pdr, IeType::FarId, pfcp_core::encode_far_id(far_id));
    return pdr;
}

std::vector<std::uint8_t> create_far(std::uint32_t id,
                                     const std::vector<std::uint8_t>& action,
                                     const std::vector<std::uint8_t>& parameters) {
    std::vector<std::uint8_t> far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(id));
    put(far, IeType::ApplyAction, action);
    if (!parameters.empty()) {
        put(far, IeType::ForwardingParameters, parameters);
    }
    return far;
}

std::vector<std::uint8_t> to_core() {
    std::vector<std::uint8_t> parameters;
    put(parameters,
        IeType::DestinationInterface,
        pfcp_core::encode_destination_interface(InterfaceValue::Core));
    return parameters;
}

bool same(const Tunnel& a, const Tunnel& b) {
    return a.teid == b.teid && a.ipv4 == b.ipv4;
}

// TS 29.571 Snssai: the letters of the SD may be of either case.
bool same_slice(const json& a, const json& b) {
    const auto sd = [](const json& s) {
        auto text = s.value("sd", std::string{});
        std::ranges::transform(
            text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    return a.at("sst") == b.at("sst") && sd(a) == sd(b);
}

// The lowest number from `first` that is not in `used`, or none.
template <typename Id> std::optional<Id> free_id(Id first, const std::set<Id>& used) {
    for (std::uint32_t id = first; id <= std::numeric_limits<std::uint16_t>::max(); ++id) {
        if (!used.contains(static_cast<Id>(id))) {
            return static_cast<Id>(id);
        }
    }
    return std::nullopt;
}

} // namespace

tl::expected<std::vector<Group>, std::string> parse_settings(const json& config) {
    std::vector<Group> out;
    const auto it = config.find("vn_groups");
    if (it == config.end()) {
        return out;
    }
    if (!it->is_array()) {
        return tl::unexpected("vn_groups is not a list");
    }
    for (const auto& item : *it) {
        const auto wrong = [&](const std::string& what) {
            return tl::unexpected("vn_groups: " + what + " in " + item.dump());
        };
        if (!item.is_object()) {
            return wrong("no object");
        }
        for (const auto& [name, value] : item.items()) {
            if (name != "network_instance" && name != "dnn" && name != "snssai" && name != "n6") {
                return wrong("unknown setting '" + name + "'");
            }
        }
        Group g;
        try {
            g.instance = item.at("network_instance").get<std::string>();
            g.dnn = item.at("dnn").get<std::string>();
            g.snssai = item.at("snssai");
            g.n6 = item.at("n6").get<bool>();
            static_cast<void>(g.snssai.at("sst").get<int>());
        } catch (const json::exception& e) {
            return wrong(e.what());
        }
        if (g.instance.empty() || g.instance.size() > kMaxInstance || g.dnn.empty()) {
            return wrong("network_instance has to have 1 to 100 characters, and dnn some");
        }
        for (const auto& other : out) {
            if (other.instance == g.instance) {
                return wrong("a network_instance that another group has");
            }
            // TS 23.501 5.29.3: one-to-one with the DNN and S-NSSAI.
            if (other.dnn == g.dnn && same_slice(other.snssai, g.snssai)) {
                return wrong("a dnn and snssai that another group has");
            }
        }
        out.push_back(std::move(g));
    }
    return out;
}

std::vector<std::uint8_t> group_rules(const Group& group) {
    std::vector<std::uint8_t> from_n19;
    put(from_n19,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(InterfaceValue::Core));
    put(from_n19, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4());

    std::vector<std::uint8_t> to_internal;
    put(to_internal,
        IeType::DestinationInterface,
        pfcp_core::encode_destination_interface(InterfaceValue::VnInternalDestination));
    put(to_internal, IeType::NetworkInstance, octets(group.instance));

    std::vector<std::uint8_t> ies;
    put(ies, IeType::CreatePdr, create_pdr(kN19PdrId, kMemberPrecedence, from_n19, kInternalFarId));
    put(ies,
        IeType::CreatePdr,
        create_pdr(
            kMatchAllPdrId, kMatchAllPrecedence, internal_pdi(group.instance), kMatchAllFarId));
    put(ies,
        IeType::CreateFar,
        create_far(kInternalFarId, pfcp_core::encode_apply_action_forward(), to_internal));
    put(ies,
        IeType::CreateFar,
        group.n6 ? create_far(kMatchAllFarId, pfcp_core::encode_apply_action_forward(), to_core())
                 : create_far(kMatchAllFarId, pfcp_core::encode_apply_action_drop(), {}));
    return ies;
}

std::vector<std::uint8_t> change_rules(const Group& group, const GroupChange& change) {
    std::vector<std::uint8_t> ies;
    for (const auto id : change.remove_pdrs) {
        std::vector<std::uint8_t> inner;
        put(inner, IeType::PdrId, pfcp_core::encode_pdr_id(id));
        put(ies, IeType::RemovePdr, inner);
    }
    for (const auto id : change.remove_fars) {
        std::vector<std::uint8_t> inner;
        put(inner, IeType::FarId, pfcp_core::encode_far_id(id));
        put(ies, IeType::RemoveFar, inner);
    }
    for (const auto& member : change.members) {
        auto pdi = internal_pdi(group.instance);
        put(pdi,
            IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address_ipv4(member.member, /*destination=*/true));
        put(ies,
            IeType::CreatePdr,
            create_pdr(member.pdr_id, kMemberPrecedence, pdi, member.far_id));
    }
    for (const auto& peer : change.peers) {
        auto parameters = to_core();
        put(parameters,
            IeType::OuterHeaderCreation,
            pfcp_core::encode_outer_header_creation_gtpu_ipv4(peer.tunnel.teid, peer.tunnel.ipv4));
        put(ies,
            IeType::CreateFar,
            create_far(peer.far_id, pfcp_core::encode_apply_action_forward(), parameters));
    }
    return ies;
}

Groups::Groups(std::vector<Group> groups,
               N4 n4,
               nf_config::StateMap* state,
               std::chrono::milliseconds retry)
    : groups_(std::move(groups)), n4_(std::move(n4)), state_(state), retry_(retry) {
    if (state_ == nullptr) {
        return;
    }
    for (const auto& [key, value] : state_->load()) {
        const auto saved = json::parse(value, nullptr, /*allow_exceptions=*/false);
        if (!saved.is_object() || !saved.contains("upSeid")) {
            spdlog::warn("smf: a stored 5G VN group session cannot be read: {}", key);
            state_->remove(key);
            continue;
        }
        old_.emplace_back(
            SessionKey{saved.value("instance", std::string{}), saved.value("upfIp", std::string{})},
            saved.at("upSeid").get<std::uint64_t>());
        dirty_ = true;
    }
}

Groups::~Groups() {
    stop();
}

const Group* Groups::group_of(const std::string& dnn, const json& snssai) const {
    const auto it = std::ranges::find_if(
        groups_, [&](const Group& g) { return g.dnn == dnn && same_slice(g.snssai, snssai); });
    return it != groups_.end() ? &*it : nullptr;
}

void Groups::changed_locked() {
    dirty_ = true;
    changed_.notify_all();
}

void Groups::add(const std::string& ref,
                 const std::string& instance,
                 const std::string& upf_ip,
                 const Ipv4& member) {
    const std::lock_guard lock(mutex_);
    members_[ref] = {instance, upf_ip, member};
    changed_locked();
}

void Groups::remove(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    if (members_.erase(ref) > 0) {
        changed_locked();
    }
}

void Groups::upf_lost(const std::string& upf_ip) {
    const std::lock_guard lock(mutex_);
    std::erase_if(members_, [&](const auto& m) { return m.second.upf_ip == upf_ip; });
    lost_.insert(upf_ip);
    changed_locked();
}

void Groups::start() {
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void Groups::stop() {
    thread_.request_stop();
    changed_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Groups::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [this] { return dirty_; })) {
                return;
            }
        }
        bool done = false;
        try {
            done = synchronize();
        } catch (const std::exception& e) {
            spdlog::error("smf: 5G VN groups: {}", e.what());
        }
        if (!done) {
            std::unique_lock lock(mutex_);
            changed_.wait_for(lock, stop, retry_, [] { return false; });
            dirty_ = true;
        }
    }
}

bool Groups::synchronize() {
    const std::lock_guard round(sessions_mutex_);
    Wanted wanted;
    std::set<std::string> lost;
    {
        const std::lock_guard lock(mutex_);
        dirty_ = false;
        lost.swap(lost_);
        for (const auto& [ref, member] : members_) {
            wanted[member.instance][member.upf_ip].insert(member.ipv4);
        }
    }
    for (const auto& upf_ip : lost) {
        std::erase_if(old_, [&](const auto& o) { return o.first.second == upf_ip; });
        std::vector<SessionKey> gone;
        for (const auto& [key, session] : sessions_) {
            if (key.second == upf_ip) {
                gone.push_back(key);
            }
        }
        for (const auto& key : gone) {
            forget(key);
        }
        for (const auto& group : groups_) {
            if (state_ != nullptr) {
                state_->remove(group.instance + "|" + upf_ip);
            }
        }
    }
    bool ok = true;
    for (const auto& group : groups_) {
        const auto upfs = wanted.find(group.instance);
        if (upfs == wanted.end()) {
            continue;
        }
        // All N19 tunnels first: the others' rules name them.
        ok = establish_missing(group, upfs->second) && ok;
        for (const auto& [upf_ip, members] : upfs->second) {
            ok = update_session(group, upf_ip, upfs->second) && ok;
        }
    }
    return remove_unwanted(wanted) && ok;
}

void Groups::forget(const SessionKey& key) {
    sessions_.erase(key);
    if (state_ != nullptr) {
        state_->remove(key.first + "|" + key.second);
    }
}

bool Groups::establish_missing(const Group& group,
                               const std::map<std::string, std::set<Ipv4>>& upfs) {
    bool ok = true;
    for (const auto& [upf_ip, members] : upfs) {
        const SessionKey key{group.instance, upf_ip};
        if (sessions_.contains(key)) {
            continue;
        }
        const auto made = n4_.establish(upf_ip, group_rules(group));
        if (!made.has_value()) {
            spdlog::warn("smf: 5G VN group '{}': the UPF at {} took no group-level session",
                         group.instance,
                         upf_ip);
            ok = false;
            continue;
        }
        sessions_[key] =
            Session{.up_seid = made->up_seid, .n19 = made->n19, .peers = {}, .members = {}};
        if (state_ != nullptr) {
            state_->put(
                group.instance + "|" + upf_ip,
                json{{"instance", group.instance}, {"upfIp", upf_ip}, {"upSeid", made->up_seid}}
                    .dump());
        }
        spdlog::info("smf: 5G VN group '{}': group-level session at the UPF at {}, N19 TEID {:#x}",
                     group.instance,
                     upf_ip,
                     made->n19.teid);
    }
    return ok;
}

bool Groups::update_session(const Group& group,
                            const std::string& upf_ip,
                            const std::map<std::string, std::set<Ipv4>>& upfs) {
    const SessionKey key{group.instance, upf_ip};
    const auto found = sessions_.find(key);
    if (found == sessions_.end()) {
        return false;
    }
    auto& session = found->second;

    std::map<Ipv4, std::string> wanted; // member to its UPF
    std::map<std::string, Tunnel> peers;
    for (const auto& [peer_ip, members] : upfs) {
        const auto peer = sessions_.find({group.instance, peer_ip});
        if (peer_ip == upf_ip || peer == sessions_.end()) {
            continue; // one without a tunnel comes with the next round
        }
        peers[peer_ip] = peer->second.n19;
        for (const auto& member : members) {
            wanted[member] = peer_ip;
        }
    }

    GroupChange change;
    const auto send = [&]() {
        if (change.empty()) {
            return true;
        }
        if (n4_.modify(upf_ip, session.up_seid, change_rules(group, change))) {
            change = {};
            return true;
        }
        // What the UPF has now is not known. A new session starts from nothing.
        spdlog::warn("smf: 5G VN group '{}': the UPF at {} did not take new rules; its "
                     "group-level session is made anew",
                     group.instance,
                     upf_ip);
        old_.emplace_back(key, session.up_seid);
        forget(key);
        return false;
    };
    const auto stale_peer = [&](const std::string& peer_ip) {
        const auto now = peers.find(peer_ip);
        const auto had = session.peers.find(peer_ip);
        return now == peers.end() || had == session.peers.end() ||
               !same(now->second, had->second.tunnel);
    };

    std::set<std::uint16_t> pdr_ids;
    std::set<std::uint32_t> far_ids;
    for (auto it = session.members.begin(); it != session.members.end();) {
        const auto want = wanted.find(it->first);
        if (want == wanted.end() || want->second != it->second.upf_ip ||
            stale_peer(it->second.upf_ip)) {
            change.remove_pdrs.push_back(it->second.pdr_id);
            it = session.members.erase(it);
            if (change.remove_pdrs.size() >= 4 * kMembersPerRequest && !send()) {
                return false;
            }
        } else {
            pdr_ids.insert(it->second.pdr_id);
            ++it;
        }
    }
    for (auto it = session.peers.begin(); it != session.peers.end();) {
        if (stale_peer(it->first)) {
            change.remove_fars.push_back(it->second.far_id);
            it = session.peers.erase(it);
        } else {
            far_ids.insert(it->second.far_id);
            ++it;
        }
    }
    if (!send()) {
        return false;
    }

    // A peer's FAR goes with the first of its members, and the members in several requests.
    std::map<std::string, std::vector<Ipv4>> missing;
    for (const auto& [member, peer_ip] : wanted) {
        if (!session.members.contains(member)) {
            missing[peer_ip].push_back(member);
        }
    }
    std::uint16_t next_pdr_id = kFirstMemberPdrId; // none below it is free
    for (const auto& [peer_ip, members] : missing) {
        auto peer = session.peers.find(peer_ip);
        if (peer == session.peers.end()) {
            const auto id = free_id(kFirstPeerFarId, far_ids);
            if (!id.has_value()) {
                return false;
            }
            far_ids.insert(*id);
            peer = session.peers.emplace(peer_ip, Installed{*id, peers.at(peer_ip)}).first;
            change.peers.push_back({*id, peers.at(peer_ip)});
        }
        const auto far_id = peer->second.far_id;
        for (const auto& member : members) {
            const auto id = free_id(next_pdr_id, pdr_ids);
            if (!id.has_value()) {
                spdlog::error("smf: 5G VN group '{}' has more members than a group-level session "
                              "has PDR IDs",
                              group.instance);
                return send();
            }
            pdr_ids.insert(*id);
            next_pdr_id = *id;
            session.members[member] = {*id, peer_ip};
            change.members.push_back({*id, member, far_id});
            if (change.members.size() >= kMembersPerRequest && !send()) {
                return false;
            }
        }
    }
    return send();
}

bool Groups::remove_unwanted(const Wanted& wanted) {
    std::vector<SessionKey> unwanted;
    for (const auto& [key, session] : sessions_) {
        const auto upfs = wanted.find(key.first);
        if (upfs == wanted.end() || !upfs->second.contains(key.second)) {
            unwanted.push_back(key);
        }
    }
    for (const auto& key : unwanted) {
        old_.emplace_back(key, sessions_.at(key).up_seid);
        forget(key);
        spdlog::info(
            "smf: 5G VN group '{}' has no member at the UPF at {} any more", key.first, key.second);
    }
    std::erase_if(old_, [this](const auto& old) {
        const auto& [key, up_seid] = old;
        if (!n4_.remove(key.second, up_seid)) {
            return false;
        }
        if (state_ != nullptr && !sessions_.contains(key)) {
            state_->remove(key.first + "|" + key.second);
        }
        return true;
    });
    return old_.empty();
}

} // namespace smf::vn
