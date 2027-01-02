#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mns_core/live.hpp"

namespace icscf {

// ScscfSelectionAssistanceInformation of TS 29.562. All empty: any S-CSCF will do.
struct Assistance {
    std::vector<std::string> names;
    std::vector<std::int64_t> mandatory;
    std::vector<std::int64_t> optional;
};

struct Scscf {
    std::string server_name; // the SIP URI the HSS and the S-CSCF itself use
    std::string next_hop;    // where to send, as a SIP URI
    std::set<std::int64_t> capabilities;
};

// S-CSCF assignment, TS 29.228 6.7.
class ScscfSelector {
public:
    explicit ScscfSelector(std::vector<Scscf> servers);

    // From the next request on.
    void set(std::vector<Scscf> servers) { servers_.set(std::move(servers)); }

    // A server not in `tried`; nullopt if none is suitable. Names from the HSS win over
    // capabilities. Otherwise all mandatory capabilities are needed, the most optional ones
    // preferred, and equal servers take turns.
    std::optional<std::string> select(const Assistance& assistance,
                                      const std::set<std::string>& tried) const;

    // The configured next hop; the name itself, to be resolved in the DNS, if there is none.
    std::string next_hop(const std::string& server_name) const;

private:
    mns::Live<std::vector<Scscf>> servers_;
    mutable std::atomic<std::size_t> turn_{0};
};

} // namespace icscf
