#pragma once

#include "sbi_core/http2_client.hpp"

#include <condition_variable>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "TS29222_CAPIF_Publish_Service_API_grp.hpp"
#include "capif_store.hpp"

// ADR-0995. CAPIF interconnection, CAPIF-6 and CAPIF-6e (TS 23.222 8.25, TS 33.122 6.13): another
// CAPIF core function, whose certificate says who it is.
namespace capif {

struct Peer {
    std::string ccf_id;
    std::string base_url;
    std::string cert_cn;
    std::string provider_domain; // the name "capifProvDoms" of a service API uses for it
    bool same_provider = false;  // CAPIF-6, else CAPIF-6e
};
tl::expected<std::vector<Peer>, std::string> parse_peers(const nlohmann::json& setting);

// The API provider domain that the service APIs of a peer are stored under.
[[nodiscard]] std::string domain_of(const Peer& peer);

// May the service API be told to that CAPIF core function (TS 29.222 table 8.2.4.2.8-1)? Not one
// that has been there (table 8.2.4.2.9-1).
[[nodiscard]] bool shared_with(const sbi_gen::ServiceAPIDescription& api, const Peer& peer);

// What it is told of it.
[[nodiscard]] nlohmann::json shared_form(const sbi_gen::ServiceAPIDescription& api,
                                         const Peer& peer,
                                         const std::string& own_ccf_id);

class Interconnect {
public:
    Interconnect(CapifStore& store,
                 std::vector<Peer> peers,
                 std::string own_ccf_id,
                 sbi_core::http2::TlsConfig tls);
    ~Interconnect();
    void stop();

    [[nodiscard]] const Peer* by_certificate(const std::string& cn) const;
    [[nodiscard]] const Peer* by_ccf_id(const std::string& ccf_id) const;
    [[nodiscard]] const Peer* by_domain(const std::string& domain) const;
    [[nodiscard]] const std::vector<Peer>& peers() const { return peers_; }

    // Publishes, updates and unpublishes at the peers what has changed here (8.25.3.1, 8.25.3.4,
    // 8.25.3.6), soon and again until they have it.
    void changed();
    // The identifier that a peer gave to a service API of this one.
    std::optional<std::string> id_at(const Peer& peer, const std::string& api_id);

    tl::expected<sbi_core::http2::ClientResponse, std::string>
    send(const Peer& peer,
         const std::string& method,
         const std::string& path,
         const std::string& body = {},
         const std::string& type = "application/json");

private:
    void run(const std::stop_token& stop);
    bool level(const Peer& peer);

    CapifStore& store_;
    const std::vector<Peer> peers_;
    const std::string own_ccf_id_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any more_;
    bool changed_ = true;
    std::jthread thread_;
};

} // namespace capif
