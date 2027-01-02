#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "connections.hpp"
#include "network.hpp"
#include "policies.hpp"

namespace sealdd {

// Connections that go to another server of this kind: SDD_DDContext, TS 29.548 6.3
// (TS29548_SDD_DDContext.yaml), TS 23.433 9.6.
class Moves {
public:
    // Tells a phone where its flow goes from now on, by an <establishment-req> of this server (TS
    // 24.543 7.2.2.2). True: the phone has taken it.
    using Lead = std::function<bool(const Connection&, const Endpoint& there)>;

    Moves(Connections& connections, Policies& policies, Partner& others, Lead lead);

    static nlohmann::json context_of(const Connection& one); // DdContext
    // DdContextPushReq or DdContextResp of another server as one of ours, not open yet.
    static tl::expected<Connection, Refusal> read_context(const nlohmann::json& context);

    // All connections of this application server, to the `next_server` of their services. Blocks.
    // False: some stay here.
    bool move(const Services& services, const std::string& owner, const std::string& service);

    // The context that `server` may pull next, DdContextResp; nothing: none (any more).
    std::optional<nlohmann::json>
    pulled(const Services& services, const std::string& server_base, bool with_policies);

private:
    Connections& connections_;
    Policies& policies_;
    Partner& others_;
    const Lead lead_;
    std::mutex mutex_;
    std::set<std::string> pulled_; // since when, by connection
};

} // namespace sealdd
