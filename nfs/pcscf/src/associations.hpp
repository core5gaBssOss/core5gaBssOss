#pragma once

// The "SA_table" of TS 33.203 V19.1.0 7.1: the sets of security associations towards the UEs with
// their SIP level lifetimes, TS 24.229 V19.7.0 5.2.2.2 and its table 5.2.2-1. A set is two pairs
// of SAs. Not thread-safe, except client_port(), client_port_towards() and user().
//
// SIMPLIFIED: sets belong to a private identity at one UE address. A UE that registers several
// contacts with one private identity from the same address has the older ones replaced.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ipsec.hpp"
#include "sec_agree.hpp"

namespace pcscf {

struct SaSet {
    enum class State {
        kTemporary, // the UE is challenged
        kNew,       // re-authenticated; the UE has not used it since
        kCurrent,   // requests to the UE use this one
        kOld,       // replaced; only for transactions still running
    };
    std::uint64_t id = 0;
    std::string impi;
    std::string ue_ip;
    SaEnd ue;
    SaEnd pcscf;
    Mechanisms client_list; // Security-Client of the challenged REGISTER
    Mechanisms server_list; // Security-Server of the challenge
    State state = State::kTemporary;
    std::uint64_t initiator = 0; // the set that protected the challenged REGISTER; 0: none did
    std::chrono::steady_clock::time_point expires;
};

class Associations {
public:
    using Clock = std::chrono::steady_clock;
    struct Config {
        std::string own_ip;
        std::uint16_t server_port = 0;
        std::vector<std::uint16_t>
            client_ports;                   // a new set takes one the UE's other sets do not use
        std::vector<Algorithms> algorithms; // in order of priority
        std::chrono::seconds challenge_life{240};
        std::size_t max_sets = 100'000;
    };

    Associations(Config config, Ipsec& ipsec);

    const SaSet* find(const std::string& ue_ip, std::uint16_t ue_client_port) const;
    const SaSet* find(std::uint64_t id) const;
    std::size_t size() const { return sets_.size(); }

    // 33.203 7.1 rule 3, for the Security-Client of a REGISTER: the UE's client port and SPIs are
    // not in use by a set that is more than a challenge of the same user.
    bool acceptable(const std::string& impi, const std::string& ue_ip, const SaEnd& ue) const;

    struct Challenge {
        std::string impi;
        std::string ue_ip;
        Mechanisms client_list;
        Agreement agreement;
        std::uint64_t initiator = 0;
        Key128 ck{};
        Key128 ik{};
    };
    // 401: replaces the user's temporary set. nullptr if the table is full, the checks fail, or the
    // kernel refuses.
    const SaSet* challenge(const Challenge& challenge, Clock::time_point now);

    // A message came in over this set.
    void used(std::uint64_t id, Clock::time_point now);
    // 200 to a REGISTER received over this set, `life` being the longest registration there is.
    void registered(std::uint64_t id, std::chrono::seconds life, Clock::time_point now);
    // The sets of a UE end once running transactions have: 64*T1.
    void wind_down(const std::string& impi, const std::string& ue_ip, Clock::time_point now);
    void wind_down(std::uint64_t id, Clock::time_point now);
    void expire(Clock::time_point now);

    // The port from which to answer a request received over UDP from this UE port, if a set covers
    // it. Thread-safe.
    std::optional<std::uint16_t> client_port(const std::string& ue_ip, std::uint16_t ue_port) const;

    // The set for a request to this user. nullptr if none can be used.
    const SaSet* towards(const std::string& impi, const std::string& ue_ip) const;
    // The port to send it from, by the UE's server port. Thread-safe.
    std::optional<std::uint16_t> client_port_towards(const std::string& ue_ip,
                                                     std::uint16_t ue_server_port) const;

    // Whose address this is: a client or server port of a set that a registration has confirmed.
    // Thread-safe.
    std::optional<std::string> user(const std::string& ue_ip, std::uint16_t ue_port) const;

private:
    struct Entry {
        SaSet set;
        std::vector<SecurityAssociation> sas;
    };
    std::vector<Entry*> sets_of(const std::string& ue_ip);
    void remove(std::uint64_t id);
    void refresh_towards(const std::string& ue_ip);
    std::uint32_t new_spi(const SaEnd& ue, std::uint32_t other);

    Config config_;
    Ipsec& ipsec_;
    std::map<std::uint64_t, Entry> sets_;
    std::map<std::pair<std::string, std::uint16_t>, std::uint64_t> by_flow_;
    std::map<std::string, std::set<std::uint64_t>> by_ue_; // the sets of each UE address
    std::set<std::uint32_t> own_spis_;
    std::uint64_t next_id_ = 1;

    mutable std::mutex ports_mutex_;
    std::map<std::pair<std::string, std::uint16_t>, std::uint16_t> ports_;
    std::map<std::pair<std::string, std::uint16_t>, std::uint16_t> towards_;
    std::map<std::pair<std::string, std::uint16_t>, std::string> users_;
};

} // namespace pcscf
