#pragma once

// ADR-0925: the repository data of Nhss_imsSDM (N72, N71): what an application server or a DCSF
// keeps at the HSS for a public identity, one entry per service indication. The HSS does not read
// it. TS 29.562 V19.6.0 5.3.2.2.8, 5.3.2.7.2 and 5.3.2.7.3, TS29562_Nhss_imsSDM.yaml. Routes:
//
//   {apiRoot}/nhss-ims-sdm/v1  GET              /{imsUeId}/repository-data
//                              PUT, GET, DELETE /{imsUeId}/repository-data/{serviceIndication}
//
// The sequence number is that of TS 29.328 V19.0.0 6.1.2.1: 0 makes new data, a change has the
// stored number + 1, and 1 follows 65535.
//
// DISCLOSED: in memory, from the configuration at the start, one replica. Each public identity has
// its own data; alias identities do not share it. Every consumer that may use the API may read and
// write every service indication. Nobody is notified of a change.

#include "sbi_core/http2_server.hpp"
#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <variant>

#include "ims_store.hpp"

namespace hss {

class ImsRepository {
public:
    struct Entry {
        std::int64_t sequence = 0;
        std::string data; // base64
    };
    struct OutOfSync {
        std::int64_t stored = 0;
    };
    struct TooMuch {};
    using Refused = std::variant<OutOfSync, TooMuch, sbi_core::Refusal>;

    ImsRepository(sbi_core::StoreLimits limits, std::size_t max_octets)
        : max_octets_(max_octets), quota_(limits) {}

    // true: created.
    tl::expected<bool, Refused> put(const std::string& consumer,
                                    const std::string& impu,
                                    const std::string& service,
                                    Entry entry);
    std::optional<Entry> get(const std::string& impu, const std::string& service) const;
    bool remove(const std::string& impu, const std::string& service);

private:
    using Key = std::pair<std::string, std::string>;
    static std::string quota_key(const Key& key) { return key.first + '\n' + key.second; }

    std::size_t max_octets_;
    mutable std::mutex mutex_;
    sbi_core::StoreQuota quota_;
    std::map<Key, Entry> entries_;
};

// The "repositoryData" of the public identities of one configured IMS subscription: `data` is a
// JSON value, kept as its text. Returns what is wrong with it.
std::optional<std::string> add_configured(ImsRepository& repository,
                                          const nlohmann::json& ims_subscription);

// `ims` and `repository` must outlive the server; `self_base` is the {apiRoot} of Location URIs.
void add_ims_repository_routes(sbi_core::http2::Server& server,
                               const ImsStore& ims,
                               ImsRepository& repository,
                               const std::string& self_base);

} // namespace hss
