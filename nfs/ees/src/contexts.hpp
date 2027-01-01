#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "clients.hpp"

namespace ees {

// What an EES knows of a phone's edge client goes with it to the EES of its next place: TS 23.558
// V19.10.0 8.9, Eees_EECContextRelocation, TS 29.558 V19.8.0 5.10
// (TS29558_Eees_EECContextRelocation.yaml).

// Another EES that clients may come from and go to.
struct Peer {
    std::string ees_id;
    std::string base_url;
    std::string caller; // the NF instance ID in its access tokens; empty: it may not ask here
};
tl::expected<std::vector<Peer>, std::string> parse_peers(const nlohmann::json& setting);
// The one that says it is `ees_id` and has the token of it.
const Peer*
peer_of(const std::vector<Peer>& peers, const std::string& ees_id, const std::string& caller);

// The EECContext of a client. `wanted` (SessionContexts, null: all) limits the servers it uses.
nlohmann::json
context_of(const Client& client, const nlohmann::json& subscriptions, const nlohmann::json& wanted);
// What a client is by an EECContext: its content (EECRegistration) and what it uses.
void take_context(Client& client, const nlohmann::json& context);
// Forgets the servers that `wanted` names. True: it uses none any more.
bool forget_sessions(Client& client, const nlohmann::json& wanted);

class Contexts {
public:
    Contexts(std::vector<Peer> peers,
             std::string own_ees_id,
             const std::string& nrf_base,
             const std::string& instance_id,
             const sbi_core::http2::TlsConfig& tls);

    const std::vector<Peer>& peers() const { return peers_; }
    // From the EES where the client was. Nothing: it is not one of the peers or does not give it.
    std::optional<nlohmann::json> pull(const std::string& ees_id, const std::string& context_id);

    // Brings a context to the EES where the client goes. The EECContextPushRes; nothing: it failed.
    std::optional<nlohmann::json> push(const std::string& ees_id,
                                       const nlohmann::json& context,
                                       const nlohmann::json& target_server);

    // The details of a move (ACRParamsInfo without requestorId) for the EES where the application
    // goes: Eees_ACRParameterInformation, TS 29.558 5.13, TS 23.558 8.8.3.9.
    void send_details(const std::string& ees_id, nlohmann::json details);

    // The next server for a phone that leaves this site (TS 23.558 8.8.3.2): the ECS names the
    // sites of the application where the phone is, and the first of them that is a peer and has
    // such a server gives it.
    struct Next {
        std::string ees_id;
        nlohmann::json server; // EASProfile
    };
    std::optional<Next>
    next_server(const std::string& ecs_base, const std::string& eas_id, const std::string& ue_id);

private:
    std::optional<sbi_core::http2::ClientResponse> send(sbi_core::http2::ClientRequest req,
                                                        sbi_core::OAuth2Client& token,
                                                        const std::string& whom);
    // What a peer answers with a status of 2xx.
    std::optional<sbi_core::http2::ClientResponse> call(const char* method,
                                                        const std::string& ees_id,
                                                        const std::string& path,
                                                        const std::string& body,
                                                        sbi_core::OAuth2Client& token);

    const std::vector<Peer> peers_;
    const std::string own_ees_id_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
    sbi_core::OAuth2Client sites_token_;   // for the ECS
    sbi_core::OAuth2Client servers_token_; // for a peer's discovery
    sbi_core::OAuth2Client details_token_; // for the details of a move
};

} // namespace ees
