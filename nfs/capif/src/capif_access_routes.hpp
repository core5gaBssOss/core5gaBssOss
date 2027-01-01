#pragma once

#include "sbi_core/http2_server.hpp"
#include "sbi_core/jwt.hpp"

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "capif_access.hpp"
#include "capif_store.hpp"
#include "interconnect.hpp"
#include "outbox.hpp"

// ADR-0993. The CAPIF APIs that follow onboarding and publishing (TS 29.222): CAPIF_Security_API
// v1.4.0 (5.6), CAPIF_Events_API (5.4), CAPIF_Logging_API_Invocation_API (5.8), CAPIF_Auditing_API
// (5.9), CAPIF_Access_Control_Policy_API (5.10), CAPIF_Routing_Info_API (5.12) and
// CAPIF_Open_Discover_Service_API (5.13), and the CCF's calls of the AEF_Security_API (9.1).
namespace capif {

struct AccessSettings {
    std::string api_root;
    std::string ccf_id;
    std::set<std::string> security_methods;
    std::string ca_cert_pem; // of the CCF, which signed the certificates of the API invokers
    std::chrono::seconds token_validity{600};
    std::vector<PolicyRule> policies;
    // The certificates (CN) of the resource owner functions: who may say what a resource owner
    // allows (CAPIF-8), and of the operator's own tools.
    std::set<std::string> resource_owner_functions;
    std::set<std::string> operators;
    // API provider domains (apiProvDomId) whose API management function may also read the log of
    // the calls of other domains, and which ("*": all). ADR-1079.
    std::map<std::string, std::set<std::string>> log_readers;
    std::chrono::seconds code_validity{60};
    std::size_t max_event_subscriptions = 1000;
    std::size_t max_invocation_logs = 100000;
};

class AccessApis {
public:
    using Count = std::function<void(const char* operation)>;
    AccessApis(CapifStore& store,
               sbi_core::jwt::Issuer& tokens,
               Outbox& notices, // to subscribers and API invokers
               Outbox& aefs,    // to the AEFs: not held up by a subscriber that does not answer
               Interconnect& others,
               AccessSettings settings,
               Count count);

    // `mutual` authenticates its clients by their certificate; `open` has clients without one.
    void add_routes(sbi_core::http2::Server& mutual, sbi_core::http2::Server& open);

    // Tells the event to who subscribed to it (Notify_Event).
    void tell(Event event);
    // Events about a published service API, and about an API invoker.
    void api_event(const std::string& type,
                   const sbi_gen::ServiceAPIDescription& api,
                   const std::string& provider_domain);
    void invoker_event(const std::string& type, const std::string& invoker_id);

    // The API invoker is no more (TS 33.122 6.8): its security context goes, its AEFs are told.
    void offboarded(const std::string& invoker_id, const std::set<std::string>& api_ids);
    // The API provider domain is no more: nor are its subscriptions.
    void domain_gone(const std::string& provider_domain);
    // Tells each access control policy that is not the one last told: the configuration changed,
    // or the service API is new.
    void tell_policies();
    void api_gone(const sbi_gen::ServiceAPIDescription& api, const std::string& provider_domain);

private:
    struct Function {
        std::string domain;
        std::string role;
    };
    struct PublishedApi {
        sbi_gen::ServiceAPIDescription api;
        std::string domain;
    };
    std::optional<Function> function_of(const std::string& id);
    // The function that calls, by its certificate, when it has the role (or either of two).
    std::optional<Function> caller(const sbi_core::http2::Request& req,
                                   const std::set<std::string>& roles);
    std::vector<PublishedApi> published();
    std::optional<PublishedApi> published(const std::string& api_id);
    // The published APIs in the API invoker's "apiList"; nullopt when it is not onboarded.
    std::optional<std::vector<sbi_gen::ServiceAPIDescription>>
    allowed(const std::string& invoker_id);
    // What the API invoker may still call, from its security context: with a token, or by any
    // method.
    Scope scope_of(const std::string& invoker_id, const nlohmann::json& context, bool tokens_only);
    std::vector<sbi_gen::ApiInvokerPolicy> policies_of(const PublishedApi& api);
    std::string domain_of_publisher(const std::string& apf_id);
    // The grant types (RNAA) negotiated for the AEF.
    std::set<std::string> grants_at(const std::string& aef_id, const nlohmann::json& context);

    void add_security(sbi_core::http2::Server& server);
    void add_events(sbi_core::http2::Server& server);
    void add_logs(sbi_core::http2::Server& server);
    void add_policies_and_routing(sbi_core::http2::Server& server);
    void add_open_discovery(sbi_core::http2::Server& server);
    void add_resource_owner(sbi_core::http2::Server& server);
    void add_operation(sbi_core::http2::Server& server);

    sbi_core::http2::Response token(const sbi_core::http2::Request& req);
    sbi_core::http2::Response
    issue(const std::string& invoker_id, const Scope& scope, const std::string& owner);
    // Interconnection: the token of a peer's API invoker, and of ours at a peer.
    sbi_core::http2::Response token_for_peer(const Peer& peer,
                                             const std::string& invoker_id,
                                             const std::optional<std::string>& scope,
                                             const std::string& owner);
    // What a peer says of its API invoker `invoker_id` for the AEF; nullopt when no peer has it.
    std::optional<nlohmann::json> info_from_peers(const std::string& invoker_id,
                                                  const std::string& aef_id);
    // What the API invoker of `peer` may call here of `scope`.
    Scope open_to(const Peer& peer, const std::string& invoker_id, const Scope& scope);
    // Ends what a resource owner allowed the API invoker. False: nothing was.
    bool withdraw(const std::string& gpsi, const std::string& invoker_id);

    sbi_core::http2::Response
    set_context(const std::string& invoker_id, const sbi_core::http2::Request& req, bool create);
    // Revokes the service APIs `api_ids` of `context` and tells the API invoker, the AEFs (but not
    // the one that asked) and the subscribers.
    void revoke(const std::string& invoker_id,
                const nlohmann::json& context,
                const std::set<std::string>& api_ids,
                const std::string& cause,
                const std::string& asked_by,
                bool tell_invoker);

    CapifStore& store_;
    sbi_core::jwt::Issuer& tokens_;
    Outbox& notices_;
    Outbox& aefs_;
    Interconnect& others_;
    AccessSettings settings_;
    Count count_;
};

} // namespace capif
